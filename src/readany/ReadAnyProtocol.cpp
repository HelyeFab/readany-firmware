#include "ReadAnyProtocol.h"

#include <ArduinoJson.h>
#include <strings.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace readany {

namespace {

// Deep enough for tables.books.records[].field; deeper input is rejected.
constexpr uint8_t NESTING_LIMIT = 8;

bool isHex(const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// Timestamps are Date.now() integers; a value written as a float is still accepted.
int64_t readTimestamp(JsonVariantConst value) {
  if (value.is<int64_t>()) return value.as<int64_t>();
  if (value.is<double>()) {
    const double number = value.as<double>();
    if (std::isfinite(number) && number > 0 && number < 9.0e15) return static_cast<int64_t>(number);
  }
  return 0;
}

bool parse(JsonDocument& doc, const char* json, const size_t length, const JsonDocument& filter) {
  return !deserializeJson(doc, json, length, DeserializationOption::Filter(filter),
                          DeserializationOption::NestingLimit(NESTING_LIMIT));
}

}  // namespace

void formatDeviceId(const uint8_t mac[6], char out[DEVICE_ID_LENGTH + 1]) {
  snprintf(out, DEVICE_ID_LENGTH + 1, "x3-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

bool isUuid(const char* text, const size_t length) {
  if (!text || length != UUID_LENGTH) return false;
  for (size_t i = 0; i < length; ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? text[i] != '-' : !isHex(text[i])) return false;
  }
  return true;
}

bool bookIdFromFolderName(const char* folderName, std::string& id) {
  if (!folderName) return false;
  const size_t length = strlen(folderName);
  // At least one title character, then '-' and the UUID.
  if (length < UUID_LENGTH + 2) return false;
  const char* uuid = folderName + length - UUID_LENGTH;
  if (uuid[-1] != '-' || !isUuid(uuid, UUID_LENGTH)) return false;
  id.assign(uuid, UUID_LENGTH);
  return true;
}

bool isEpubPath(const char* path) {
  if (!path) return false;
  const size_t length = strlen(path);
  return length > 5 && strcasecmp(path + length - 5, ".epub") == 0;
}

bool isSafeDeviceId(const char* id) {
  if (!id || !*id) return false;
  size_t length = 0;
  for (const char* c = id; *c; ++c, ++length) {
    const bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' ||
                    *c == '_';
    if (!ok || length >= MAX_PEER_ID_LENGTH) return false;
  }
  return true;
}

int64_t nextProgressUpdatedAt(const int64_t nowMs, const int64_t peerValue) {
  if (peerValue <= 0) return nowMs;
  return nowMs > peerValue ? nowMs : peerValue + 1;
}

bool parseManifest(const char* json, const size_t length, std::vector<ReadAnyBook>& out, const size_t maxBooks,
                   bool* truncated) {
  out.clear();
  if (truncated) *truncated = false;
  // The filter drops coverPath, updatedAt and anything new, so the document stays small.
  JsonDocument filter;
  JsonObject entry = filter["books"]["*"].to<JsonObject>();
  entry["folderName"] = true;
  entry["filePath"] = true;
  entry["fileSize"] = true;
  JsonDocument doc;
  if (!parse(doc, json, length, filter)) return false;
  JsonObjectConst books = doc["books"].as<JsonObjectConst>();
  if (books.isNull()) return false;

  out.reserve(std::min(books.size(), maxBooks));
  for (JsonPairConst pair : books) {
    JsonObjectConst book = pair.value().as<JsonObjectConst>();
    const char* filePath = book["filePath"] | "";
    if (!isEpubPath(filePath)) continue;
    ReadAnyBook item;
    if (!bookIdFromFolderName(book["folderName"] | "", item.id)) continue;
    if (out.size() >= maxBooks) {
      if (truncated) *truncated = true;
      break;
    }
    item.folderName = book["folderName"] | "";
    item.filePath = filePath;
    item.fileSize = book["fileSize"] | static_cast<uint64_t>(0);
    out.push_back(std::move(item));
  }
  return true;
}

bool parsePeerDeviceIds(const char* json, const size_t length, const char* ownId, std::vector<std::string>& ids) {
  ids.clear();
  JsonDocument filter;
  filter["devices"]["*"].to<JsonObject>();  // keep the keys, drop their contents
  JsonDocument doc;
  if (!parse(doc, json, length, filter)) return false;
  JsonObjectConst devices = doc["devices"].as<JsonObjectConst>();
  if (devices.isNull()) return false;
  for (JsonPairConst pair : devices) {
    const char* id = pair.key().c_str();
    if (!isSafeDeviceId(id) || (ownId && strcmp(id, ownId) == 0)) continue;
    if (ids.size() >= MAX_PEER_DEVICES) break;
    ids.emplace_back(id);
  }
  return true;
}

bool mergePeerRecords(const char* json, const size_t length, std::vector<ReadAnyPeerProgress>& books) {
  JsonDocument filter;
  JsonObject field = filter["tables"]["books"]["records"][0].to<JsonObject>();
  field["id"] = true;
  field["progress"] = true;
  field["current_cfi"] = true;
  field["progress_updated_at"] = true;
  field["updated_at"] = true;
  JsonDocument doc;
  if (!parse(doc, json, length, filter) || !doc.is<JsonObjectConst>()) return false;

  const JsonArrayConst records = doc["tables"]["books"]["records"];
  for (JsonObjectConst record : records) {
    const char* id = record["id"] | "";
    ReadAnyPeerProgress* book = nullptr;
    for (auto& candidate : books) {
      if (candidate.id == id) {
        book = &candidate;
        break;
      }
    }
    if (!book) continue;

    const int64_t progressAt = readTimestamp(record["progress_updated_at"]);
    const int64_t updatedAt = readTimestamp(record["updated_at"]);
    const int64_t latest = progressAt > updatedAt ? progressAt : updatedAt;
    if (latest > book->latestSeenMs) book->latestSeenMs = latest;

    const JsonVariantConst progress = record["progress"];
    if (!progress.is<double>()) continue;
    const double value = progress.as<double>();
    if (!(value >= 0.0 && value <= 1.0)) continue;
    const int64_t stamp = progressAt > 0 ? progressAt : updatedAt;
    if (stamp <= 0 || (book->found && stamp <= book->progressUpdatedAt)) continue;

    book->found = true;
    book->progress = value;
    book->progressUpdatedAt = stamp;
    // Absent, null, non-string and "" all mean "no CFI".
    book->cfi = record["current_cfi"] | "";
  }
  return true;
}

size_t serializeProgress(const char* deviceId, const int64_t timestampMs, const char* bookId, const double progress,
                         const char* cfi, const int64_t progressUpdatedAtMs, char* out, const size_t size) {
  if (!out || size == 0 || !(progress >= 0.0 && progress <= 1.0)) return 0;
  JsonDocument doc;
  doc["deviceId"] = deviceId;
  doc["timestamp"] = timestampMs;
  doc["since"] = 0;
  JsonObject books = doc["tables"]["books"].to<JsonObject>();
  // Exactly four fields: no updated_at, so the app takes its position-only path (§4 rule 1).
  JsonObject record = books["records"].add<JsonObject>();
  record["id"] = bookId;
  record["progress"] = progress;
  record["current_cfi"] = cfi ? cfi : "";
  record["progress_updated_at"] = progressUpdatedAtMs;
  books["deletedIds"].to<JsonArray>();
  books["deletedTimestamps"].to<JsonObject>();
  if (doc.overflowed() || measureJson(doc) >= size) return 0;
  return serializeJson(doc, out, size);
}

std::string bookUrl(const std::string& baseUrl, const std::string& filePath) {
  static constexpr char SEGMENT[] = "/data/books/";
  const size_t start = filePath.find(SEGMENT);
  if (start == std::string::npos) return "";
  static constexpr char HEX_DIGITS[] = "0123456789ABCDEF";
  std::string url;
  url.reserve(baseUrl.size() + (filePath.size() - start) * 3);
  url = baseUrl;
  for (size_t i = start; i < filePath.size(); ++i) {
    const auto c = static_cast<unsigned char>(filePath[i]);
    const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                       c == '.' || c == '_' || c == '~' || c == '/';
    if (plain) {
      url += static_cast<char>(c);
    } else {
      url += '%';
      url += HEX_DIGITS[c >> 4];
      url += HEX_DIGITS[c & 0x0F];
    }
  }
  return url;
}

}  // namespace readany
