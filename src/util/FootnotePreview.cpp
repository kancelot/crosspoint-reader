#include "FootnotePreview.h"

#include <Epub.h>
#include <HalMemory.h>
#include <Logging.h>
#include <Print.h>

#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
#include <esp_timer.h>
#endif

namespace {

// DictionaryDefinitionActivity styled-HTML limit; counts inner HTML only.
constexpr size_t MAX_PREVIEW_BYTES = 16 * 1024;
// A single tag kept while searching for the anchor. Longer tags are skipped
// (bounded memory); a footnote opening tag is far below this.
constexpr size_t MAX_TAG_BYTES = 4 * 1024;
// Heap guard on internal heap (combined free hides internal pressure on
// PSRAM boards): with -fno-exceptions an allocation failure aborts instead
// of falling back, so refuse extraction when internal heap is critically
// low. Thresholds provisional until device measurement. Peak use is
// ~16 KiB inner + one tag buffer plus card layout headroom.
constexpr size_t MIN_MAX_ALLOC_HEAP = 48 * 1024;
constexpr size_t MIN_FREE_HEAP = 64 * 1024;

bool isSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }
char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++) {
    if (lower(a[i]) != lower(b[i])) return false;
  }
  return true;
}

bool containsWord(std::string_view value, std::string_view word) {
  size_t pos = 0;
  while (pos < value.size()) {
    while (pos < value.size() && isSpace(value[pos])) pos++;
    size_t end = pos;
    while (end < value.size() && !isSpace(value[end])) end++;
    if (iequals(value.substr(pos, end - pos), word)) return true;
    pos = end;
  }
  return false;
}

// One complete tag "<...>" (without the angle brackets in `body`).
struct Tag {
  bool closing = false;
  bool selfClosing = false;
  std::string_view name;
  std::string_view body;  // attributes part, after the name
};

// Parses a complete tag spanning html[0..tagEnd] where html[tagEnd] == '>'.
// Returns false for declarations, processing instructions and empty tags.
bool parseTag(std::string_view html, size_t tagEnd, Tag& tag) {
  size_t pos = 1;
  tag.closing = pos < tagEnd && html[pos] == '/';
  if (tag.closing) pos++;
  if (pos >= tagEnd || !(std::isalpha(static_cast<unsigned char>(html[pos])) || html[pos] == '_')) return false;
  const size_t nameStart = pos;
  while (pos < tagEnd && !isSpace(html[pos]) && html[pos] != '/' && html[pos] != '>') pos++;
  tag.name = html.substr(nameStart, pos - nameStart);
  tag.body = html.substr(pos, tagEnd - pos);
  size_t tail = tagEnd;
  while (tail > pos && isSpace(html[tail - 1])) tail--;
  tag.selfClosing = !tag.closing && tail > pos && html[tail - 1] == '/';
  return true;
}

// Exact attribute lookup: name must match a whole attribute name (so
// data-id does not match id), spaces around '=' are allowed, value may be
// single-quoted, double-quoted or unquoted.
bool attributeValue(const Tag& tag, std::string_view name, std::string_view& value) {
  const std::string_view body = tag.body;
  size_t pos = 0;
  while (pos < body.size()) {
    while (pos < body.size() && (isSpace(body[pos]) || body[pos] == '/')) pos++;
    if (pos >= body.size()) break;
    const size_t nameStart = pos;
    while (pos < body.size() && !isSpace(body[pos]) && body[pos] != '=' && body[pos] != '/') pos++;
    const std::string_view attrName = body.substr(nameStart, pos - nameStart);
    while (pos < body.size() && isSpace(body[pos])) pos++;
    std::string_view attrValue;
    if (pos < body.size() && body[pos] == '=') {
      pos++;
      while (pos < body.size() && isSpace(body[pos])) pos++;
      if (pos < body.size() && (body[pos] == '"' || body[pos] == '\'')) {
        const char quote = body[pos++];
        const size_t end = body.find(quote, pos);
        if (end == std::string_view::npos) return false;
        attrValue = body.substr(pos, end - pos);
        pos = end + 1;
      } else {
        const size_t start = pos;
        while (pos < body.size() && !isSpace(body[pos]) && body[pos] != '/') pos++;
        attrValue = body.substr(start, pos - start);
      }
    }
    if (iequals(attrName, name)) {
      value = attrValue;
      return true;
    }
  }
  return false;
}

