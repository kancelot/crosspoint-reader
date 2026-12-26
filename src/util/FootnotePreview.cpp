#include "FootnotePreview.h"

#include <Epub.h>
#include <Print.h>

#include <cctype>
#include <cstring>

namespace {

// DictionaryDefinitionActivity styled-HTML limit.
constexpr size_t MAX_PREVIEW_BYTES = 16 * 1024;
// While searching for the anchor, keep only a tail of the streamed chapter so
// a large target file never has to fit in RAM.
constexpr size_t SEARCH_TAIL_BYTES = 64 * 1024;

// Streams the target chapter, trimming the prefix until the anchor is found,
// then keeps everything from the anchor's tag onward (capped).
class PreviewSink final : public Print {
 public:
  explicit PreviewSink(std::string anchor) : anchor(std::move(anchor)) {}

  size_t write(const uint8_t* buffer, size_t size) override {
    if (done) return 0;
    data.append(reinterpret_cast<const char*>(buffer), size);
    if (!located) locate();
    if (located && data.size() > MAX_PREVIEW_BYTES + SEARCH_TAIL_BYTES) {
      oversize = true;
      done = true;
      return 0;
    }
    if (!located && data.size() > SEARCH_TAIL_BYTES * 2) {
      data.erase(0, data.size() - SEARCH_TAIL_BYTES);
    }
    return size;
  }
  size_t write(uint8_t c) override { return write(&c, 1); }

  std::string data;
  bool located = false;
  bool oversize = false;

 private:
  void locate() {
    // Match id="anchor" or id='anchor' inside a tag.
    for (const char quote : {'"', '\''}) {
      const std::string needle = "id=" + std::string(1, quote) + anchor + quote;
      const size_t pos = data.find(needle);
      if (pos == std::string::npos) continue;
      const size_t tagStart = data.rfind('<', pos);
      if (tagStart == std::string::npos) continue;
      data.erase(0, tagStart);
      located = true;
      return;
    }
  }

  std::string anchor;
  bool done = false;
};

bool startsWithTag(const std::string& html, const char* tag) {
  const size_t len = std::strlen(tag);
  if (html.size() < len + 1 || html[0] != '<') return false;
  for (size_t i = 0; i < len; i++) {
    if (std::tolower(static_cast<unsigned char>(html[1 + i])) != tag[i]) return false;
  }
  const char next = html[1 + len];
  return next == '>' || next == '/' || std::isspace(static_cast<unsigned char>(next));
}

// Attribute value from the first tag in html, empty when absent.
std::string attributeValue(const std::string& html, const char* name) {
  const size_t tagEnd = html.find('>');
  if (tagEnd == std::string::npos) return {};
  const std::string tag = html.substr(0, tagEnd);
  const std::string needle = std::string(name) + "=";
  size_t pos = tag.find(needle);
  if (pos == std::string::npos) return {};
  pos += needle.size();
  if (pos >= tag.size() || (tag[pos] != '"' && tag[pos] != '\'')) return {};
  const char quote = tag[pos++];
  const size_t end = tag.find(quote, pos);
  if (end == std::string::npos) return {};
  return tag.substr(pos, end - pos);
}

bool containsWord(const std::string& value, const char* word) {
  size_t pos = 0;
  while ((pos = value.find(word, pos)) != std::string::npos) {
    const size_t end = pos + std::strlen(word);
    const bool leftOk = pos == 0 || std::isspace(static_cast<unsigned char>(value[pos - 1]));
    const bool rightOk = end >= value.size() || std::isspace(static_cast<unsigned char>(value[end]));
    if (leftOk && rightOk) return true;
    pos = end;
  }
  return false;
}

// Inner HTML of the first element, balancing nested elements of the same tag.
bool captureInnerHtml(const std::string& html, const char* tag, std::string& inner) {
  const size_t openEnd = html.find('>');
  if (openEnd == std::string::npos) return false;
  if (openEnd > 0 && html[openEnd - 1] == '/') return false;  // self-closing
  const std::string openNeedle = std::string("<") + tag;
  const std::string closeNeedle = std::string("</") + tag;
  int depth = 1;
  size_t pos = openEnd + 1;
  while (pos < html.size()) {
    const size_t nextOpen = html.find(openNeedle, pos);
    const size_t nextClose = html.find(closeNeedle, pos);
    if (nextClose == std::string::npos) return false;
    if (nextOpen != std::string::npos && nextOpen < nextClose &&
        startsWithTag(html.substr(nextOpen), tag)) {
      const size_t nestedEnd = html.find('>', nextOpen);
      if (nestedEnd == std::string::npos) return false;
      if (html[nestedEnd - 1] != '/') depth++;
      pos = nestedEnd + 1;
      continue;
    }
    depth--;
    if (depth == 0) {
      inner = html.substr(openEnd + 1, nextClose - openEnd - 1);
      return true;
    }
    pos = nextClose + closeNeedle.size();
  }
  return false;
}

// Plain text of the first heading, used as the card title.
std::string headingText(const std::string& html) {
  for (const char* tag : {"h1", "h2", "h3", "h4"}) {
    const size_t pos = html.find(std::string("<") + tag);
    if (pos == std::string::npos || !startsWithTag(html.substr(pos), tag)) continue;
    std::string inner;
    if (!captureInnerHtml(html.substr(pos), tag, inner)) continue;
    std::string text;
    bool inTag = false;
    for (const char c : inner) {
      if (c == '<') inTag = true;
      else if (c == '>') inTag = false;
      else if (!inTag) text += c;
    }
    if (!text.empty()) return text;
  }
  return {};
}

}  // namespace

bool extractFootnotePreview(const Epub& epub, const std::string& href, const int currentSpineIndex,
                            FootnotePreview& out) {
  const size_t hashPos = href.find('#');
  if (hashPos == std::string::npos || hashPos + 1 >= href.size()) return false;
  const std::string anchor = href.substr(hashPos + 1);

  const bool sameFile = !href.empty() && href[0] == '#';
  const int spineIndex = sameFile ? currentSpineIndex : epub.resolveHrefToSpineIndex(href);
  if (spineIndex < 0 || spineIndex >= epub.getSpineItemsCount()) return false;
  const std::string itemHref = epub.getSpineItem(spineIndex).href;
  if (itemHref.empty()) return false;

  PreviewSink sink(anchor);
  epub.readItemContentsToStream(itemHref, sink, 1024, true);
  if (!sink.located || sink.oversize) return false;

  const std::string& html = sink.data;
  if (!startsWithTag(html, "aside")) return false;
  const bool isFootnote = containsWord(attributeValue(html, "epub:type"), "footnote") ||
                          attributeValue(html, "role") == "doc-footnote";
  if (!isFootnote) return false;

  std::string inner;
  if (!captureInnerHtml(html, "aside", inner) || inner.empty() || inner.size() > MAX_PREVIEW_BYTES) return false;

  out.title = headingText(inner);
  out.html = std::move(inner);
  return true;
}
