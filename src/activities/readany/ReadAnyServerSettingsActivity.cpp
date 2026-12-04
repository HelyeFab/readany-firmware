#include "ReadAnyServerSettingsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <memory>

#include "activities/util/KeyboardEntryActivity.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "readany/ReadAnyConfig.h"

namespace fui = freeink::ui;

namespace {
constexpr char PASSWORD_MASK[] = "******";
constexpr int REMOTE_FOLDER_INDEX = 3;
constexpr int INSECURE_INDEX = 4;
constexpr int SAVE_INDEX = 5;
constexpr StrId FIELD_LABELS[] = {StrId::STR_READANY_SERVER_URL, StrId::STR_USERNAME, StrId::STR_PASSWORD,
                                  StrId::STR_READANY_REMOTE_FOLDER};
constexpr InputType INPUT_TYPES[] = {InputType::Url, InputType::Text, InputType::Password, InputType::Url};
constexpr size_t INPUT_LIMITS[] = {128, 64, 64, 128};
}  // namespace

std::string readany::fitSettingsValue(const GfxRenderer& renderer, const std::string& value) {
  const auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const int scrollStrip = metrics.listScrollWidth > 0 ? metrics.listScrollWidth + 2 : 0;
  const int width =
      theme.getContentArea(renderer).width - 2 * (metrics.listInset + metrics.listSidePadding) - scrollStrip;
  return renderer.truncatedText(uiScaleSpec().smallFontId, value.c_str(), width);
}

ReadAnyServerSettingsActivity::ReadAnyServerSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadAnyServerSettings", renderer, mappedInput) {}

void ReadAnyServerSettingsActivity::onEnter() {
  {
    RenderLock lock(*this);
    draft = {READANY_CONFIG.getBaseUrl(), READANY_CONFIG.getUsername(), READANY_CONFIG.getPassword(),
             READANY_CONFIG.getRemoteFolder()};
    allowInsecure = READANY_CONFIG.getAllowInsecure();
    for (const int index : {0, 1, REMOTE_FOLDER_INDEX}) {
      displayValues[index] = readany::fitSettingsValue(renderer, draft[index]);
    }
  }
  UiListActivity::onEnter();
}

int ReadAnyServerSettingsActivity::listCount() const { return SAVE_INDEX + 1; }

const char* ReadAnyServerSettingsActivity::headerTitle() const { return tr(STR_SETTINGS_TITLE); }

void ReadAnyServerSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen({static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                     static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const fui::ListItem rows[] = {
      {.label = tr(STR_READANY_SERVER_URL), .subtitle = displayValues[0].c_str(), .actionValue = 0},
      {.label = tr(STR_USERNAME), .subtitle = displayValues[1].c_str(), .actionValue = 1},
      {.label = tr(STR_PASSWORD), .value = draft[2].empty() ? "" : PASSWORD_MASK, .actionValue = 2},
      {.label = tr(STR_READANY_REMOTE_FOLDER),
       .subtitle = displayValues[3].c_str(),
       .actionValue = REMOTE_FOLDER_INDEX},
      {.label = tr(STR_READANY_ALLOW_INSECURE),
       .actionValue = INSECURE_INDEX,
       .toggle = true,
       .toggleChecked = allowInsecure},
      {.label = tr(STR_READANY_SAVE),
       .subtitle = saveFailed ? tr(STR_READANY_SAVE_FAILED) : nullptr,
       .actionValue = SAVE_INDEX},
  };
  fui::ListProps props;
  props.items = rows;
  props.count = listCount();
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void ReadAnyServerSettingsActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index == SAVE_INDEX) {
    auto& config = READANY_CONFIG;
    const auto oldFolder = config.getRemoteFolder();
    const bool oldAllowInsecure = config.getAllowInsecure();
    const auto oldUrl = config.getBaseUrl();
    const auto oldUser = config.getUsername();
    const auto oldPassword = config.getPassword();
    config.setServer(draft[0], draft[1], draft[2]);
    config.setRemoteFolder(draft[REMOTE_FOLDER_INDEX]);
    config.setAllowInsecure(allowInsecure);
    if (config.save()) {
      finish();
      return;
    }
    config.setServer(oldUrl, oldUser, oldPassword);
    config.setRemoteFolder(oldFolder);
    config.setAllowInsecure(oldAllowInsecure);
    {
      RenderLock lock(*this);
      saveFailed = true;
    }
    requestUpdate();
    return;
  }

  if (index == INSECURE_INDEX) {
    {
      RenderLock lock(*this);
      allowInsecure = !allowInsecure;
      saveFailed = false;
    }
    requestUpdate();
    return;
  }
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, I18N.get(FIELD_LABELS[index]),
                                                                 draft[index], INPUT_LIMITS[index], INPUT_TYPES[index]),
                         [this, index](const ActivityResult& result) {
                           if (result.isCancelled) return;
                           RenderLock lock(*this);
                           draft[index] = std::get<KeyboardResult>(result.data).text;
                           if (index != 2) displayValues[index] = readany::fitSettingsValue(renderer, draft[index]);
                           saveFailed = false;
                         });
}

void ReadAnyServerSettingsActivity::onBackButton() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}
