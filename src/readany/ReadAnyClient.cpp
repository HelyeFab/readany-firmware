#include "ReadAnyClient.h"

#include <BuildScratch.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <StreamingJsonParser.h>
#include <TrustedTime.h>

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "ReadAnyConfig.h"
#include "network/HttpDownloader.h"

namespace {

constexpr const char* PEER_PATH = "/.readany/peer.json";
constexpr size_t PEER_CHUNK_SIZE = 2048;

// Depths of tables.books.records[i] fields: root object 1, tables 2, books 3, records array 4, record 5.
constexpr int TABLES_DEPTH = 2;
constexpr int BOOKS_DEPTH = 3;
constexpr int RECORDS_DEPTH = 4;
constexpr int RECORD_DEPTH = 5;

// SAX state for one device-*.json. Only the current record is held, so memory does not grow with the file.
// Applies the same rules as readany::mergePeerRecords().
struct PeerScan {
  std::vector<ReadAnyPeerProgress>* books = nullptr;
  int depth = 0;
  bool rootIsObject = false;
  bool rootSeen = false;
  bool inTables = false;
  bool inBooks = false;
  bool inRecords = false;
  bool inRecord = false;
  // Longest key read is "progress_updated_at"; longer keys are stored as empty.
  char key[24] = {};

  char id[readany::UUID_LENGTH + 1] = {};
  bool hasProgress = false;
  double progress = 0;
  int64_t progressAt = 0;
  int64_t updatedAt = 0;
  // Reuses its capacity across records; at most the parser's 2 KB token, as longer strings are dropped.
  std::string cfi;