// End index of the tag starting at html[0] == '<', respecting quoted
// attribute values. npos when the tag is incomplete in this buffer.
size_t findTagEnd(std::string_view html) {
  char quote = 0;
  for (size_t i = 1; i < html.size(); i++) {
    const char c = html[i];
    if (quote != 0) {
      if (c == quote) quote = 0;
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '>') {
      return i;
    }
  }
  return std::string_view::npos;
}

enum class Outcome { Searching, Capturing, Found, NotFootnote, TooLarge };

// Streaming extractor. Searching keeps only an incomplete tag/comment tail
// (<= MAX_TAG_BYTES); capturing keeps the inner HTML (<= MAX_PREVIEW_BYTES)
// plus one incomplete tag. Stops the stream as soon as the outcome is known.
class PreviewSink final : public Print {
 public:
  explicit PreviewSink(std::string anchor) : anchor(std::move(anchor)) {}

  size_t write(const uint8_t* buffer, size_t size) override {
    if (terminal()) return 0;
    bytesFed += size;
    buf.append(reinterpret_cast<const char*>(buffer), size);
    process();
    return terminal() ? 0 : size;
  }
  size_t write(uint8_t c) override { return write(&c, 1); }

  Outcome outcome = Outcome::Searching;
  std::string inner;
  size_t bytesFed = 0;

 private:
  bool terminal() const {
    return outcome == Outcome::Found || outcome == Outcome::NotFootnote || outcome == Outcome::TooLarge;
  }

  // Drops the first n bytes, releasing capacity when the remainder is small.
  void consume(size_t n) {
    if (n == 0) return;
    if (n >= buf.size()) {
      buf.clear();
    } else if (buf.size() - n <= 1024 && buf.capacity() > MAX_TAG_BYTES) {
      buf = std::string(std::string_view(buf).substr(n));
    } else {
      buf.erase(0, n);
    }
    if (buf.capacity() > MAX_TAG_BYTES + MAX_PREVIEW_BYTES && buf.size() <= 1024) buf.shrink_to_fit();
  }

  void process() {
    while (!terminal()) {
      const size_t before = buf.size();
      const Outcome beforeOutcome = outcome;
      if (outcome == Outcome::Searching) {
        if (!searchStep()) break;
      } else {
        if (!captureStep()) break;
      }
      if (buf.size() == before && outcome == beforeOutcome) break;  // needs more data
    }
  }

  // One step while looking for the anchor's opening tag.
  // Returns false when more data is needed.
  // Inside a comment or CDATA section: only its terminator ends it,
  // however long it is. Keep a tail so a split terminator across chunks
  // is still found; fake tags inside never match and content is dropped.
  bool skipSection() {
    const std::string_view terminator = inCdata ? "]]>" : "-->";
    const size_t end = buf.find(terminator);
    if (end == std::string::npos) {
      const size_t keep = terminator.size() - 1;
      if (buf.size() > keep) consume(buf.size() - keep);
      return false;
    }
    consume(end + terminator.size());
    inComment = false;
    inCdata = false;
    return true;
  }

  // True when buf starts with a comment/CDATA opener; sets the skip state.
  // Also true (without state) when buf is a partial opener needing more data.
  bool sectionOpener(bool& needsMore) {
    needsMore = false;
    if (buf.rfind("<!--", 0) == 0) {
      inComment = true;
      consume(4);
      return true;
    }
    if (buf.rfind("<![CDATA[", 0) == 0) {
      inComment = true;
      inCdata = true;
      consume(9);
      return true;
    }
    if (buf.size() < 9 && (std::string_view("<!--").substr(0, buf.size()) == std::string_view(buf) ||
                           std::string_view("<![CDATA[").substr(0, buf.size()) == std::string_view(buf))) {
      needsMore = true;
      return true;
    }
    return false;
  }

