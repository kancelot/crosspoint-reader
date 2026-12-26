#include <gtest/gtest.h>

#include <string>

#include "Epub.h"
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

TEST(FootnotePreview, OversizeFallsBack) {
  const std::string chapter = "<aside epub:type=\"footnote\" id=\"big\"><p>" + std::string(20000, 'y') + "</p></aside>";
  FootnotePreview out;
  EXPECT_FALSE(extract(chapter, "#big", out));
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
  const std::string chapter = "<aside epub:type=\"footnote\" data-pad=\"" + std::string(5000, 'p') +
                              "\" id=\"fn1\"><p>body</p></aside>";
  FootnotePreview out;
  EXPECT_FALSE(extract(chapter, "#fn1", out, 1024));
  EXPECT_FALSE(extract(chapter, "#fn1", out, 7));
}