  void reset() {
    depth = 0;
    rootIsObject = rootSeen = inTables = inBooks = inRecords = inRecord = false;
    key[0] = '\0';
  }
  bool keyIs(const char* name) const { return strcmp(key, name) == 0; }
  bool inRecordField() const { return inRecord && depth == RECORD_DEPTH; }
};

// Same acceptance as readTimestamp() in ReadAnyProtocol.cpp: integers as written, floats when positive and finite.
int64_t parseTimestamp(const char* text) {
  if (!strpbrk(text, ".eE")) {
    errno = 0;
    char* end = nullptr;
    const long long value = strtoll(text, &end, 10);
    return (errno == 0 && end != text && *end == '\0') ? static_cast<int64_t>(value) : 0;
  }
  char* end = nullptr;
  const double value = strtod(text, &end);
  if (end == text || *end != '\0') return 0;
  return (std::isfinite(value) && value > 0 && value < 9.0e15) ? static_cast<int64_t>(value) : 0;
}

void finishRecord(PeerScan& scan) {
  ReadAnyPeerProgress* book = nullptr;
  for (auto& candidate : *scan.books) {
    if (candidate.id == scan.id) {
      book = &candidate;
      break;
    }
  }
  if (!book) return;

  const int64_t latest = scan.progressAt > scan.updatedAt ? scan.progressAt : scan.updatedAt;
  if (latest > book->latestSeenMs) book->latestSeenMs = latest;

  if (!scan.hasProgress || !(scan.progress >= 0.0 && scan.progress <= 1.0)) return;
  const int64_t stamp = scan.progressAt > 0 ? scan.progressAt : scan.updatedAt;
  if (stamp <= 0 || (book->found && stamp <= book->progressUpdatedAt)) return;

  book->found = true;
  book->progress = scan.progress;
  book->progressUpdatedAt = stamp;
  book->cfi = scan.cfi;
}

void onKey(void* raw, const char* key, const size_t len) {
  auto& scan = *static_cast<PeerScan*>(raw);
  if (len >= sizeof(scan.key)) {
    scan.key[0] = '\0';
    return;
  }
  memcpy(scan.key, key, len);
  scan.key[len] = '\0';
}

void onString(void* raw, const char* value, const size_t len) {
  auto& scan = *static_cast<PeerScan*>(raw);
  if (!scan.inRecordField()) return;
  if (scan.keyIs("id")) {
    if (len != readany::UUID_LENGTH) return;
    memcpy(scan.id, value, len);
    scan.id[len] = '\0';
  } else if (scan.keyIs("current_cfi")) {
    scan.cfi.assign(value, len);
  }
}

void onNumber(void* raw, const char* value, const size_t len) {
  auto& scan = *static_cast<PeerScan*>(raw);
  if (!scan.inRecordField()) return;
  char text[32];
  if (len >= sizeof(text)) return;
  memcpy(text, value, len);
  text[len] = '\0';
  if (scan.keyIs("progress")) {
    char* end = nullptr;
    const double number = strtod(text, &end);
    if (end != text && *end == '\0') {
      scan.progress = number;
      scan.hasProgress = true;
    }
  } else if (scan.keyIs("progress_updated_at")) {
    scan.progressAt = parseTimestamp(text);
  } else if (scan.keyIs("updated_at")) {
    scan.updatedAt = parseTimestamp(text);
  }
}

void onContainerStart(PeerScan& scan, const bool isObject) {
  ++scan.depth;
  if (scan.depth == 1) {
    scan.rootSeen = true;
    scan.rootIsObject = isObject;
    return;
  }
  if (isObject && scan.depth == TABLES_DEPTH && scan.keyIs("tables")) {
    scan.inTables = true;
  } else if (isObject && scan.depth == BOOKS_DEPTH && scan.inTables && scan.keyIs("books")) {
    scan.inBooks = true;
  } else if (!isObject && scan.depth == RECORDS_DEPTH && scan.inBooks && scan.keyIs("records")) {
    scan.inRecords = true;
  } else if (isObject && scan.depth == RECORD_DEPTH && scan.inRecords) {
    scan.inRecord = true;
    scan.id[0] = '\0';
    scan.hasProgress = false;
    scan.progress = 0;
    scan.progressAt = 0;
    scan.updatedAt = 0;
    scan.cfi.clear();
  }
}

void onContainerEnd(PeerScan& scan) {
  if (scan.depth == RECORD_DEPTH && scan.inRecord) {
    finishRecord(scan);
    scan.inRecord = false;
  } else if (scan.depth == RECORDS_DEPTH) {
    scan.inRecords = false;
  } else if (scan.depth == BOOKS_DEPTH) {
    scan.inBooks = false;
  } else if (scan.depth == TABLES_DEPTH) {
    scan.inTables = false;
  }
  if (scan.depth > 0) --scan.depth;
}

void onObjectStart(void* raw) { onContainerStart(*static_cast<PeerScan*>(raw), true); }
void onArrayStart(void* raw) { onContainerStart(*static_cast<PeerScan*>(raw), false); }
void onContainerEndCallback(void* raw) { onContainerEnd(*static_cast<PeerScan*>(raw)); }
void noopVoid(void*) {}
void noopBool(void*, bool) {}
void noopStr(void*, const char*, size_t) {}

// Streams PEER_PATH through the parser. False on a read error or when the file is not a complete JSON object.
bool scanPeerFile(PeerScan& scan, StreamingJsonParser& parser, char* chunk) {
  HalFile file;
  if (!Storage.openFileForRead("RDA", PEER_PATH, file)) return false;
  scan.reset();
  parser.reset();
  for (;;) {
    const int read = file.read(chunk, PEER_CHUNK_SIZE);
    if (read < 0) return false;
    if (read == 0) break;
    parser.feed(chunk, static_cast<size_t>(read));
    if (parser.hasError()) return false;
  }
  return scan.rootSeen && scan.rootIsObject && scan.depth == 0;
}

}  // namespace

ReadAnyClient::ReadAnyClient() {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  buffer = reinterpret_cast<char*>(buildscratch::claim(BUFFER_SIZE));
#else
  buffer = makeUniqueNoThrow<char[]>(BUFFER_SIZE).release();
#endif
  http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (http) http->setInsecure();
}