  bool searchStep() {
    if (skipping) return skipOversizeTag();
    if (inComment) return skipSection();
    const size_t lt = buf.find('<');
    if (lt == std::string::npos) {
      consume(buf.size());
      return false;
    }
    if (lt > 0) consume(lt);
    bool needsMore = false;
    if (sectionOpener(needsMore)) return !needsMore;
    const size_t tagEnd = findTagEnd(buf);
    if (tagEnd == std::string_view::npos) {
      if (buf.size() > MAX_TAG_BYTES + 1) {
        skipping = true;
        skipQuote = 0;
        return skipOversizeTag();
      }
      return false;
    }
    if (tagEnd > MAX_TAG_BYTES) {
      // Oversize tag completed within one chunk: skip it whole, same as
      // the streaming skip, so the bound does not depend on chunk size.
      consume(tagEnd + 1);
      return true;
    }
    Tag tag;
    const bool parsed = parseTag(buf, tagEnd, tag);
    if (parsed && !tag.closing) {
      std::string_view id;
      if (attributeValue(tag, "id", id) && id == anchor) {
        classify(tag);
        consume(tagEnd + 1);
        return true;
      }
    }
    consume(tagEnd + 1);
    return true;
  }

  // Tag longer than MAX_TAG_BYTES: discard up to its '>' (quote-aware via a
  // carried quote state across chunks). An id inside it is missed and the
  // caller falls back to the normal jump.
  bool skipOversizeTag() {
    for (size_t i = 0; i < buf.size(); i++) {
      const char c = buf[i];
      if (skipQuote != 0) {
        if (c == skipQuote) skipQuote = 0;
      } else if (c == '"' || c == '\'') {
        skipQuote = c;
      } else if (c == '>') {
        consume(i + 1);
        skipping = false;
        return true;
      }
    }
    consume(buf.size());
    return false;
  }

  void classify(const Tag& tag) {
    std::string_view type;
    std::string_view role;
    const bool isFootnote = iequals(tag.name, "aside") && !tag.selfClosing &&
                            ((attributeValue(tag, "epub:type", type) && containsWord(type, "footnote")) ||
                             (attributeValue(tag, "role", role) && iequals(role, "doc-footnote")));
    outcome = isFootnote ? Outcome::Capturing : Outcome::NotFootnote;
    // Reserve only once the target is a real footnote: ordinary fragment
    // links must not pay a 16 KiB allocation.
    if (isFootnote) inner.reserve(MAX_PREVIEW_BYTES);
  }

  static constexpr std::string_view kEllipsis = "<p>\xe2\x80\xa6</p>";
  // Truncated previews target 12 KiB, leaving renderer headroom under
  // the 16 KiB styled-HTML hard cap. Reserve covers closing tags +
  // ellipsis after a checkpoint.
  static constexpr size_t kTruncatedBytes = 12 * 1024;
  static constexpr size_t kTruncationReserve = 512;

  // Closing tags for elements still open in inner, innermost first.
  // Fixed stack, no allocation; views point into inner and are consumed
  // immediately. Returns false when nesting exceeds the stack: caller
  // must fall back rather than emit incomplete closers.
  bool closingTags(std::string& out) const {
    out.clear();
    std::array<std::string_view, 32> stack;
    size_t depth = 0;
    size_t pos = 0;
    while (pos < inner.size()) {
      const size_t lt = inner.find('<', pos);
      if (lt == std::string::npos) break;
      const size_t tagEnd = findTagEnd(std::string_view(inner).substr(lt));
      if (tagEnd == std::string::npos) break;
      Tag tag;
      if (parseTag(std::string_view(inner).substr(lt), tagEnd, tag)) {
        const bool isVoid = iequals(tag.name, "br") || iequals(tag.name, "hr") || iequals(tag.name, "img") ||
                            iequals(tag.name, "meta") || iequals(tag.name, "link") || iequals(tag.name, "input");
        if (tag.closing) {
          for (size_t i = depth; i-- > 0;) {
            if (iequals(stack[i], tag.name)) {
              depth = i;
              break;
            }
          }
        } else if (!tag.selfClosing && !isVoid) {
          if (depth >= stack.size()) return false;
          stack[depth++] = tag.name;
        }
      }
      pos = lt + tagEnd + 1;
    }
    for (size_t i = depth; i-- > 0;) {
      out += "</";
      out += stack[i];
      out += '>';
    }
    return true;
  }

