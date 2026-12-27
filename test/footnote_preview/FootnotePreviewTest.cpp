#include <gtest/gtest.h>

#include <string>

#include "Epub.h"
#include "HalMemory.h"
#include "util/FootnotePreview.h"

namespace {
bool extract(const std::string& chapter, const std::string& href, FootnotePreview& out, size_t chunk = 1024) {
  Epub epub;
  epub.contents = chapter;
  epub.chunkSize = chunk;
  return extractFootnotePreview(epub, href, 0, out);
}
const char* kNote =
    "<html><body><aside epub:type=\"footnote\" id=\"fn1\"><h3>  Tom &amp; Jerry &#8212; x  </h3>"
    "<p>Body text.</p></aside></body></html>";
}  // namespace

TEST(FootnotePreview, BasicHeadingCutAndEntityTitle) {
  FootnotePreview out;
  ASSERT_TRUE(extract(kNote, "#fn1", out));
  EXPECT_EQ(out.title, "Tom & Jerry \xe2\x80\x94 x");
  EXPECT_EQ(out.html.find("Tom"), std::string::npos);  // heading cut, no duplicate
  EXPECT_NE(out.html.find("Body text."), std::string::npos);
}

TEST(FootnotePreview, CommentSplitAcrossChunks) {
  const std::string chapter =
      "<!-- <aside epub:type=\"footnote\" id=\"fn1\"><p>fake</p></aside> -->" + std::string(kNote);
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1));
  EXPECT_NE(out.html.find("Body text."), std::string::npos);
}

TEST(FootnotePreview, TagAcrossChunkBoundary) {
  const std::string chapter = std::string(1000, 'x') + kNote;
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_NE(out.html.find("Body text."), std::string::npos);
}

TEST(FootnotePreview, NestedAside) {
  FootnotePreview out;
  ASSERT_TRUE(
      extract("<aside epub:type=\"footnote\" id=\"n\"><p>a</p><aside><p>inner</p></aside><p>b</p></aside><p>after</p>",
              "#n", out, 7));
  EXPECT_NE(out.html.find("inner"), std::string::npos);
  EXPECT_NE(out.html.find("<p>b</p>"), std::string::npos);
  EXPECT_EQ(out.html.find("after"), std::string::npos);
}

TEST(FootnotePreview, DataIdDoesNotMatch) {
  FootnotePreview out;
  EXPECT_FALSE(extract("<aside epub:type=\"footnote\" data-id=\"fn1\"><p>x</p></aside>", "#fn1", out));
}

TEST(FootnotePreview, UnclosedQuoteFallsBack) {
  FootnotePreview out;
  EXPECT_FALSE(extract("<aside epub:type=\"footnote id=\"fn1\"><p>x</p></aside>", "#fn1", out));
}

TEST(FootnotePreview, PercentEncodedAnchor) {
  FootnotePreview out;
  // id contains UTF-8 s-caron; href percent-encodes it.
  ASSERT_TRUE(
      extract("<aside epub:type=\"footnote\" id=\"\xc5\xa1"
              "1\"><p>x</p></aside>",
              "#%C5%A11", out));
  // Literal '+' is preserved, malformed escape left as-is.
  ASSERT_TRUE(extract("<aside epub:type=\"footnote\" id=\"a+b%zz\"><p>x</p></aside>", "#a+b%zz", out));
}

TEST(FootnotePreview, OversizeTruncatedPreview) {
  const std::string chapter = "<aside epub:type=\"footnote\" id=\"big\"><p>" + std::string(20000, 'y') + "</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#big", out));
  EXPECT_LE(out.html.size(), 12288u);
  EXPECT_NE(out.html.find("yyyy"), std::string::npos);
  EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
}

TEST(FootnotePreview, NonFootnoteFallsBack) {
  FootnotePreview out;
  EXPECT_FALSE(extract("<div id=\"fn1\"><p>x</p></div>", "#fn1", out));
  EXPECT_FALSE(extract(kNote, "#missing", out));
}

TEST(FootnotePreview, LongCommentFakeAsideIgnored) {
  const std::string chapter = "<!--" + std::string(6000, 'x') +
                              "<aside epub:type=\"footnote\" id=\"fn1\"><p>fake</p></aside>" + std::string(6000, 'y') +
                              "-->" + kNote;
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_NE(out.html.find("Body text."), std::string::npos);
  EXPECT_EQ(out.html.find("fake"), std::string::npos);
  // Also with tiny chunks so --> splits across writes.
  ASSERT_TRUE(extract(chapter, "#fn1", out, 3));
  EXPECT_NE(out.html.find("Body text."), std::string::npos);
}

