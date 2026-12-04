#include "ReadAnySyncActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <I18n.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

#include "ReadAnyServerSettingsActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "network/WifiPowerSaveGuard.h"
#include "readany/ReadAnyClient.h"
#include "readany/ReadAnyConfig.h"

namespace fui = freeink::ui;

namespace {
constexpr int SYNC_NOW_INDEX = 0;
constexpr int TEST_CONNECTION_INDEX = 5;
constexpr int CHANGE_SERVER_INDEX = 6;

// Keep the most recent exchange for this endpoint and account until reboot.
struct LastSync {
  std::string root;
  std::string account;
  unsigned long completedAt = 0;
  bool uploaded = false;
};
std::optional<LastSync> lastSync;

const char* requestError(const int status) {
  return status == 401 || status == 403 ? tr(STR_READANY_AUTH_FAILED) : tr(STR_READANY_SERVER_UNREACHABLE);
}
}  // namespace

ReadAnySyncActivity::ReadAnySyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                         std::optional<LocalProgress> localProgress)
    : UiListActivity("ReadAnySync", renderer, mappedInput), localProgress(std::move(localProgress)) {}

void ReadAnySyncActivity::onEnter() {
  READANY_CONFIG.loadFromFile();
  {
    RenderLock lock(*this);
    refreshConfig();
  }
  UiListActivity::onEnter();
  if (!hasServer) moveSelectionTo(CHANGE_SERVER_INDEX);
}

void ReadAnySyncActivity::onExit() {
  releaseWifi();
  UiListActivity::onExit();
}

void ReadAnySyncActivity::refreshConfig() {
  const auto& config = READANY_CONFIG;
  const auto baseUrl = config.getBaseUrl();
  const auto rootUrl = config.getRootUrl();
  if (lastSync && (lastSync->root != rootUrl || lastSync->account != config.getUsername())) lastSync.reset();
  hasServer = !baseUrl.empty();
  server = readany::fitSettingsValue(renderer, baseUrl);
  account = readany::fitSettingsValue(renderer, config.getUsername());
  root = hasServer ? rootUrl : std::string{};
  remoteFolder = readany::fitSettingsValue(renderer, config.getRemoteFolder());
  allowInsecure = config.getAllowInsecure();
  if (lastSync) updateElapsedStatus(millis());
}

int ReadAnySyncActivity::listCount() const { return CHANGE_SERVER_INDEX + 1; }

void ReadAnySyncActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(
      {static_cast<int16_t>(metrics.topPadding), 0, static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  fui::HeaderProps header;
  header.title = tr(STR_READANY_SYNC);
  header.borderEdges = fui::EdgeBottom;
  header.titleText = screen.theme().titleText;
  header.titleText.align = fui::TextAlign::Left;
  if (hasServer) {
    header.trailingLabel = tr(STR_READANY_SYNC_NOW);
    header.trailingAction = ACTION_ROW;
    header.trailingValue = SYNC_NOW_INDEX;
    header.trailingEnabled = syncState == SyncState::Idle;
    header.trailingStyles = screen.theme().button;
    header.trailingStyles.disabled = header.trailingStyles.normal;
    if (nav.selected == SYNC_NOW_INDEX && header.trailingEnabled) {
      header.trailingStyles.normal = header.trailingStyles.selected;
    }
  }
  screen.header(header);
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  auto titleStyle = screen.theme().bodyText;
  titleStyle.bold = true;
  const auto detailStyle = screen.theme().smallText;
  const int16_t cardPadding = screen.theme().spaceSm;
  auto card = screen.contentRect();
  const auto inset = static_cast<int16_t>(metrics.listInset + metrics.listSidePadding);
  card.x += static_cast<int16_t>(metrics.listInset);
  card.width = std::max<int16_t>(0, card.width - 2 * metrics.listInset);
  screen.spacer(cardPadding);
  const auto drawStatusLine = [&](const char* text, const fui::TextStyle& style) {
    auto rect = screen.takeTop(screen.target().lineHeight(style.font));
    rect.x += inset;
    rect.width = std::max<int16_t>(0, rect.width - 2 * inset);
    screen.target().text(rect, text, style);
  };
  drawStatusLine(tr(STR_READANY_LAST_SYNC), titleStyle);
  const char* lastSyncText = lastSync ? elapsedStatus : tr(STR_READANY_NEVER_SYNCED);
  if (syncError) lastSyncText = syncError;
  if (syncState == SyncState::Syncing) lastSyncText = tr(STR_READANY_SYNCING);
  drawStatusLine(lastSyncText, detailStyle);
  if (syncState != SyncState::Syncing && lastSync && !syncError) drawStatusLine(uploadStatus, detailStyle);
  screen.spacer(cardPadding);
  card.height = screen.contentRect().y - card.y;
  screen.target().stroke(card, fui::Paint::solid(fui::Color::Black), 1, screen.theme().listRowRadius);
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  if (hasServer) {
    drawStatusLine(tr(STR_READANY_ROOT), titleStyle);
    const int16_t lineHeight = screen.target().lineHeight(detailStyle.font);
    auto rootRect = screen.contentRect();
    rootRect.x += inset;
    rootRect.width = std::max<int16_t>(0, rootRect.width - 2 * inset);
    if (lineHeight > 0 && rootRect.width > 0) {
      // Preserve room for the connection list, even for an oversized URL from SD.
      const int room = std::max(0, rootRect.height - 2 * metrics.listRowHeight);
      const auto maxLines = static_cast<uint32_t>(room / lineHeight);
      const auto lines = fui::textAreaMeasure(screen.target(), rootRect.width, root.c_str(), detailStyle, 0).lineCount;
      const auto visible = std::min(maxLines, lines);
      rootRect.height = screen.takeTop(static_cast<int16_t>(visible * lineHeight)).height;
      fui::textArea(screen.frame(), rootRect,
                    {.text = root.c_str(), .topLine = lines - visible, .style = detailStyle, .showCaret = false});
    }
    screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  }

  const fui::ListItem rows[] = {
      {.label = tr(STR_READANY_SERVER), .subtitle = server.c_str(), .enabled = false},
      {.label = tr(STR_READANY_ACCOUNT), .subtitle = account.c_str(), .enabled = false},
      {.label = tr(STR_READANY_REMOTE_FOLDER), .subtitle = remoteFolder.c_str(), .enabled = false},
      {.label = tr(STR_READANY_INSECURE),
       .value = allowInsecure ? tr(STR_READANY_ON) : tr(STR_READANY_OFF),
       .enabled = false},
      {.label = tr(STR_READANY_TEST),
       .subtitle = testStatus,
       .actionValue = TEST_CONNECTION_INDEX,
       .enabled = hasServer && syncState == SyncState::Idle},
      {.label = tr(STR_READANY_CHANGE_SERVER),
       .subtitle = hasServer ? nullptr : tr(STR_READANY_SETUP_SERVER),
       .actionValue = CHANGE_SERVER_INDEX,
       .enabled = syncState == SyncState::Idle},
  };
  fui::ListProps props;
  props.items = rows;
  props.count = CHANGE_SERVER_INDEX;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.rowStyles = screen.theme().listRow;
  props.rowStyles.disabled = props.rowStyles.normal;
  screen.syncListViewport(nav, props, props.count, 1);
  screen.list(props);
}

void ReadAnySyncActivity::navigateButtons() {
  if (!hasServer) return;
  buttonNavigator.onNextPress([this] {
    if (nav.selected == CHANGE_SERVER_INDEX) {
      moveSelectionTo(SYNC_NOW_INDEX);
    } else {
      moveSelectionTo(nav.selected == SYNC_NOW_INDEX ? TEST_CONNECTION_INDEX : CHANGE_SERVER_INDEX);
    }
  });
  buttonNavigator.onPreviousPress([this] {
    if (nav.selected == SYNC_NOW_INDEX) {
      moveSelectionTo(CHANGE_SERVER_INDEX);
    } else {
      moveSelectionTo(nav.selected == CHANGE_SERVER_INDEX ? TEST_CONNECTION_INDEX : SYNC_NOW_INDEX);
    }
  });
}

void ReadAnySyncActivity::activateIndex(const int index) {
  if (syncState != SyncState::Idle) return;
  app.clearTapFlash();
  if (index == CHANGE_SERVER_INDEX) {
    const auto previousRoot = READANY_CONFIG.getRootUrl();
    const auto previousAccount = READANY_CONFIG.getUsername();
    startActivityForResult(
        std::make_unique<ReadAnyServerSettingsActivity>(renderer, mappedInput),
        [this, previousRoot, previousAccount](const ActivityResult& result) {
          if (result.isCancelled) return;
          RenderLock lock(*this);
          refreshConfig();
          if (previousRoot != READANY_CONFIG.getRootUrl() || previousAccount != READANY_CONFIG.getUsername()) {
            localProgress.reset();
          }
          syncError = nullptr;
          testStatus = nullptr;
          if (!hasServer) moveSelectionTo(CHANGE_SERVER_INDEX);
        });
  } else if (hasServer && (index == SYNC_NOW_INDEX || index == TEST_CONNECTION_INDEX)) {
    beginConnection(index == TEST_CONNECTION_INDEX);
  }
}

void ReadAnySyncActivity::beginConnection(const bool testOnly) {
  const auto baseUrl = READANY_CONFIG.getBaseUrl();
  const char* error = nullptr;
  if (!READANY_CONFIG.isConfigured()) {
    error = tr(STR_READANY_AUTH_FAILED);
  } else if (strncasecmp(baseUrl.c_str(), "https://", 8) != 0 &&
             !(allowInsecure && strncasecmp(baseUrl.c_str(), "http://", 7) == 0)) {
    error = tr(STR_READANY_CONNECTION_FAILED);
  }
  {
    RenderLock lock(*this);
    if (error) {
      (testOnly ? testStatus : syncError) = error;
    } else {
      syncState = testOnly ? SyncState::Testing : SyncState::Syncing;
      if (testOnly) testStatus = tr(STR_READANY_TESTING);
    }
  }
  if (error) {
    requestUpdate();
    return;
  }
  if (WiFi.status() == WL_CONNECTED) {
    completeConnection(true);
    return;
  }
  ownsWifi = WiFi.getMode() == WIFI_MODE_NULL;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           completeConnection(!result.isCancelled && WiFi.status() == WL_CONNECTED);
                         });
}