  // Cut point in text[0..limit]: word boundary, never inside a UTF-8
  // sequence or an entity reference.
  static size_t safeCut(std::string_view text, size_t limit) {
    size_t cut = limit < text.size() ? limit : text.size();
    while (cut > 0 && cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) cut--;
    const size_t amp = text.rfind('&', cut == 0 ? 0 : cut - 1);
    if (amp != std::string_view::npos && amp < cut && text.find(';', amp) >= cut) cut = amp;
    const size_t space = text.rfind(' ', cut == 0 ? 0 : cut - 1);
    if (space != std::string_view::npos && space > cut / 2) cut = space;
    return cut;
  }

  // A cut can land inside a tag (safeCut only knows word boundaries, and
  // attribute values contain spaces). Erase a trailing partial tag: the
  // first '<' whose tag has no closing '>' (quote-aware, so a '>' inside
  // an attribute value does not count). Also drop a trailing partial
  // entity left behind by the erase. Run after every cut/resize of inner,
  // before closingTags().
  static void makeTagSafe(std::string& html) {
    size_t pos = 0;
    while (pos < html.size()) {
      const size_t lt = html.find('<', pos);
      if (lt == std::string::npos) break;
      const size_t tagEnd = findTagEnd(std::string_view(html).substr(lt));
      if (tagEnd == std::string_view::npos) {
        html.resize(lt);
        break;
      }
      pos = lt + tagEnd + 1;
    }
    const size_t gt = html.rfind('>');
    const size_t amp = html.rfind('&');
    if (amp != std::string::npos && (gt == std::string::npos || amp > gt) && html.find(';', amp) == std::string::npos) {
      html.resize(amp);
    }
  }

  // First complete h1-h4 element in inner: its range and markup. An
  // oversize heading is replaced by a bounded synthesized one carrying
  // its plain text, so headingText() still finds a title.
  bool firstHeading(size_t& start, size_t& end, std::string& element) const {
    size_t pos = 0;
    while (pos < inner.size()) {
      const size_t lt = inner.find('<', pos);
      if (lt == std::string::npos) return false;
      const size_t tagEnd = findTagEnd(std::string_view(inner).substr(lt));
      if (tagEnd == std::string_view::npos) return false;
      Tag tag;
      if (parseTag(std::string_view(inner).substr(lt), tagEnd, tag) && !tag.closing && !tag.selfClosing &&
          tag.name.size() == 2 && lower(tag.name[0]) == 'h' && tag.name[1] >= '1' && tag.name[1] <= '4') {
        const std::string name(tag.name);
        const size_t innerStart = lt + tagEnd + 1;
        size_t scan = innerStart;
        int depth = 1;
        while (scan < inner.size()) {
          const size_t next = inner.find('<', scan);
          if (next == std::string::npos) return false;
          const size_t nextEnd = findTagEnd(std::string_view(inner).substr(next));
          if (nextEnd == std::string_view::npos) return false;
          Tag innerTag;
          if (parseTag(std::string_view(inner).substr(next), nextEnd, innerTag) && iequals(innerTag.name, name)) {
            if (innerTag.closing && --depth == 0) {
              start = lt;
              end = next + nextEnd + 1;
              if (end - start <= 1024) {
                element = inner.substr(start, end - start);
              } else {
                std::string text;
                text.reserve(256);
                for (size_t i = innerStart; i < next && text.size() < 256;) {
                  if (inner[i] == '<') {
                    const size_t end = findTagEnd(std::string_view(inner).substr(i, next - i));
                    if (end == std::string_view::npos) break;
                    i += end + 1;
                    continue;
                  }
                  text += inner[i++];
                }
                text.resize(safeCut(text, 256));
                element = "<" + name + ">" + text + "</" + name + ">";
              }
              return true;
            }
            if (!innerTag.closing && !innerTag.selfClosing) depth++;
          }
          scan = next + nextEnd + 1;
        }
        return false;
      }
      pos = lt + tagEnd + 1;
    }
    return false;
  }

