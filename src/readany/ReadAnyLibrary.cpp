#include "ReadAnyLibrary.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <StreamingJsonParser.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <strings.h>
#include <utility>

#include "network/HttpDownloader.h"

namespace {

// One manifest book entry, assembled across callbacks. Heap-allocated: the
// std::strings and the parser together are too much for a task stack.
struct Context {
  HalFile* out = nullptr;
  int depth = 0;
  bool inBooks = false;
  bool haveEntry = false;
  std::string lastKey;
  readanylib::Entry entry;
  std::string filePath;
  size_t written = 0;
  bool failed = false;
};

void writeEntry(Context& ctx) {
  if (!ctx.haveEntry) return;
  ctx.haveEntry = false;

  const bool isEpub = ctx.filePath.size() > 5 &&
                      strcasecmp(ctx.filePath.c_str() + ctx.filePath.size() - 5, ".epub") == 0;
  if (!isEpub || ctx.entry.id.size() != 36) return;

  // Keep the record single-line: folder names come from book titles.
  for (char& c : ctx.entry.folderName) {
    if (c == '\t' || c == '\n' || c == '\r') c = ' ';
  }
  char line[320];
  const int length = snprintf(line, sizeof(line), "%s\t%llu\t%s\n", ctx.entry.id.c_str(),
                              static_cast<unsigned long long>(ctx.entry.fileSize), ctx.entry.folderName.c_str());
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(line)) return;
  if (ctx.out->write(reinterpret_cast<const uint8_t*>(line), static_cast<size_t>(length)) !=
      static_cast<size_t>(length)) {
    ctx.failed = true;
    return;
  }
  ++ctx.written;
}

void onKey(void* raw, const char* key, size_t len) {
  auto& ctx = *static_cast<Context*>(raw);
  ctx.lastKey.assign(key, len);
}

void onString(void* raw, const char* value, size_t len) {
  auto& ctx = *static_cast<Context*>(raw);
  if (!ctx.inBooks || ctx.depth != 3) return;
  if (ctx.lastKey == "folderName") {
    ctx.entry.folderName.assign(value, len);
  } else if (ctx.lastKey == "filePath") {
    ctx.filePath.assign(value, len);
  }
}

void onNumber(void* raw, const char* value, size_t len) {
  auto& ctx = *static_cast<Context*>(raw);
  if (!ctx.inBooks || ctx.depth != 3 || ctx.lastKey != "fileSize") return;
  char buffer[24];
  if (len >= sizeof(buffer)) return;
  memcpy(buffer, value, len);
  buffer[len] = '\0';
  ctx.entry.fileSize = strtoull(buffer, nullptr, 10);
}

void onObjectStart(void* raw) {
  auto& ctx = *static_cast<Context*>(raw);
  ++ctx.depth;
  if (ctx.depth == 2 && ctx.lastKey == "books") {
    ctx.inBooks = true;
  } else if (ctx.depth == 3 && ctx.inBooks) {
    ctx.entry = readanylib::Entry{};
    ctx.entry.id = ctx.lastKey;
    ctx.filePath.clear();
    ctx.haveEntry = true;
  }
}

void onObjectEnd(void* raw) {
  auto& ctx = *static_cast<Context*>(raw);
  if (ctx.depth == 3 && ctx.inBooks) {
    writeEntry(ctx);
  } else if (ctx.depth == 2 && ctx.inBooks) {
    ctx.inBooks = false;
  }
  if (ctx.depth > 0) --ctx.depth;
}

void noopVoid(void*) {}
void noopBool(void*, bool) {}
void noopStr(void*, const char*, size_t) {}

// Buffered line reader, so paging the index never loads the whole file.
struct LineReader {
  HalFile* file = nullptr;
  char data[512];
  size_t length = 0;
  size_t position = 0;

  int nextChar() {
    if (position == length) {
      const int read = file->read(data, sizeof(data));
      if (read <= 0) return -1;
      length = static_cast<size_t>(read);
      position = 0;
    }
    return static_cast<unsigned char>(data[position++]);
  }

  bool nextLine(std::string& out) {
    out.clear();
    bool any = false;
    for (;;) {
      const int c = nextChar();
      if (c < 0) return any;
      any = true;
      if (c == '\n') return true;
      if (out.size() < 300) out.push_back(static_cast<char>(c));
    }
  }
};

// "<uuid>\t<size>\t<folder>"
bool parseLine(const std::string& line, readanylib::Entry& out) {
  const size_t firstTab = line.find('\t');
  if (firstTab == std::string::npos) return false;
  const size_t secondTab = line.find('\t', firstTab + 1);
  if (secondTab == std::string::npos) return false;
  out.id.assign(line, 0, firstTab);
  if (out.id.size() != 36) return false;
  out.fileSize = strtoull(line.c_str() + firstTab + 1, nullptr, 10);
  out.folderName.assign(line, secondTab + 1, std::string::npos);
  return true;
}

