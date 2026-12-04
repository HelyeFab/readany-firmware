#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

struct Rect;

// ReadAny mobile home: header, hero line, continue card, recent row, tab bar.
class HomeActivity final : public Activity {
 public:
  static constexpr int RECENT_SLOTS = 4;
  static constexpr int TAB_COUNT = 2;
  enum class Section : uint8_t { Card, Recent, Tabs };
  enum class Tab : uint8_t { Library, Settings };

 private:
  ButtonNavigator buttonNavigator;
  Section focus = Section::Card;
  int recentIndex = 0;  // Focused cover in the recent row.
  int tabIndex = 0;     // Focused tab while the tab bar has focus.
  bool coversLoaded = false;
  bool firstRenderDone = false;

  // recentBooks[0] is the continue card; [1..RECENT_SLOTS] fill the recent row.
  std::vector<RecentBook> recentBooks;
  int continueProgress = -1;  // Whole percent, -1 when never opened.
  int libraryBookCount = -1;  // -1 hides the header count.

  // Text and thumb paths prepared outside draw so the draw pass never allocates.
  std::array<std::string, 2> cardTitleLines;
  std::array<std::array<std::string, 2>, RECENT_SLOTS> recentTitleLines;
  std::array<std::string, 1 + RECENT_SLOTS> thumbPaths;
  char bookCountText[24] = {};
  char percentText[8] = {};

  // Cover snapshot: all cover slots share one region, drawn once from SD.
  bool coverRendered = false;
  bool coverBufferInverted = false;  // Night mode stores images pre-inverted.
  uint8_t* coverBuffer = nullptr;
  size_t coverBufferSize = 0;
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;

  const HomeMenuItem initialMenuItem;
  const bool cleanInitialRefresh;

  int recentCount() const;
  static bool tabEnabled(Tab tab);
  void moveTab(int dir);
  void activateFocus();
  void activateTab(Tab tab);

  void loadLibraryCount();
  void ensureThumb(RecentBook& book, int height, bool& showingLoading, Rect& popupRect);
  void loadCovers();
  void prepareText();

  void drawCovers();
  void drawHeader() const;
  void drawCard() const;
  void drawHero() const;
  void drawRecent() const;
  void drawTabs() const;

  bool storeCoverBuffer();
  bool restoreCoverBuffer();
  void freeCoverBuffer();

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput),
        initialMenuItem(initialMenuItemValue),
        cleanInitialRefresh(cleanInitialRefresh) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
};