void ReadAnySyncActivity::releaseWifi() {
  if (!ownsWifi) return;
  ownsWifi = false;
  WiFi.mode(WIFI_OFF);
}

void ReadAnySyncActivity::completeConnection(const bool connected) {
  const bool testOnly = syncState == SyncState::Testing;
  const bool uploaded = localProgress.has_value();
  const char* error = tr(STR_READANY_CONNECTION_FAILED);
  if (connected) {
    requestUpdateAndWait();
    WifiPowerSaveGuard psGuard;
    error = testOnly ? testConnection() : exchangeProgress();
  }
  releaseWifi();

  {
    RenderLock lock(*this);
    if (testOnly) {
      testStatus = error ? error : tr(STR_READANY_TEST_OK);
    } else {
      syncError = error;
      if (!error) {
        const auto now = millis();
        lastSync = LastSync{READANY_CONFIG.getRootUrl(), READANY_CONFIG.getUsername(), now, uploaded};
        updateElapsedStatus(now);
      }
    }
    syncState = SyncState::Idle;
  }
  requestUpdate();
}

const char* ReadAnySyncActivity::testConnection() const {
  const auto heap = HalMemory::getDefaultHeap();
  if (heap.freeBytes < 40000 || heap.largestBlockBytes < 20000) return tr(STR_READANY_CONNECTION_FAILED);
  auto http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (!http) return tr(STR_READANY_CONNECTION_FAILED);
  http->setInsecure();  // Match ReadAnyClient's TLS policy.
  constexpr unsigned long timeoutMs = 8000;
  http->setTimeout(timeoutMs);
  if (!http->begin(READANY_CONFIG.getRootUrl() + "/data/file-manifest.json")) {
    return tr(STR_READANY_CONNECTION_FAILED);
  }
  http->setBasicAuth(READANY_CONFIG.getUsername(), READANY_CONFIG.getPassword());
  // Read just enough to check access without allocating or parsing a manifest.
  http->addHeader("Range", "bytes=0-0");
  const auto started = millis();
  const int status =
      http->GET([](const uint8_t*, size_t) { return true; }, [started] { return millis() - started >= timeoutMs; });
  if ((status == 200 || status == 206) && http->responseComplete()) return nullptr;
  if (status == 404) return tr(STR_READANY_FOLDER_MISSING);
  return requestError(status);
}