struct Reader {
  std::unique_ptr<LineReader> lines;
  HalFile file;
};

}  // namespace

namespace readanylib {

bool refresh(const std::string& rootUrl, const std::string& username, const std::string& password) {
  Storage.mkdir("/.readany");

  const std::string url = rootUrl + "/data/file-manifest.json";
  LOG_INF("RDA", "Fetching manifest: %s", url.c_str());
  if (HttpDownloader::downloadToFile(url, MANIFEST_PATH, nullptr, nullptr, username, password) != HttpDownloader::OK) {
    LOG_ERR("RDA", "Manifest download failed (%d)", HttpDownloader::lastStatus());
    return false;
  }

  auto context = makeUniqueNoThrow<Context>();
  auto chunk = makeUniqueNoThrow<char[]>(2048);
  if (!context || !chunk) {
    LOG_ERR("RDA", "Out of memory streaming the manifest");
    return false;
  }

  JsonCallbacks callbacks;
  callbacks.ctx = context.get();
  callbacks.onKey = onKey;
  callbacks.onString = onString;
  callbacks.onNumber = onNumber;
  callbacks.onBool = noopBool;
  callbacks.onNull = noopVoid;
  callbacks.onObjectStart = onObjectStart;
  callbacks.onObjectEnd = onObjectEnd;
  callbacks.onArrayStart = noopVoid;
  callbacks.onArrayEnd = noopVoid;
  callbacks.onStringPrefix = noopStr;

  auto parser = makeUniqueNoThrow<StreamingJsonParser>(callbacks);
  if (!parser) {
    LOG_ERR("RDA", "Out of memory for the JSON parser");
    return false;
  }

  {
    HalFile manifest;
    if (!Storage.openFileForRead("RDA", MANIFEST_PATH, manifest)) {
      LOG_ERR("RDA", "Cannot reopen downloaded manifest");
      return false;
    }
    HalFile index;
    if (!Storage.openFileForWrite("RDA", INDEX_TMP_PATH, index)) {
      LOG_ERR("RDA", "Cannot open index for write");
      return false;
    }
    context->out = &index;

    for (;;) {
      const int read = manifest.read(chunk.get(), 2048);
      if (read < 0) {
        LOG_ERR("RDA", "Manifest read error");
        return false;
      }
      if (read == 0) break;
      parser->feed(chunk.get(), static_cast<size_t>(read));
      if (parser->hasError()) {
        LOG_ERR("RDA", "Manifest is not valid JSON");
        return false;
      }
    }
    index.flush();
    // Both handles close at the end of this scope, before the rename below.
  }

  if (context->failed) {
    LOG_ERR("RDA", "Index write failed after %u entries", unsigned(context->written));
    return false;
  }

  Storage.remove(INDEX_PATH);
  if (!Storage.rename(INDEX_TMP_PATH, INDEX_PATH)) {
    LOG_ERR("RDA", "Cannot move the index into place");
    return false;
  }
  Storage.remove(MANIFEST_PATH);
  LOG_INF("RDA", "Library index written: %u books", unsigned(context->written));
  return true;
}

bool loadPage(const size_t offset, const size_t count, std::vector<Entry>& out) {
  out.clear();
  auto reader = makeUniqueNoThrow<Reader>();
  if (!reader) return false;
  if (!Storage.openFileForRead("RDA", INDEX_PATH, reader->file)) return false;
  reader->lines = makeUniqueNoThrow<LineReader>();
  if (!reader->lines) return false;
  reader->lines->file = &reader->file;

  std::string line;
  size_t seen = 0;
  while (out.size() < count && reader->lines->nextLine(line)) {
    if (line.empty()) continue;
    Entry entry;
    if (!parseLine(line, entry)) continue;
    if (seen++ < offset) continue;
    out.push_back(std::move(entry));
  }
  return true;
}

size_t count() {
  auto reader = makeUniqueNoThrow<Reader>();
  if (!reader) return 0;
  if (!Storage.openFileForRead("RDA", INDEX_PATH, reader->file)) return 0;
  reader->lines = makeUniqueNoThrow<LineReader>();
  if (!reader->lines) return 0;
  reader->lines->file = &reader->file;

  std::string line;
  size_t total = 0;
  while (reader->lines->nextLine(line)) {
    if (!line.empty()) ++total;
  }
  return total;
}

void clear() {
  Storage.remove(INDEX_PATH);
  Storage.remove(MANIFEST_PATH);
}

}  // namespace readanylib
