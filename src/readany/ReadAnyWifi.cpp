#include "ReadAnyWifi.h"

#include <HalPowerManager.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <algorithm>
#include <array>
#include <string>

#include "WifiCredentialStore.h"

namespace {
struct Candidate {
  std::string ssid;
  int32_t rssi = INT32_MIN;
};

std::array<Candidate, 2> strongestSaved(const int count) {
  std::array<Candidate, 2> candidates;
  for (int i = 0; i < count; ++i) {
    const int32_t rssi = WiFi.RSSI(i);
    if (rssi <= candidates[1].rssi) continue;
    std::string ssid = WiFi.SSID(i).c_str();
    if (!WIFI_STORE.hasSavedCredential(ssid)) continue;

    // Keep distinct saved networks, ranked by their strongest access point.
    if (ssid == candidates[0].ssid) {
      candidates[0].rssi = std::max(candidates[0].rssi, rssi);
    } else if (rssi > candidates[0].rssi) {
      candidates[1] = std::move(candidates[0]);
      candidates[0] = {std::move(ssid), rssi};
    } else {
      candidates[1] = {std::move(ssid), rssi};
    }
  }
  return candidates;
}

void stopRadio() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}
}  // namespace

bool readanywifi::joinSaved(const uint32_t timeoutMs) {
  const uint32_t started = millis();
  const auto remaining = [started, timeoutMs] {
    const uint32_t elapsed = static_cast<uint32_t>(millis()) - started;
    return elapsed < timeoutMs ? timeoutMs - elapsed : 0U;
  };

  uint16_t battery = 0;
  if (!powerManager.readBatteryPercentage(battery)) {
    LOG_INF("RDA", "Battery level unreadable; joining WiFi anyway");
  } else if (battery < 20) {
    LOG_INF("RDA", "WiFi join skipped: battery %u%% is below 20%%", battery);
    return false;
  }
  WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() == 0 || !remaining()) return false;
  WiFi.mode(WIFI_STA);

  // Include scanning in the total deadline.
  int found = WiFi.scanNetworks(true);
  while (found == WIFI_SCAN_RUNNING && remaining()) {
    delay(std::min<uint32_t>(remaining(), 100));
    found = WiFi.scanComplete();
  }
  if (found <= 0 || !remaining()) {
    stopRadio();
    WiFi.scanDelete();
    return false;
  }
  const auto candidates = strongestSaved(found);
  WiFi.scanDelete();

  WiFi.persistent(false);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  for (const auto& candidate : candidates) {
    if (candidate.ssid.empty() || !remaining()) break;
    const auto network = WIFI_STORE.findCredential(candidate.ssid);
    if (!network) continue;
    WiFi.disconnect(true, true);
    delay(std::min<uint32_t>(remaining(), 100));
    if (!remaining()) break;

    WiFi.begin(network->ssid.c_str(), network->password.c_str());
    const uint32_t attemptStarted = millis();
    constexpr uint32_t ATTEMPT_MS = 10000;
    while (const uint32_t timeLeft = remaining()) {
      const auto elapsed = static_cast<uint32_t>(millis()) - attemptStarted;
      if (elapsed >= ATTEMPT_MS) break;
      const auto status = WiFi.status();
      if (status == WL_CONNECTED) {
        WiFi.setSleep(false);
        trustedtime::startSync();
        return true;
      }
      if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL) break;
      delay(std::min<uint32_t>({timeLeft, ATTEMPT_MS - elapsed, 100}));
    }
  }
  stopRadio();
  return false;
}

void readanywifi::release() { stopRadio(); }