const char* ReadAnySyncActivity::exchangeProgress() {
  if (localProgress && ReadAnyClient::nowMs() == 0) trustedtime::syncNow(5000);

  const auto heap = HalMemory::getDefaultHeap();
  size_t minFree = 40000;
  size_t minBlock = 20000;
#if !defined(CONFIG_IDF_TARGET_ESP32C3) || !CONFIG_IDF_TARGET_ESP32C3
  minFree += ReadAnyClient::BUFFER_SIZE;
  minBlock = ReadAnyClient::BUFFER_SIZE;
#endif
  if (heap.freeBytes < minFree || heap.largestBlockBytes < minBlock) return tr(STR_READANY_CONNECTION_FAILED);

#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  RenderLock lock;
  GfxRenderer::FrameBufferLoan loan(renderer);
#endif
  ReadAnyClient client;
  if (!client.ready()) return tr(STR_READANY_CONNECTION_FAILED);
  std::vector<ReadAnyPeerProgress> peer;
  if (localProgress) {
    const auto& id = localProgress->bookId;
    if (!readany::isUuid(id.c_str(), id.size())) return tr(STR_READANY_CONNECTION_FAILED);
    peer.push_back({.id = id, .cfi = {}});
  }
  if (!client.fetchPeerProgress(peer)) return requestError(client.lastStatus());
  if (localProgress) {
    const auto timestamp = ReadAnyClient::nextProgressUpdatedAt(peer.front().latestSeenMs);
    if (timestamp == 0) return tr(STR_READANY_CLOCK_NOT_READY);
    if (!client.pushProgress(localProgress->bookId, localProgress->progress, localProgress->cfi, timestamp)) {
      return requestError(client.lastStatus());
    }
  }

  localProgress.reset();
  return nullptr;
}

void ReadAnySyncActivity::updateElapsedStatus(const unsigned long now) {
  displayedMinutes = (now - lastSync->completedAt) / 60000UL;
  const int count = lastSync->uploaded ? 1 : 0;
  const char* direction = lastSync->uploaded ? tr(STR_READANY_UPLOAD) : tr(STR_READANY_NONE);
  std::snprintf(elapsedStatus, sizeof(elapsedStatus),
                displayedMinutes == 1 ? tr(STR_READANY_ELAPSED_ONE) : tr(STR_READANY_ELAPSED), displayedMinutes,
                direction);
  std::snprintf(uploadStatus, sizeof(uploadStatus),
                count == 1 ? tr(STR_READANY_UPLOADED_ONE) : tr(STR_READANY_UPLOADED), count, count);
}

bool ReadAnySyncActivity::handleCustomInput() {
  if (syncState != SyncState::Idle) return true;
  const auto now = millis();
  if (lastSync && !syncError && (now - lastSync->completedAt) / 60000UL != displayedMinutes) {
    {
      RenderLock lock(*this);
      updateElapsedStatus(now);
    }
    requestUpdate();
  }
  return false;
}