TEST(FootnotePreview, RoleDocFootnote) {
  FootnotePreview out;
  ASSERT_TRUE(extract("<aside role=\"doc-footnote\" id=\"fn1\"><p>role body</p></aside>", "#fn1", out));
  EXPECT_NE(out.html.find("role body"), std::string::npos);
}

TEST(FootnotePreview, SingleQuotedId) {
  FootnotePreview out;
  ASSERT_TRUE(extract("<aside epub:type='footnote' id='fn1'><p>sq body</p></aside>", "#fn1", out));
  EXPECT_NE(out.html.find("sq body"), std::string::npos);
}

TEST(FootnotePreview, HeadingOutsideH1H4EmptyTitle) {
  FootnotePreview out;
  ASSERT_TRUE(extract("<aside epub:type=\"footnote\" id=\"fn1\"><h5>Small</h5><p>body</p></aside>", "#fn1", out));
  EXPECT_TRUE(out.title.empty());
  EXPECT_NE(out.html.find("Small"), std::string::npos);
}

TEST(FootnotePreview, TitleWhitespaceCollapsedAndSurrogateRejected) {
  FootnotePreview out;
  ASSERT_TRUE(
      extract("<aside epub:type=\"footnote\" id=\"fn1\"><h3>\n  Tom\n   &amp;\n  Jerry &#xD800; </h3><p>b</p></aside>",
              "#fn1", out));
  EXPECT_EQ(out.title, "Tom & Jerry &#xD800;");
}

TEST(FootnotePreview, CommentInsideNoteDropped) {
  // Fake closing tag inside the comment must not end capture, and a
  // comment larger than the preview limit must not count toward it.
  const std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>before</p><!-- </aside>" +
                              std::string(20000, 'c') + "--><p>after</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_NE(out.html.find("before"), std::string::npos);
  EXPECT_NE(out.html.find("after"), std::string::npos);
  EXPECT_EQ(out.html.find("<!--"), std::string::npos);
  EXPECT_EQ(out.html.find("ccc"), std::string::npos);
  // Tiny chunks so <!-- and --> split across writes.
  ASSERT_TRUE(extract(chapter, "#fn1", out, 3));
  EXPECT_NE(out.html.find("after"), std::string::npos);
  EXPECT_EQ(out.html.find("ccc"), std::string::npos);
}

TEST(FootnotePreview, OversizeOpeningTagFallsBack) {
  // Opening tag over MAX_TAG_BYTES is skipped whole; the id inside it is
  // missed and extraction falls back to the normal jump.
  const std::string chapter =
      "<aside epub:type=\"footnote\" data-pad=\"" + std::string(5000, 'p') + "\" id=\"fn1\"><p>body</p></aside>";
  FootnotePreview out;
  EXPECT_FALSE(extract(chapter, "#fn1", out, 1024));
  EXPECT_FALSE(extract(chapter, "#fn1", out, 7));
}

TEST(FootnotePreview, CdataInsideNotePreservedEscaped) {
  // CDATA content is kept as escaped text: fake closing tag inside does
  // not end capture and markup reaches the card escaped.
  const std::string chapter =
      "<aside epub:type=\"footnote\" id=\"fn1\"><p>before</p><![CDATA[ </aside> <p>secret & more</p> ]]>"
      "<p>after</p></aside>";
  FootnotePreview out;
  for (const size_t chunk : {1024, 3, 1}) {
    ASSERT_TRUE(extract(chapter, "#fn1", out, chunk));
    EXPECT_NE(out.html.find("after"), std::string::npos);
    EXPECT_NE(out.html.find("&lt;/aside&gt;"), std::string::npos);
    EXPECT_NE(out.html.find("&lt;p&gt;secret &amp; more&lt;/p&gt;"), std::string::npos);
    EXPECT_EQ(out.html.find("<p>secret"), std::string::npos);
  }
  // Escaped CDATA counts toward the preview limit.
  const std::string big =
      "<aside epub:type=\"footnote\" id=\"fn1\"><![CDATA[" + std::string(20000, 'x') + "]]></aside>";
  ASSERT_TRUE(extract(big, "#fn1", out, 1024));
  EXPECT_LE(out.html.size(), 12288u);
  ASSERT_TRUE(extract(big, "#fn1", out, 3));
  // CDATA before the note with a fake aside inside is skipped in search too.
  const std::string chapter2 =
      "<![CDATA[<aside epub:type=\"footnote\" id=\"fn1\"><p>fake</p></aside>]]>" + std::string(kNote);
  for (const size_t chunk : {1024, 3, 1}) {
    ASSERT_TRUE(extract(chapter2, "#fn1", out, chunk));
    EXPECT_NE(out.html.find("Body text."), std::string::npos);
    EXPECT_EQ(out.html.find("fake"), std::string::npos);
  }
}

