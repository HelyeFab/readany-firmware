#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Pure ReadAny wire-format code: no network, no storage, so the host tests can run it.
// The contract is readany-firmware-protocol.md; section numbers below refer to it.

// One EPUB from {data}/file-manifest.json (§3.1).
struct ReadAnyBook {
  std::string id;          // UUID, the last 36 characters of folderName
  std::string folderName;  // "Title-<uuid>"
  std::string filePath;    // as published by the app, e.g. "/readany/data/books/…/Title.epub"
  uint64_t fileSize = 0;   // 0 when the manifest does not give one
};

// The newest peer position for one book (§3.2). The caller fills id; the merge fills the rest.
struct ReadAnyPeerProgress {
  std::string id;
  bool found = false;
  double progress = 0;            // 0..1
  std::string cfi;                // empty when the peer had none; never required
  int64_t progressUpdatedAt = 0;  // the winning record's progress_updated_at, else its updated_at
  int64_t latestSeenMs = 0;       // greatest timestamp seen for this id in any peer record
};

namespace readany {

constexpr size_t UUID_LENGTH = 36;
// "x3-" + 12 hex digits.
constexpr size_t DEVICE_ID_LENGTH = 15;
// Each entry holds three short strings (~200 bytes in total), so the cap keeps the list under ~16 KB.
constexpr size_t MAX_BOOKS = 64;
// One GET per peer; a household rarely has more than a few devices.
constexpr size_t MAX_PEER_DEVICES = 8;
// Longest peer id accepted from index.json; longer ids are skipped.
constexpr size_t MAX_PEER_ID_LENGTH = 64;

// Writes "x3-" + 12 lowercase hex digits and a terminator into out.
void formatDeviceId(const uint8_t mac[6], char out[DEVICE_ID_LENGTH + 1]);

bool isUuid(const char* text, size_t length);
// The id is the last 36 characters of folderName, after a '-'.
bool bookIdFromFolderName(const char* folderName, std::string& id);
// Case-insensitive ".epub" suffix.
bool isEpubPath(const char* path);
// Ids are used in a file name: letters, digits, '-' and '_' only.
bool isSafeDeviceId(const char* id);

// The app writes MAX(progress_updated_at + 1, now), so a push must be strictly newer than the
// peer value it read (§4 rule 2). peerValue <= 0 means no peer value is known.
int64_t nextProgressUpdatedAt(int64_t nowMs, int64_t peerValue);

// Parses file-manifest.json into out, keeping only EPUB entries with a valid book id.
// Stops after maxBooks entries and sets truncated. False when the text is not a manifest.
bool parseManifest(const char* json, size_t length, std::vector<ReadAnyBook>& out, size_t maxBooks,
                   bool* truncated = nullptr);

// Reads the device ids from sync/index.json, skipping ownId and unsafe ids, up to MAX_PEER_DEVICES.
bool parsePeerDeviceIds(const char* json, size_t length, const char* ownId, std::vector<std::string>& ids);

// Folds the records of one device-*.json into books: for each requested id, the record with the
// greatest progress_updated_at (else updated_at) wins. Records without a numeric progress in 0..1
// or without any timestamp are ignored. False when the text is not a device file.
bool mergePeerRecords(const char* json, size_t length, std::vector<ReadAnyPeerProgress>& books);

// Writes the §4 push document with exactly one four-field record. cfi may be empty.
// Returns the length written, or 0 when it does not fit in size bytes with its terminator.
size_t serializeProgress(const char* deviceId, int64_t timestampMs, const char* bookId, double progress,
                         const char* cfi, int64_t progressUpdatedAtMs, char* out, size_t size);

// Download URL for a manifest filePath: baseUrl + the part from "/data/books/" on, percent-encoded.
// Empty when filePath has no "/data/books/" segment.
std::string bookUrl(const std::string& baseUrl, const std::string& filePath);

}  // namespace readany
