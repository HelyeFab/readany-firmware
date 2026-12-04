#pragma once

#include <string>

// Links a local EPUB to the ReadAny book id it was downloaded as.
//
// The id is the UUID that names the book's folder in the manifest
// (`/readany/data/books/{title}-{uuid}/`). It cannot be derived from the file:
// the manifest links id -> WebDAV path, and the card copy keeps only a name.
// So the id travels with the book as a small sidecar, "<book path>.anyid",
// holding the 36 characters. A book without a sidecar simply does not sync.
namespace readanylink {

// 36-char id from "<bookPath>.anyid", or empty when absent/malformed.
std::string bookIdFor(const std::string& bookPath);

// Writes the sidecar. False when the id is not a UUID or the write fails.
bool writeBookId(const std::string& bookPath, const std::string& bookId);

// Removes the sidecar (book deleted or re-linked).
void forget(const std::string& bookPath);

// True when `id` is a lowercase-or-uppercase UUID v4 shape (36 chars, hyphens at
// 8/13/18/23). Shared with the client so both agree on what may be pushed.
bool isBookId(const std::string& id);

}  // namespace readanylink