TEST(FootnotePreview, CommentCdataMutualNestingSearch) {
  // --> and <!-- inside CDATA do not affect it; <![CDATA[ and ]]> inside a
  // comment do not affect it. Fake asides in either must not match.
  const std::string chapter =
      "<![CDATA[ --> <!-- <aside epub:type=\"footnote\" id=\"fn1\"><p>fake1</p></aside> ]]>"
      "<!-- <![CDATA[ ]]> <aside epub:type=\"footnote\" id=\"fn1\"><p>fake2</p></aside> -->" +
      std::string(kNote);
  FootnotePreview out;
  for (const size_t chunk : {1024, 3, 1}) {
    ASSERT_TRUE(extract(chapter, "#fn1", out, chunk));
    EXPECT_NE(out.html.find("Body text."), std::string::npos);
    EXPECT_EQ(out.html.find("fake"), std::string::npos);
  }
}

TEST(FootnotePreview, CommentCdataMutualNestingCapture) {
  const std::string chapter =
      "<aside epub:type=\"footnote\" id=\"fn1\"><p>before</p>"
      "<![CDATA[ --> <!-- </aside> ]]>"
      "<!-- <![CDATA[ ]]> </aside> -->"
      "<p>after</p></aside>";
  FootnotePreview out;
  for (const size_t chunk : {1024, 3, 1}) {
    ASSERT_TRUE(extract(chapter, "#fn1", out, chunk));
    EXPECT_NE(out.html.find("after"), std::string::npos);
    EXPECT_NE(out.html.find("--&gt;"), std::string::npos);
    EXPECT_NE(out.html.find("&lt;!--"), std::string::npos);
    EXPECT_NE(out.html.find("&lt;/aside&gt;"), std::string::npos);
    EXPECT_EQ(out.html.find("<![CDATA["), std::string::npos);
  }
}

TEST(FootnotePreview, CdataEscapedExactLimit) {
  // '&' escapes to 5 bytes: 3276 * 5 + 4 == 16384 == MAX_PREVIEW_BYTES.
  const std::string exact = std::string(3276, '&') + "abcd";
  FootnotePreview out;
  for (const size_t chunk : {1024, 3}) {
    ASSERT_TRUE(
        extract("<aside epub:type=\"footnote\" id=\"fn1\"><![CDATA[" + exact + "]]></aside>", "#fn1", out, chunk));
    EXPECT_EQ(out.html.size(), 16384u);
    // One byte over the escaped limit truncates instead of falling back.
    ASSERT_TRUE(
        extract("<aside epub:type=\"footnote\" id=\"fn1\"><![CDATA[" + exact + "e]]></aside>", "#fn1", out, chunk));
    EXPECT_LE(out.html.size(), 12288u);
  }
}

TEST(FootnotePreview, CdataHeadingTitleRoundtrip) {
  FootnotePreview out;
  ASSERT_TRUE(extract("<aside epub:type=\"footnote\" id=\"fn1\"><h3><![CDATA[A < B & C]]></h3><p>body</p></aside>",
                      "#fn1", out, 3));
  EXPECT_EQ(out.title, "A < B & C");
  EXPECT_EQ(out.html.find("A &lt;"), std::string::npos);  // heading cut
  EXPECT_NE(out.html.find("body"), std::string::npos);
}

TEST(FootnotePreview, UnquotedId) {
  FootnotePreview out;
  ASSERT_TRUE(extract("<aside epub:type=footnote id=fn1><p>uq body</p></aside>", "#fn1", out));
  EXPECT_NE(out.html.find("uq body"), std::string::npos);
  // Unquoted value followed by /> on another element before the note.
  ASSERT_TRUE(extract("<p><br class=x/></p><aside epub:type=\"footnote\" id=\"fn1\"><p>body</p></aside>", "#fn1", out));
  EXPECT_NE(out.html.find("body"), std::string::npos);
}

TEST(FootnotePreview, NestedHeadingSpanTitle) {
  FootnotePreview out;
  ASSERT_TRUE(
      extract("<aside epub:type=\"footnote\" id=\"fn1\"><h3><span>Name</span></h3><p>body</p></aside>", "#fn1", out));
  EXPECT_EQ(out.title, "Name");
  EXPECT_EQ(out.html.find("Name"), std::string::npos);
  EXPECT_NE(out.html.find("body"), std::string::npos);
}