  // Plain-text preview from captured HTML: strip tags, keep entities,
  // heading preserved for the card title.
  void plainPreview(size_t budget) {
    size_t headingStart = 0;
    size_t headingEnd = 0;
    std::string heading;
    const bool hasHeading = firstHeading(headingStart, headingEnd, heading);
    std::string text;
    text.reserve(kTruncatedBytes);
    for (size_t i = 0; i < inner.size();) {
      if (hasHeading && i >= headingStart && i < headingEnd) {
        i = headingEnd;
        continue;
      }
      if (inner[i] == '<') {
        // Quote-aware: '>' inside an attribute value (title="a>b") must
        // not end the tag and leak attribute text into the body.
        const size_t tagEnd = findTagEnd(std::string_view(inner).substr(i));
        if (tagEnd == std::string_view::npos) break;
        i += tagEnd + 1;
        continue;
      }
      if (text.size() < kTruncatedBytes) text += inner[i];
      i++;
    }
    const size_t overhead = heading.size() + 7;  // <p>...</p>
    text.resize(safeCut(text, budget > overhead ? budget - overhead : 0));
    inner.clear();
    inner.append(heading);
    inner.append("<p>");
    inner.append(text);
    inner.append("</p>");
    makeTagSafe(inner);
  }

  // Overflow: keep a preview instead of falling back to the jump.
  // Roll back to the last complete block; a very early checkpoint is
  // filled from the following block up to the budget instead of showing
  // only the first lines. Without any checkpoint, fall back to a
  // plain-text preview of what was captured, heading preserved.
  bool truncatePreview() {
    const size_t budget = kTruncatedBytes - kTruncationReserve;
    if (checkpoint >= budget / 4) {
      inner.resize(checkpoint);
      makeTagSafe(inner);
    } else if (checkpoint > 0) {
      const size_t cut = safeCut(inner, budget);
      inner.resize(cut > checkpoint ? cut : checkpoint);
      makeTagSafe(inner);
    } else {
      plainPreview(budget);
    }
    if (inner.size() > budget) {
      inner.resize(safeCut(inner, budget));
      makeTagSafe(inner);
    }
    std::string closers;
    if (!closingTags(closers)) {
      // Nesting deeper than the fixed stack: plain-text preview instead
      // of incomplete closers.
      plainPreview(budget);
      if (!closingTags(closers)) closers.clear();  // plain preview nests at most heading+p
    }
    // Shrink inner (tag-safe) until closers + ellipsis fit; never cut a
    // closing tag itself. A few rounds suffice: each cut can only drop
    // open elements, which shortens closers too.
    for (int round = 0; round < 4 && inner.size() + closers.size() + kEllipsis.size() > kTruncatedBytes; round++) {
      const size_t excess = inner.size() + closers.size() + kEllipsis.size() - kTruncatedBytes;
      if (excess >= inner.size()) break;
      inner.resize(safeCut(inner, inner.size() - excess));
      makeTagSafe(inner);
      if (!closingTags(closers)) {
        plainPreview(budget);
        if (!closingTags(closers)) closers.clear();  // plain preview nests at most heading+p
        break;
      }
    }
    if (inner.size() + closers.size() + kEllipsis.size() > kTruncatedBytes) {
      plainPreview(budget);
      if (!closingTags(closers)) closers.clear();  // plain preview nests at most heading+p
    }
    inner += closers;
    inner += kEllipsis;
    outcome = Outcome::Found;
    return false;
  }

