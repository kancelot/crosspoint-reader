#pragma once
#include <Print.h>
#include <algorithm>
#include <string>
// Host stub: one spine item whose contents the test sets.
class Epub {
 public:
  struct SpineItem { std::string href; };
  std::string contents;
  size_t chunkSize = 1024;
  int resolveHrefToSpineIndex(const std::string&) const { return 0; }
  int getSpineItemsCount() const { return 1; }
  SpineItem getSpineItem(int) const { return {"chapter.xhtml"}; }
  bool readItemContentsToStream(const std::string&, Print& out, size_t, bool = false) const {
    size_t pos = 0;
    while (pos < contents.size()) {
      const size_t n = std::min(chunkSize, contents.size() - pos);
      if (out.write(reinterpret_cast<const uint8_t*>(contents.data() + pos), n) == 0) return true;
      pos += n;
    }
    return true;
  }
};