TEST(FootnotePreview, BacklinkKept) {
  FootnotePreview out;
  ASSERT_TRUE(
      extract("<aside epub:type=\"footnote\" id=\"fn1\"><p>body <a href=\"#ref1\">back</a></p></aside>", "#fn1", out));
  EXPECT_NE(out.html.find("href=\"#ref1\""), std::string::npos);
}

TEST(FootnotePreview, OpeningTagExactlyAtLimit) {
  // tagEnd == MAX_TAG_BYTES (4096) passes; one byte more falls back.
  const std::string prefix = "<aside epub:type=\"footnote\" data-pad=\"";
  const std::string suffix = "\" id=\"fn1\">";
  const size_t pad = 4097 - prefix.size() - suffix.size();  // tagEnd == 4096
  FootnotePreview out;
  ASSERT_TRUE(extract(prefix + std::string(pad, 'p') + suffix + "<p>body</p></aside>", "#fn1", out, 1024));
  EXPECT_NE(out.html.find("body"), std::string::npos);
  EXPECT_FALSE(extract(prefix + std::string(pad + 1, 'p') + suffix + "<p>body</p></aside>", "#fn1", out, 1024));
  EXPECT_FALSE(extract(prefix + std::string(pad + 1, 'p') + suffix + "<p>body</p></aside>", "#fn1", out, 7));
}

TEST(FootnotePreview, LongNoteTruncatedAtParagraph) {
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><h3>Name</h3>";
  for (int i = 0; i < 40; i++) chapter += "<p>Paragraph " + std::to_string(i) + " " + std::string(600, 'w') + "</p>";
  chapter += "</aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_EQ(out.title, "Name");
  EXPECT_LE(out.html.size(), 12288u);
  EXPECT_NE(out.html.find("Paragraph 0"), std::string::npos);
  EXPECT_EQ(out.html.find("Paragraph 39"), std::string::npos);
  EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
  // Ends at a paragraph boundary before the ellipsis paragraph.
  EXPECT_NE(out.html.find("</p><p>\xe2\x80\xa6</p>"), std::string::npos);
}

TEST(FootnotePreview, SingleHugeParagraphPlainPreview) {
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>";
  for (int i = 0; i < 4000; i++) chapter += "word ";
  chapter += "</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_LE(out.html.size(), 12288u);
  EXPECT_NE(out.html.find("word word"), std::string::npos);
  EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
  EXPECT_NE(out.html.find("</p>"), std::string::npos);
}

TEST(FootnotePreview, TruncationClosesNestedTags) {
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><div><p>first</p><div><span>";
  chapter += std::string(20000, 'z');
  chapter += "</span></div></div></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_LE(out.html.size(), 12288u);
  EXPECT_NE(out.html.find("first"), std::string::npos);
  EXPECT_NE(out.html.find("</div>"), std::string::npos);
  EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
}

TEST(FootnotePreview, TruncationDoesNotSplitEntity) {
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>";
  for (int i = 0; i < 3000; i++) chapter += "a &amp; ";
  chapter += "</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_LE(out.html.size(), 12288u);
  // No partial entity at the cut: every & starts a complete &amp;.
  size_t pos = 0;
  while ((pos = out.html.find('&', pos)) != std::string::npos) {
    EXPECT_EQ(out.html.compare(pos, 5, "&amp;"), 0);
    pos += 5;
  }
}

TEST(FootnotePreview, TruncationDoesNotCutInsideTag) {
  // One huge paragraph of inline spans: no block checkpoint, so the cut
  // lands wherever the budget ends. It must not slice a <span ...> tag
  // (its attribute contains a space safeCut could pick).
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>";
  for (int i = 0; i < 1200; i++) chapter += "<span class=\"a b\">word </span>";
  chapter += "</p></aside>";
  ASSERT_GT(chapter.size(), 20000u);
  FootnotePreview out;
  for (const size_t chunk : {1024, 7, 1}) {
    ASSERT_TRUE(extract(chapter, "#fn1", out, chunk));
    EXPECT_LE(out.html.size(), 12288u);
    EXPECT_NE(out.html.find("word"), std::string::npos);
    // Every '<' is closed by a later '>' with no unmatched '<' between.
    size_t pos = 0;
    while ((pos = out.html.find('<', pos)) != std::string::npos) {
      const size_t gt = out.html.find('>', pos);
      ASSERT_NE(gt, std::string::npos) << "unmatched < at " << pos << " chunk " << chunk;
      const size_t nextLt = out.html.find('<', pos + 1);
      EXPECT_TRUE(nextLt == std::string::npos || nextLt > gt) << "unmatched < at " << pos;
      pos = gt + 1;
    }
    const std::string tail = "<p>\xe2\x80\xa6</p>";
    ASSERT_GE(out.html.size(), tail.size());
    EXPECT_EQ(out.html.compare(out.html.size() - tail.size(), tail.size(), tail), 0);
  }
}

