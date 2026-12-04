#include "ReadAnyLink.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cctype>
#include <cstdio>

namespace {

std::string sidecarPath(const std::string& bookPath) { return bookPath + ".anyid"; }

}  // namespace

namespace readanylink {

bool isBookId(const std::string& id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    const char c = id[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!std::isxdigit(static_cast<unsigned char>(c))) {
      return false;
    }
  }
  return true;
}

std::string bookIdFor(const std::string& bookPath) {
  const std::string path = sidecarPath(bookPath);
  HalFile file;
  if (!Storage.openFileForRead("RDA", path, file)) return {};

  char buffer[64] = {};
  const int read = file.read(buffer, sizeof(buffer) - 1);
  if (read <= 0) return {};

  std::string id;
  for (int i = 0; i < read; ++i) {
    const char c = buffer[i];
    if (c == '\n' || c == '\r' || c == ' ' || c == '\t') break;
    id.push_back(c);
  }
  if (!isBookId(id)) {
    LOG_ERR("RDA", "Ignoring malformed %s", path.c_str());
    return {};
  }
  return id;
}

bool writeBookId(const std::string& bookPath, const std::string& bookId) {
  if (!isBookId(bookId)) {
    LOG_ERR("RDA", "Refusing to link a non-UUID book id");
    return false;
  }
  const std::string path = sidecarPath(bookPath);
  HalFile file;
  if (!Storage.openFileForWrite("RDA", path, file)) {
    LOG_ERR("RDA", "Cannot write %s", path.c_str());
    return false;
  }
  const size_t written = file.write(reinterpret_cast<const uint8_t*>(bookId.data()), bookId.size());
  file.close();
  return written == bookId.size();
}

void forget(const std::string& bookPath) { Storage.remove(sidecarPath(bookPath).c_str()); }

}  // namespace readanylink
