#pragma once

#include <string>

class Epub;

// Result of extracting one footnote entry for the dictionary-style card.
struct FootnotePreview {
  std::string title;
  std::string html;
};

// Extracts the footnote entry an internal href points at, but only when the
// target element is an <aside epub:type="footnote"> (role="doc-footnote" is
// also accepted). Returns false for any other target, an oversize entry, or
// any read/parse failure; the caller then falls back to the normal jump.
// The captured inner HTML is capped at the dictionary viewer's styled limit.
bool extractFootnotePreview(const Epub& epub, const std::string& href, int currentSpineIndex,
                            FootnotePreview& out);