ReadAnyClient::~ReadAnyClient() {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  if (buffer) buildscratch::release(reinterpret_cast<uint8_t*>(buffer));
#else
  delete[] buffer;
#endif
}

bool ReadAnyClient::ready() const {
  const auto heap = HalMemory::getDefaultHeap();
  return buffer && http && heap.freeBytes >= 40000 && heap.largestBlockBytes >= 20000;
}

int64_t ReadAnyClient::nowMs() {
  const int64_t seconds = trustedtime::trustedNow();
  return seconds > 0 ? seconds * 1000 : 0;
}

int64_t ReadAnyClient::nextProgressUpdatedAt(const int64_t peerValue) {
  const int64_t now = nowMs();
  return now > 0 ? readany::nextProgressUpdatedAt(now, peerValue) : 0;
}

bool ReadAnyClient::fetchManifest(std::vector<ReadAnyBook>& out, bool* truncated) {
  out.clear();
  size_t received = 0;
  if (!get(READANY_CONFIG.getRootUrl() + "/data/file-manifest.json", received)) return false;
  if (!readany::parseManifest(buffer, received, out, readany::MAX_BOOKS, truncated)) {
    LOG_ERR("RDA", "Invalid manifest");
    return false;
  }
  if (truncated && *truncated) LOG_INF("RDA", "Manifest has more than %u EPUBs", unsigned(readany::MAX_BOOKS));
  return true;
}

bool ReadAnyClient::fetchPeerProgress(std::vector<ReadAnyPeerProgress>& books) {
  for (auto& book : books) {
    book.found = false;
    book.progress = 0;
    book.cfi.clear();
    book.progressUpdatedAt = 0;
    book.latestSeenMs = 0;
  }
  const char* ownId = READANY_CONFIG.getDeviceId();
  if (ownId[0] == '\0') return false;
  const std::string syncUrl = READANY_CONFIG.getRootUrl() + "/sync/";

  size_t received = 0;
  if (!get(syncUrl + "index.json", received)) return false;
  std::vector<std::string> peers;
  if (!readany::parsePeerDeviceIds(buffer, received, ownId, peers)) {
    LOG_ERR("RDA", "Invalid sync index");
    return false;
  }

  if (peers.empty()) return true;

  // Peer files hold every book of the library (hundreds of KB), so they go to the card and are parsed
  // as a stream. The parser is ~2.1 KB (its token buffer); the read chunk borrows the request buffer.
  PeerScan scan;
  scan.books = &books;
  JsonCallbacks callbacks;
  callbacks.ctx = &scan;
  callbacks.onKey = onKey;
  callbacks.onString = onString;
  callbacks.onNumber = onNumber;
  callbacks.onBool = noopBool;
  callbacks.onNull = noopVoid;
  callbacks.onObjectStart = onObjectStart;
  callbacks.onObjectEnd = onContainerEndCallback;
  callbacks.onArrayStart = onArrayStart;
  callbacks.onArrayEnd = onContainerEndCallback;
  callbacks.onStringPrefix = noopStr;  // a string over 2 KB is never an id or a usable CFI
  auto parser = makeUniqueNoThrow<StreamingJsonParser>(callbacks);
  if (!parser) {
    LOG_ERR("RDA", "Out of memory for the JSON parser");
    return false;
  }

  // HttpDownloader opens its own TLS session; drop the kept-alive one so two are never held at once.
  http->end();
  Storage.mkdir("/.readany");
  const std::string& username = READANY_CONFIG.getUsername();
  const std::string& password = READANY_CONFIG.getPassword();

  for (const auto& peer : peers) {
    const auto heap = HalMemory::getDefaultHeap();
    if (heap.freeBytes < HttpDownloader::MIN_TLS_FREE_HEAP ||
        heap.largestBlockBytes < HttpDownloader::MIN_TLS_MAX_ALLOC) {
      LOG_ERR("RDA", "Not enough heap for TLS");
      status = -1;
      return false;
    }
    const auto result = HttpDownloader::downloadToFile(syncUrl + "device-" + peer + ".json", PEER_PATH, nullptr,
                                                       nullptr, username, password);
    const int code = HttpDownloader::lastStatus();
    status = code > 0 ? code : -1;
    if (result != HttpDownloader::OK) {
      if (code == 404) continue;  // listed but never written
      LOG_ERR("RDA", "Device file for %s failed (%d, HTTP %d)", peer.c_str(), int(result), code);
      return false;
    }
    const bool parsed = scanPeerFile(scan, *parser, buffer);
    Storage.remove(PEER_PATH);
    if (!parsed) {
      LOG_ERR("RDA", "Invalid device file for %s", peer.c_str());
      return false;
    }
  }
  return true;
}

