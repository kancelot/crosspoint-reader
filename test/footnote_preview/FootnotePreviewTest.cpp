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
  ASSERT_TRUE(extract(
      "<aside epub:type=\"footnote\" id=\"n\"><p>a</p><aside><p>inner</p></aside><p>b</p></aside><p>after</p>",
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
  ASSERT_TRUE(extract("<aside epub:type=\"footnote\" id=\"\xc5\xa1" "1\"><p>x</p></aside>", "#%C5%A11", out));
  // Literal '+' is preserved, malformed escape left as-is.
  ASSERT_TRUE(extract("<aside epub:type=\"footnote\" id=\"a+b%zz\"><p>x</p></aside>", "#a+b%zz", out));
}

TEST(FootnotePreview, OversizeFallsBack) {
  const std::string chapter =
      "<aside epub:type=\"footnote\" id=\"big\"><p>" + std::string(20000, 'y') + "</p></aside>";
  FootnotePreview out;
  EXPECT_FALSE(extract(chapter, "#big", out));
}

TEST(FootnotePreview, NonFootnoteFallsBack) {
  FootnotePreview out;
  EXPECT_FALSE(extract("<div id=\"fn1\"><p>x</p></div>", "#fn1", out));
  EXPECT_FALSE(extract(kNote, "#missing", out));
}
