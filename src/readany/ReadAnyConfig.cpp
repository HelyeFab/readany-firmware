#include "ReadAnyConfig.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <esp_mac.h>

void ReadAnyConfig::toJson(JsonDocument& doc) const {
  doc["baseUrl"] = baseUrl;
  doc["username"] = username;
  doc["remoteFolder"] = remoteFolder;
  doc["allowInsecure"] = allowInsecure;
  doc["password_obf"] = obfuscation::obfuscateToBase64(password);
  // For reference only: fromJson derives it from the MAC again.
  doc["deviceId"] = deviceId;
}

bool ReadAnyConfig::fromJson(JsonVariantConst doc) {
  bool needsResave = false;
  baseUrl = doc["baseUrl"] | "";
  username = doc["username"] | "";
  setRemoteFolder(doc["remoteFolder"] | "");
  allowInsecure = doc["allowInsecure"] | false;
  password = extractPassword(doc, needsResave);
  getDeviceId();
  if (needsResave) {
    LOG_DBG("RDA", "Resaving config with an obfuscated password");
    requestResave();
  }
  return true;
}

bool ReadAnyConfig::save() const {
  Storage.mkdir("/.readany");
  return saveToFile();
}

void ReadAnyConfig::setServer(const std::string& url, const std::string& user, const std::string& pass) {
  baseUrl = url;
  username = user;
  password = pass;
}

std::string ReadAnyConfig::getBaseUrl() const {
  std::string url = baseUrl;
  if (!url.empty() && url.find("://") == std::string::npos) url = "http://" + url;
  while (!url.empty() && url.back() == '/') url.pop_back();
  return url;
}

void ReadAnyConfig::setRemoteFolder(const std::string& folder) {
  const auto first = folder.find_first_not_of('/');
  if (first == std::string::npos) {
    remoteFolder = "ReadAny";
    return;
  }
  remoteFolder = folder.substr(first, folder.find_last_not_of('/') - first + 1);
}

std::string ReadAnyConfig::getRootUrl() const {
  auto root = getBaseUrl();
  root += '/';
  root += remoteFolder;
  return root;
}

const char* ReadAnyConfig::getDeviceId() {
  if (deviceId[0] == '\0') {
    // Read the station MAC directly: WiFi.macAddress() needs the STA netif to exist.
    uint8_t mac[6] = {};
    const esp_err_t result = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (result == ESP_OK) {
      readany::formatDeviceId(mac, deviceId);
    } else {
      LOG_ERR("RDA", "Failed to read station MAC (err=%d)", static_cast<int>(result));
    }
  }
  return deviceId;
}