  bool appendInner(std::string_view text) {
    if (inner.size() + text.size() > MAX_PREVIEW_BYTES) {
      return truncatePreview();
    }
    inner.append(text);
    return true;
  }

  // Appends CDATA text escaped for HTML; the escaped form counts toward
  // the preview limit. On overflow keeps an escaped partial preview.
  bool appendEscapedInner(std::string_view text) {
    size_t escaped = text.size();
    for (const char c : text) {
      if (c == '&')
        escaped += 4;
      else if (c == '<' || c == '>')
        escaped += 3;
    }
    if (inner.size() + escaped > MAX_PREVIEW_BYTES) {
      if (checkpoint == 0) {
        // Fill with escaped text up to the reserve, whole characters only.
        const size_t budget = kTruncatedBytes - kTruncationReserve;
        size_t i = 0;
        while (i < text.size() && inner.size() < budget) {
          const char* entity = text[i] == '&' ? "&amp;" : text[i] == '<' ? "&lt;" : text[i] == '>' ? "&gt;" : nullptr;
          const size_t add = entity != nullptr ? std::string_view(entity).size() : 1;
          if (inner.size() + add > budget) break;
          if (entity != nullptr)
            inner += entity;
          else
            inner += text[i];
          i++;
        }
        // Back off to a word boundary without splitting UTF-8/entity.
        const size_t cut = safeCut(inner, inner.size());
        if (cut > inner.size() / 2) inner.resize(cut);
        makeTagSafe(inner);
      }
      return truncatePreview();
    }
    size_t start = 0;
    for (size_t i = 0; i < text.size(); i++) {
      const char* entity = text[i] == '&' ? "&amp;" : text[i] == '<' ? "&lt;" : text[i] == '>' ? "&gt;" : nullptr;
      if (entity == nullptr) continue;
      inner.append(text.substr(start, i - start));
      inner.append(entity);
      start = i + 1;
    }
    inner.append(text.substr(start));
    return true;
  }

  // Captures CDATA content as escaped text. Only ]]> ends it, so a fake
  // </aside> inside cannot end capture. A trailing ] or ]] is held back
  // in case the terminator is split across chunks.
  bool captureCdataStep() {
    const size_t end = buf.find("]]>");
    if (end != std::string::npos) {
      if (!appendEscapedInner(std::string_view(buf).substr(0, end))) return true;
      consume(end + 3);
      inComment = false;
      inCdata = false;
      return true;
    }
    size_t keep = 0;
    if (buf.size() >= 2 && buf.compare(buf.size() - 2, 2, "]]") == 0)
      keep = 2;
    else if (!buf.empty() && buf.back() == ']')
      keep = 1;
    if (buf.size() > keep) {
      if (!appendEscapedInner(std::string_view(buf).substr(0, buf.size() - keep))) return true;
      consume(buf.size() - keep);
    }
    return false;  // needs more data
  }

