#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// ReadAny library index, streamed to SD.
//
// A real account has hundreds of books (the reference one has 441), so the
// manifest is ~100 KB and cannot go through the 32 KB sync buffer or into a
// std::vector. refresh() downloads it to the card and rewrites a compact
// line-per-book index with a streaming JSON parser; the UI pages that index.
//
// Index format, one book per line, tab separated:
//   <uuid>\t<fileSize>\t<folderName>\n
// folderName has tabs and newlines replaced with spaces. Lines are read in
// fixed-size pages, so memory does not grow with the library.
namespace readanylib {

struct Entry {
  std::string id;          // 36-char book UUID
  std::string folderName;  // "<Title>-<uuid>"
  uint64_t fileSize = 0;
};

constexpr const char* MANIFEST_PATH = "/.readany/manifest.json";
constexpr const char* INDEX_PATH = "/.readany/library.txt";
constexpr const char* INDEX_TMP_PATH = "/.readany/library.txt.tmp";

// Downloads {rootUrl}/data/file-manifest.json to the card and rewrites the
// index from it. `rootUrl` is the already-resolved server+Remote Folder root.
// Returns false on download or parse failure; on failure the previous index is
// left intact (the new one is built beside it and renamed at the end).
bool refresh(const std::string& rootUrl, const std::string& username, const std::string& password);

// Reads up to `count` entries starting at `offset`. Returns false only on IO
// error; a short result means the index ended.
bool loadPage(size_t offset, size_t count, std::vector<Entry>& out);

// Number of books in the index. Reads the file, does not cache in RAM.
size_t count();

// Removes the index and the downloaded manifest.
void clear();

}  // namespace readanylib
