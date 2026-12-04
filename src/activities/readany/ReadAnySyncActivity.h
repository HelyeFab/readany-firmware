#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "activities/UiListActivity.h"

class ReadAnySyncActivity final : public UiListActivity {
 public:
  // A locally changed position from the active account's manifest.
  struct LocalProgress {
    std::string bookId;
    double progress;
    std::string cfi;
  };

  // Without a pending position, Sync now checks peer connectivity and sends no upload.
  ReadAnySyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                      std::optional<LocalProgress> localProgress = std::nullopt);
  void onEnter() override;
  void onExit() override;

 private:
  enum class SyncState { Idle, Syncing, Testing };

  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void navigateButtons() override;
  bool handleCustomInput() override;

  void refreshConfig();
  void beginConnection(bool testOnly);
  void completeConnection(bool connected);
  void releaseWifi();
  const char* testConnection() const;
  const char* exchangeProgress();
  void updateElapsedStatus(unsigned long now);

  std::optional<LocalProgress> localProgress;
  std::string server;
  std::string account;
  std::string root;
  std::string remoteFolder;
  bool allowInsecure = false;
  bool hasServer = false;
  bool ownsWifi = false;
  SyncState syncState = SyncState::Idle;
  unsigned long displayedMinutes = 0;
  const char* syncError = nullptr;
  const char* testStatus = nullptr;
  char uploadStatus[64] = {};
  char elapsedStatus[64] = {};
};