  // One step while capturing inner HTML, balancing nested <aside>.
  // Comments are dropped and do not count toward the preview limit;
  // CDATA content is kept as escaped text and does count.
  bool captureStep() {
    if (inCdata) return captureCdataStep();
    if (inComment) return skipSection();
    const size_t lt = buf.find('<');
    if (lt == std::string::npos) {
      // Keep a tail: a '<' cannot hide in plain text, so all is inner text.
      if (!appendInner(buf)) return true;
      consume(buf.size());
      return false;
    }
    if (lt > 0) {
      if (!appendInner(std::string_view(buf).substr(0, lt))) return true;
      consume(lt);
      return true;
    }
    bool needsMore = false;
    if (sectionOpener(needsMore)) return !needsMore;
    const size_t tagEnd = findTagEnd(buf);
    if (tagEnd == std::string_view::npos) {
      // Incomplete tag: it will count as inner HTML unless it is the
      // closing </aside>, which is short.
      if (buf.size() > MAX_PREVIEW_BYTES - inner.size() + 16) truncatePreview();
      return false;
    }
    Tag tag;
    if (parseTag(buf, tagEnd, tag) && iequals(tag.name, "aside")) {
      if (tag.closing) {
        if (--depth == 0) {
          outcome = Outcome::Found;
          consume(tagEnd + 1);
          return true;
        }
      } else if (!tag.selfClosing) {
        depth++;
      }
    }
    Tag captured;
    const bool isBlockClose =
        parseTag(buf, tagEnd, captured) && captured.closing &&
        (iequals(captured.name, "p") || iequals(captured.name, "li") || iequals(captured.name, "div"));
    if (!appendInner(std::string_view(buf).substr(0, tagEnd + 1))) return true;
    if (isBlockClose && inner.size() <= kTruncatedBytes - kTruncationReserve) checkpoint = inner.size();
    consume(tagEnd + 1);
    return true;
  }

  std::string anchor;
  size_t checkpoint = 0;
  std::string buf;
  int depth = 1;
  bool skipping = false;
  bool inComment = false;
  bool inCdata = false;
  char skipQuote = 0;
};

// Decodes the common named entities and numeric character references;
// anything unrecognised is left as-is.
std::string decodeEntities(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    if (text[i] != '&') {
      out += text[i++];
      continue;
    }
    const size_t semi = text.find(';', i);
    if (semi == std::string_view::npos || semi - i > 10) {
      out += text[i++];
      continue;
    }
    const std::string_view ent = text.substr(i + 1, semi - i - 1);
    uint32_t cp = 0;
    bool ok = true;
    if (ent == "amp")
      cp = '&';
    else if (ent == "lt")
      cp = '<';
    else if (ent == "gt")
      cp = '>';
    else if (ent == "quot")
      cp = '"';
    else if (ent == "apos")
      cp = '\'';
    else if (ent.size() > 1 && ent[0] == '#') {
      const bool hex = ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X');
      const std::string_view digits = ent.substr(hex ? 2 : 1);
      if (digits.empty()) ok = false;
      for (const char c : digits) {
        const int v = (c >= '0' && c <= '9')   ? c - '0'
                      : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                      : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                               : -1;
        if (v < 0 || (!hex && v > 9)) {
          ok = false;
          break;
        }
        cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(v);
        if (cp > 0x10FFFF) {
          ok = false;
          break;
        }
      }
    } else
      ok = false;
    if (!ok || cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF)) {
      out += text[i++];
      continue;
    }
    if (cp < 0x80)
      out += static_cast<char>(cp);
    else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    i = semi + 1;
  }
  return out;
}

// Trims and collapses inner whitespace runs (pretty-printed XHTML
// headings) to single spaces.
std::string collapseWhitespace(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  bool pendingSpace = false;
  for (const char c : text) {
    if (isSpace(c)) {
      pendingSpace = !out.empty();
    } else {
      if (pendingSpace) out += ' ';
      pendingSpace = false;
      out += c;
    }
  }
  return out;
}

// URL-decodes a href fragment; literal '+' stays '+', malformed % escapes
// are left as-is.
std::string urlDecodeFragment(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  const auto hexVal = [](char c) {
    return (c >= '0' && c <= '9')   ? c - '0'
           : (c >= 'a' && c <= 'f') ? c - 'a' + 10
           : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                    : -1;
  };
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == '%' && i + 2 < text.size()) {
      const int hi = hexVal(text[i + 1]);
      const int lo = hexVal(text[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out += static_cast<char>(hi * 16 + lo);
        i += 2;
        continue;
      }
    }
    out += text[i];
  }
  return out;
}

