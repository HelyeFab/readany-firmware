#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "readany/ReadAnyProtocol.h"

namespace {
constexpr const char* BOOK_A = "3f2a1c9e-1111-4aaa-8bbb-0123456789ab";
constexpr const char* BOOK_B = "7c9d0e1f-2222-4ccc-9ddd-abcdef012345";

bool merge(const std::string& json, std::vector<ReadAnyPeerProgress>& books) {
  return readany::mergePeerRecords(json.data(), json.size(), books);
}

// ArduinoJson keeps parsed decimals at float precision when they fit, so compare loosely.
bool near(const double a, const double b) { return a - b < 1e-6 && b - a < 1e-6; }

std::vector<ReadAnyPeerProgress> wanted() {
  std::vector<ReadAnyPeerProgress> books(2);
  books[0].id = BOOK_A;
  books[1].id = BOOK_B;
  return books;
}

void pushPayloadIsExact() {
  char out[512];
  const size_t length = readany::serializeProgress("x3-a0b1c2d3e4f5", 1735900123456, BOOK_A, 0.4867,
                                                   "epubcfi(/6/18!/4/6)", 1735900123456, out, sizeof(out));
  const std::string expected = std::string(R"({"deviceId":"x3-a0b1c2d3e4f5","timestamp":1735900123456,"since":0,)") +
                               R"("tables":{"books":{"records":[{"id":")" + BOOK_A +
                               R"j(","progress":0.4867,"current_cfi":"epubcfi(/6/18!/4/6)",)j" +
                               R"("progress_updated_at":1735900123456}],"deletedIds":[],"deletedTimestamps":{}}}})";
  assert(length == expected.size());
  assert(expected == out);
  assert(strstr(out, "updated_at\":1735900123456}") && !strstr(out, "\"updated_at\""));

  // No CFI is sent as "", never invented.
  assert(readany::serializeProgress("x3-a0b1c2d3e4f5", 1, BOOK_A, 0, "", 1, out, sizeof(out)) > 0);
  assert(strstr(out, R"("current_cfi":"")"));
  assert(readany::serializeProgress("x3-a0b1c2d3e4f5", 1, BOOK_A, 1, nullptr, 1, out, sizeof(out)) > 0);
  assert(strstr(out, R"("progress":1,"current_cfi":"")"));

  // Out-of-range progress and a buffer that cannot hold the document are refused.
  assert(readany::serializeProgress("x3-a0b1c2d3e4f5", 1, BOOK_A, 1.5, "", 1, out, sizeof(out)) == 0);
  assert(readany::serializeProgress("x3-a0b1c2d3e4f5", 1, BOOK_A, -0.1, "", 1, out, sizeof(out)) == 0);
  assert(readany::serializeProgress("x3-a0b1c2d3e4f5", 1, BOOK_A, 0.5, "", 1, out, 64) == 0);
}

void peerMaxAcrossTwoDeviceFiles() {
  auto books = wanted();
  const std::string phone = std::string(R"({"deviceId":"device-a","timestamp":1,"since":0,"tables":{"books":{"records":[)") +
                            R"({"id":")" + BOOK_A +
                            R"j(","title":"T","progress":0.25,"current_cfi":"epubcfi(/6/4)","progress_updated_at":2000,"updated_at":9000},)j" +
                            R"({"id":")" + BOOK_B + R"j(","progress":0.75,"current_cfi":"epubcfi(/6/8)","updated_at":5000},)j" +
                            R"({"id":"not-ours","progress":0.9,"progress_updated_at":99999}]}}})";
  const std::string desktop = std::string(R"({"tables":{"books":{"records":[)") + R"({"id":")" + BOOK_A +
                              R"j(","progress":0.5,"current_cfi":"epubcfi(/6/6)","progress_updated_at":3000},)j" +
                              R"({"id":")" + BOOK_B + R"(","progress":0.1,"progress_updated_at":4000}]}}})";
  assert(merge(phone, books));
  assert(merge(desktop, books));

  // A: progress_updated_at decides, even though the phone's updated_at is larger.
  assert(books[0].found && near(books[0].progress, 0.5) && books[0].cfi == "epubcfi(/6/6)");
  assert(books[0].progressUpdatedAt == 3000 && books[0].latestSeenMs == 9000);
  // B: the phone has only updated_at (5000), which beats the desktop's 4000.
  assert(books[1].found && near(books[1].progress, 0.75) && books[1].progressUpdatedAt == 5000);

  // The order of the files does not matter.
  auto reversed = wanted();
  assert(merge(desktop, reversed) && merge(phone, reversed));
  assert(near(reversed[0].progress, 0.5) && near(reversed[1].progress, 0.75));

  // Records without a timestamp or a usable progress never apply.
  auto rejected = wanted();
  assert(merge(std::string(R"({"tables":{"books":{"records":[{"id":")") + BOOK_A +
                   R"(","progress":0.3},{"id":")" + BOOK_B + R"(","progress":"0.3","progress_updated_at":7}]}}})",
               rejected));
  assert(!rejected[0].found && !rejected[1].found && rejected[1].latestSeenMs == 7);

  // A device file without a books table is valid and changes nothing; garbage is not.
  auto empty = wanted();
  assert(merge(R"({"tables":{}})", empty) && !empty[0].found);
  assert(!merge("not json", empty));
}

