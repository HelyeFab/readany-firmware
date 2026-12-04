#pragma once

#include <SecureHttpClient.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ReadAnyProtocol.h"

// GET/PUT of the ReadAny sync files over HTTP Basic auth, using READANY_CONFIG.
// One buffer serves requests and responses. C3 borrows it from the framebuffer,
// so C3 callers hold a FrameBufferLoan with rendering locked while this object lives.
// Books are downloaded with HttpDownloader and readany::bookUrl(), not here.
class ReadAnyClient {
 public:
  // Same ceiling as SyncRequest. A response larger than this fails instead of being truncated.
  static constexpr size_t BUFFER_SIZE = 32 * 1024;

  ReadAnyClient();
  ~ReadAnyClient();
  ReadAnyClient(const ReadAnyClient&) = delete;
  ReadAnyClient& operator=(const ReadAnyClient&) = delete;

  // False when the buffer, the client, or the heap needed for TLS is missing.
  bool ready() const;

  // GET {base}/data/file-manifest.json. out holds at most readany::MAX_BOOKS EPUBs;
  // truncated is set when the manifest had more.
  bool fetchManifest(std::vector<ReadAnyBook>& out, bool* truncated = nullptr);

  // GET {base}/sync/index.json, then each peer's device file. The caller fills the ids of the
  // books it has; each entry gets the newest peer position. Device files hold the whole library,
  // so each is downloaded to the SD card and parsed as a stream, never held in the buffer.
  // A peer file that answers 404 is skipped; any other failure returns false, because a missed
  // peer could hide a newer position. Closes the kept-alive connection before the downloads.
  bool fetchPeerProgress(std::vector<ReadAnyPeerProgress>& books);

  // PUT {base}/sync/device-{deviceId}.json with one four-field record. updatedAtMs comes from
  // nextProgressUpdatedAt(). Refuses when the clock is untrusted, the id is not a UUID, or progress is outside 0..1.
  // bookId must come from the manifest: the app cannot insert a book from a partial record.
  bool pushProgress(const std::string& bookId, double progress, const std::string& cfi, int64_t updatedAtMs);

  // Epoch milliseconds from trustedtime, or 0 when the clock is untrusted.
  // Call trustedtime::syncNow() first after a cold boot: the X3 has no RTC.
  static int64_t nowMs();

  // progress_updated_at for a push: max(nowMs(), peerValue + 1), so the app's last value
  // (ReadAnyPeerProgress::latestSeenMs) is always beaten. 0 when the clock is untrusted.
  static int64_t nextProgressUpdatedAt(int64_t peerValue);

  // HTTP status of the last request, or -1 when it never got one.
  int lastStatus() const { return status; }

 private:
  // GET into the buffer; on success received is the body length and the body is terminated.
  bool get(const std::string& url, size_t& received);
  bool put(const std::string& url, size_t length);
  int transfer(const std::string& url, const char* method, size_t payloadSize, size_t& received);

  char* buffer = nullptr;
  std::unique_ptr<freeink::SecureHttpClient> http;
  int status = -1;
};