// Plain text of the first heading in the captured inner HTML; the heading
// element is cut from `html` so the card title is not shown twice.
std::string headingText(std::string& html) {
  size_t pos = 0;
  while ((pos = html.find('<', pos)) != std::string::npos) {
    const size_t tagEnd = findTagEnd(std::string_view(html).substr(pos));
    if (tagEnd == std::string_view::npos) break;
    Tag tag;
    if (parseTag(std::string_view(html).substr(pos), tagEnd, tag) && !tag.closing && tag.name.size() == 2 &&
        lower(tag.name[0]) == 'h' && tag.name[1] >= '1' && tag.name[1] <= '4') {
      const size_t innerStart = pos + tagEnd + 1;
      size_t scan = innerStart;
      int depth = 1;
      while (scan < html.size()) {
        const size_t lt = html.find('<', scan);
        if (lt == std::string_view::npos) break;
        const size_t end = findTagEnd(std::string_view(html).substr(lt));
        if (end == std::string_view::npos) break;
        Tag inner;
        if (parseTag(std::string_view(html).substr(lt), end, inner) && iequals(inner.name, tag.name)) {
          if (inner.closing && --depth == 0) {
            std::string text;
            bool inTag = false;
            for (const char c : std::string_view(html).substr(innerStart, lt - innerStart)) {
              if (c == '<')
                inTag = true;
              else if (c == '>')
                inTag = false;
              else if (!inTag)
                text += c;
            }
            text = collapseWhitespace(decodeEntities(text));
            if (!text.empty()) {
              html.erase(pos, lt + end + 1 - pos);
              return text;
            }
            break;
          }
          if (!inner.closing && !inner.selfClosing) depth++;
        }
        scan = lt + end + 1;
      }
    }
    pos += tagEnd + 1;
  }
  return {};
}

}  // namespace

bool extractFootnotePreview(const Epub& epub, const std::string& href, const int currentSpineIndex,
                            FootnotePreview& out) {
  const size_t hashPos = href.find('#');
  if (hashPos == std::string::npos || hashPos + 1 >= href.size()) return false;
  const auto heap = HalMemory::getInternalHeap();
  LOG_DBG("FNPR", "Footnote preview internal heap: free %u, largest block %u", static_cast<unsigned>(heap.freeBytes),
          static_cast<unsigned>(heap.largestBlockBytes));
  if (heap.largestBlockBytes < MIN_MAX_ALLOC_HEAP || heap.freeBytes < MIN_FREE_HEAP) {
    LOG_INF("FNPR", "Heap too low for footnote preview (internal free %u, largest block %u), falling back to jump",
            static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
    return false;
  }
  const std::string anchor = urlDecodeFragment(std::string_view(href).substr(hashPos + 1));

  const bool sameFile = !href.empty() && href[0] == '#';
  const int spineIndex = sameFile ? currentSpineIndex : epub.resolveHrefToSpineIndex(href);
  if (spineIndex < 0 || spineIndex >= epub.getSpineItemsCount()) return false;
  const std::string itemHref = epub.getSpineItem(spineIndex).href;
  if (itemHref.empty()) return false;

  PreviewSink sink(anchor);
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
  const unsigned long startMs = static_cast<unsigned long>(esp_timer_get_time() / 1000);
#endif
  const bool streamOk = epub.readItemContentsToStream(itemHref, sink, 1024, true);
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
  LOG_DBG("FNPR", "Footnote preview extraction: %lu ms, %u bytes fed, outcome %d",
          static_cast<unsigned long>(esp_timer_get_time() / 1000) - startMs, static_cast<unsigned>(sink.bytesFed),
          static_cast<int>(sink.outcome));
#endif
  // A terminal outcome means we stopped the stream on purpose; only a
  // non-terminal outcome at EOF distinguishes IO error from not-found,
  // and both fall back to the normal jump.
  if (sink.outcome != Outcome::Found) {
    LOG_DBG("FNPR", "Footnote preview fallback: outcome %d, stream ok %d", static_cast<int>(sink.outcome),
            streamOk ? 1 : 0);
    (void)streamOk;
    return false;
  }
  if (sink.inner.empty()) return false;

  out.title = headingText(sink.inner);
  out.html = std::move(sink.inner);
  return true;
}