TEST(FootnotePreview, PlainPreviewPreservesHeading) {
  // Overflow without a block checkpoint goes through the plain-text
  // branch; the heading must survive so the card still gets a title,
  // without duplicating it in the body.
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><h3>Name</h3><p>";
  for (int i = 0; i < 1200; i++) chapter += "<span class=\"a b\">word </span>";
  chapter += "</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_EQ(out.title, "Name");
  EXPECT_EQ(out.html.find("Name"), std::string::npos);
  EXPECT_NE(out.html.find("word"), std::string::npos);
  EXPECT_LE(out.html.size(), 12288u);
}

TEST(FootnotePreview, EarlyCheckpointFilledFromNextParagraph) {
  // First block closes early, second is huge: preview fills from the
  // second paragraph instead of showing only the first lines. This is
  // the branch that cuts raw HTML, so it must never slice inside a
  // <span class="a b"> tag; varying the first paragraph length moves
  // the cut through every position inside that tag.
  for (int pad = 0; pad <= 40; pad++) {
    std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>short" + std::string(pad, 'x') + "</p><p>";
    for (int i = 0; i < 1200; i++) chapter += "<span class=\"a b\">word </span>";
    chapter += "</p></aside>";
    FootnotePreview out;
    for (const size_t chunk : {1024, 7, 1}) {
      ASSERT_TRUE(extract(chapter, "#fn1", out, chunk)) << "pad " << pad << " chunk " << chunk;
      EXPECT_LE(out.html.size(), 12288u);
      EXPECT_GT(out.html.size(), 6000u);
      EXPECT_NE(out.html.find("short"), std::string::npos);
      EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
      // Every '<' is closed by a later '>' with no unmatched '<' between.
      size_t pos = 0;
      while ((pos = out.html.find('<', pos)) != std::string::npos) {
        const size_t gt = out.html.find('>', pos);
        ASSERT_NE(gt, std::string::npos) << "unmatched < at " << pos << " pad " << pad << " chunk " << chunk;
        const size_t nextLt = out.html.find('<', pos + 1);
        EXPECT_TRUE(nextLt == std::string::npos || nextLt > gt)
            << "unmatched < at " << pos << " pad " << pad << " chunk " << chunk;
        pos = gt + 1;
      }
    }
  }
}

TEST(FootnotePreview, HeapGuardRejectsLowInternalHeap) {
  FootnotePreview out;
  const auto saved = HalMemory::internalHeap;
  HalMemory::internalHeap.freeBytes = 32 * 1024;
  EXPECT_FALSE(extract(kNote, "#fn1", out));
  HalMemory::internalHeap = saved;
  HalMemory::internalHeap.largestBlockBytes = 16 * 1024;
  EXPECT_FALSE(extract(kNote, "#fn1", out));
  HalMemory::internalHeap = saved;
  EXPECT_TRUE(extract(kNote, "#fn1", out));
}

TEST(FootnotePreview, DeepNestingTruncationFallsBackToPlainPreview) {
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>short</p>";
  for (int i = 0; i < 40; i++) chapter += "<div>";
  chapter += std::string(20000, 'x');
  for (int i = 0; i < 40; i++) chapter += "</div>";
  chapter += "</aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out));
  EXPECT_LE(out.html.size(), 12288u);
  EXPECT_EQ(out.html.find("<div>"), std::string::npos);  // plain preview, no incomplete closers
  EXPECT_NE(out.html.find("short"), std::string::npos);
  EXPECT_NE(out.html.find("\xe2\x80\xa6"), std::string::npos);
}

TEST(FootnotePreview, PlainPreviewQuoteAwareTagStrip) {
  // '>' inside an attribute value must not end the tag in the plain-text
  // branch, or attribute text leaks into the preview body.
  std::string chapter = "<aside epub:type=\"footnote\" id=\"fn1\"><p>";
  for (int i = 0; i < 1200; i++) chapter += "<span title=\"a>b\">word </span>";
  chapter += "</p></aside>";
  FootnotePreview out;
  ASSERT_TRUE(extract(chapter, "#fn1", out, 1024));
  EXPECT_NE(out.html.find("word"), std::string::npos);
  EXPECT_EQ(out.html.find("a>b"), std::string::npos);
  EXPECT_EQ(out.html.find("title"), std::string::npos);
  EXPECT_LE(out.html.size(), 12288u);
}