void cfiAbsentOrEmptyIsUnknown() {
  auto books = wanted();
  assert(merge(std::string(R"({"tables":{"books":{"records":[{"id":")") + BOOK_A +
                   R"(","progress":0.4,"progress_updated_at":10},{"id":")" + BOOK_B +
                   R"(","progress":0.6,"current_cfi":"","progress_updated_at":10}]}}})",
               books));
  assert(books[0].found && books[0].cfi.empty() && near(books[0].progress, 0.4));
  assert(books[1].found && books[1].cfi.empty() && near(books[1].progress, 0.6));

  // A newer record without a CFI does not keep the older record's CFI.
  auto newer = wanted();
  assert(merge(std::string(R"({"tables":{"books":{"records":[{"id":")") + BOOK_A +
                   R"j(","progress":0.2,"current_cfi":"epubcfi(/6/2)","progress_updated_at":10}]}}})j",
               newer));
  assert(merge(std::string(R"({"tables":{"books":{"records":[{"id":")") + BOOK_A +
                   R"(","progress":0.3,"current_cfi":null,"progress_updated_at":11}]}}})",
               newer));
  assert(near(newer[0].progress, 0.3) && newer[0].cfi.empty());
}

void nextTimestampBeatsPeer() {
  assert(readany::nextProgressUpdatedAt(5000, 0) == 5000);
  assert(readany::nextProgressUpdatedAt(5000, 4999) == 5000);
  assert(readany::nextProgressUpdatedAt(5000, 5000) == 5001);
  assert(readany::nextProgressUpdatedAt(5000, 9000) == 9001);
}

void manifestKeepsOnlyEpubs() {
  const std::string json = std::string(R"({"version":1,"generatedAt":1,"books":{)") +
                           R"("a":{"folderName":"Foundryside-)" + BOOK_A +
                           R"(","filePath":"/readany/data/books/Foundryside-)" + BOOK_A +
                           R"(/Foundryside.epub","coverPath":"c.jpg","fileSize":1234567,"updatedAt":1},)" +
                           R"("b":{"folderName":"Manual-)" + BOOK_B + R"(","filePath":"/readany/data/books/x/Manual.pdf"},)" +
                           R"("c":{"folderName":"Upper-)" + BOOK_B + R"(","filePath":"/readany/data/books/x/Upper.EPUB"},)" +
                           R"("d":{"folderName":"Broken-not-a-uuid","filePath":"/x/Broken.epub"},)" +
                           R"("e":{"folderName":"NoPath-)" + BOOK_A + R"("}}})";
  std::vector<ReadAnyBook> books;
  bool truncated = true;
  assert(readany::parseManifest(json.data(), json.size(), books, readany::MAX_BOOKS, &truncated));
  assert(!truncated && books.size() == 2);
  assert(books[0].id == BOOK_A && books[0].fileSize == 1234567);
  assert(books[0].folderName == std::string("Foundryside-") + BOOK_A);
  assert(books[0].filePath == std::string("/readany/data/books/Foundryside-") + BOOK_A + "/Foundryside.epub");
  assert(books[1].id == BOOK_B && books[1].fileSize == 0);

  assert(readany::parseManifest(json.data(), json.size(), books, 1, &truncated));
  assert(truncated && books.size() == 1);
  assert(!readany::parseManifest("{}", 2, books, 4));
}

void peerIdsSkipOwnAndUnsafe() {
  const std::string index = R"({"devices":{"device-a":{"path":"p","timestamp":1},"x3-a0b1c2d3e4f5":{},)"
                            R"("../etc":{},"desktop_1":{"timestamp":2}}})";
  std::vector<std::string> ids;
  assert(readany::parsePeerDeviceIds(index.data(), index.size(), "x3-a0b1c2d3e4f5", ids));
  assert(ids.size() == 2 && ids[0] == "device-a" && ids[1] == "desktop_1");
}

void deviceIdAndUrls() {
  const uint8_t mac[6] = {0xa0, 0xb1, 0xc2, 0xd3, 0xe4, 0xf5};
  char id[readany::DEVICE_ID_LENGTH + 1];
  readany::formatDeviceId(mac, id);
  assert(std::string(id) == "x3-a0b1c2d3e4f5");

  assert(readany::bookUrl("https://dav.example.com/readany", "/readany/data/books/My Book-1/My Book.epub") ==
         "https://dav.example.com/readany/data/books/My%20Book-1/My%20Book.epub");
  assert(readany::bookUrl("https://h/r", "/elsewhere/a.epub").empty());
}
}  // namespace

int main() {
  pushPayloadIsExact();
  peerMaxAcrossTwoDeviceFiles();
  cfiAbsentOrEmptyIsUnknown();
  nextTimestampBeatsPeer();
  manifestKeepsOnlyEpubs();
  peerIdsSkipOwnAndUnsafe();
  deviceIdAndUrls();
  puts("ReadAny protocol tests passed");
}
