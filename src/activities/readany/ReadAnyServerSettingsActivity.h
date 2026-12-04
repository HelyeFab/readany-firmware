#pragma once

#include <array>
#include <string>

#include "activities/UiListActivity.h"

class ReadAnyServerSettingsActivity final : public UiListActivity {
 public:
  // The caller loads ReadAnyConfig before opening this draft form.
  ReadAnyServerSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;

 private:
  int listCount() const override;
  const char* headerTitle() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;

  std::array<std::string, 4> draft;
  std::array<std::string, 4> displayValues;
  bool allowInsecure = false;
  bool saveFailed = false;
};

namespace readany {
std::string fitSettingsValue(const GfxRenderer& renderer, const std::string& value);
}  // namespace readany