bool ReadAnyClient::pushProgress(const std::string& bookId, const double progress, const std::string& cfi,
                                 const int64_t updatedAtMs) {
  const int64_t now = nowMs();
  if (now <= 0 || updatedAtMs <= 0) {
    LOG_ERR("RDA", "Clock untrusted; not pushing");
    return false;
  }
  if (!readany::isUuid(bookId.c_str(), bookId.size())) {
    LOG_ERR("RDA", "Not a book id: %s", bookId.c_str());
    return false;
  }
  const char* deviceId = READANY_CONFIG.getDeviceId();
  if (deviceId[0] == '\0' || !buffer) return false;
  const size_t length = readany::serializeProgress(deviceId, now, bookId.c_str(), progress, cfi.c_str(), updatedAtMs,
                                                   buffer, BUFFER_SIZE);
  if (length == 0) {
    LOG_ERR("RDA", "Progress record rejected");
    return false;
  }
  return put(READANY_CONFIG.getRootUrl() + "/sync/device-" + deviceId + ".json", length);
}

bool ReadAnyClient::get(const std::string& url, size_t& received) {
  received = 0;
  if (transfer(url, "GET", 0, received) != 200) return false;
  buffer[received] = '\0';
  return true;
}

bool ReadAnyClient::put(const std::string& url, const size_t length) {
  size_t received = 0;
  const int code = transfer(url, "PUT", length, received);
  // WebDAV answers an overwrite with 204 and a new file with 201.
  return code == 200 || code == 201 || code == 204;
}

int ReadAnyClient::transfer(const std::string& url, const char* method, const size_t payloadSize, size_t& received) {
  status = -1;
  received = 0;
  if (!buffer || !http) return status;
  if (!http->begin(url)) {
    LOG_ERR("RDA", "Invalid URL");
    return status;
  }
  http->setBasicAuth(READANY_CONFIG.getUsername(), READANY_CONFIG.getPassword());
  if (payloadSize > 0) http->addHeader("Content-Type", "application/json");
  // Tracked here rather than through SecureHttpClient::callbackAborted(): the
  // simulator's host shim does not expose that accessor.
  bool overflowed = false;
  const int code = http->sendRequest(method, reinterpret_cast<const uint8_t*>(buffer), payloadSize,
                                     [&](const uint8_t* data, const size_t length) {
                                       // Keep one byte for the terminator.
                                       if (length >= BUFFER_SIZE - received) {
                                         overflowed = true;
                                         return false;
                                       }
                                       memcpy(buffer + received, data, length);
                                       received += length;
                                       return true;
                                     });
  if (overflowed) {
    LOG_ERR("RDA", "%s response exceeds %u bytes", method, unsigned(BUFFER_SIZE));
    return status;
  }
  if (code < 0 || !http->responseComplete()) {
    LOG_ERR("RDA", "%s failed: HTTP %d (complete=%d)", method, code, http->responseComplete());
    return status;
  }
  status = code;
  if (code < 200 || code >= 300) LOG_ERR("RDA", "%s HTTP %d", method, code);
  return status;
}
