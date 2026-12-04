#pragma once

#include <ArduinoJson.h>
#include <PersistableStore.h>

#include <string>

#include "ReadAnyProtocol.h"

// ReadAny server settings in /.readany/config.json. The password is stored
// MAC-obfuscated, as OpdsServerStore does. The device id is derived from the
// Wi-Fi MAC on every load and written only for reference, so a card moved to
// another reader can never make two devices share one sync file.
class ReadAnyConfig : public PersistableStore<ReadAnyConfig> {
 public:
  static const char* getFilePath() { return "/.readany/config.json"; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  // saveToFile() only creates /.crosspoint, so this creates /.readany first.
  bool save() const;

  // Stored as given; getBaseUrl() normalizes it.
  void setServer(const std::string& url, const std::string& user, const std::string& pass);
  // With "http://" added when no scheme is given and trailing slashes removed, e.g. "https://dav.example.com/readany".
  std::string getBaseUrl() const;
  void setRemoteFolder(const std::string& folder);
  const std::string& getRemoteFolder() const { return remoteFolder; }
  std::string getRootUrl() const;
  void setAllowInsecure(bool allow) { allowInsecure = allow; }
  bool getAllowInsecure() const { return allowInsecure; }
  const std::string& getUsername() const { return username; }
  const std::string& getPassword() const { return password; }
  bool isConfigured() const { return !baseUrl.empty() && !username.empty(); }

  // "x3-" + 12 lowercase hex digits, or empty when the MAC could not be read.
  const char* getDeviceId();

 private:
  ReadAnyConfig() = default;
  ~ReadAnyConfig() = default;
  friend class PersistableStore<ReadAnyConfig>;

  std::string baseUrl;
  std::string username;
  std::string password;
  std::string remoteFolder = "ReadAny";
  bool allowInsecure = false;
  char deviceId[readany::DEVICE_ID_LENGTH + 1] = {};
};

#define READANY_CONFIG ReadAnyConfig::getInstance()
