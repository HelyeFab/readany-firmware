#include "HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <Txt.h>
#include <Xtc.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "components/UITheme.h"
#include "readany/HeroArt.h"
#include "fontIds.h"
#include "util/BookProgress.h"

#if __has_include("activities/readany/ReadAnySyncActivity.h")
#include "activities/readany/ReadAnySyncActivity.h"
#define HOME_HAS_READANY_SYNC 1
#else
#define HOME_HAS_READANY_SYNC 0
#endif

namespace {
// Geometry from readany-ui-spec.md §3 (792x528 landscape).
constexpr int MARGIN = 16;
constexpr int HEADER_Y = 8;
constexpr int HEADER_H = 28;
constexpr int HERO_Y = 40;
constexpr int CARD_Y = 140;
constexpr int CARD_H = 94;
constexpr int CARD_RADIUS = 10;
constexpr int CARD_PAD = 12;
constexpr int CARD_COVER_W = 60;
constexpr int CARD_COVER_H = 80;
constexpr int CARD_COVER_X = MARGIN + CARD_PAD;
constexpr int CARD_COVER_Y = CARD_Y + (CARD_H - CARD_COVER_H) / 2;
constexpr int CARD_TEXT_X = CARD_COVER_X + CARD_COVER_W + 16;
constexpr int BAR_H = 8;
constexpr int BAR_Y = CARD_Y + CARD_H - CARD_PAD - BAR_H;
constexpr int PERCENT_W = 48;
constexpr int RECENT_LABEL_Y = 242;
constexpr int RECENT_COVER_Y = 264;
constexpr int RECENT_COVER_W = 72;
constexpr int RECENT_COVER_H = 96;
constexpr int RECENT_GAP = 8;
constexpr int RECENT_TITLE_Y = RECENT_COVER_Y + RECENT_COVER_H + 6;
constexpr int TAB_H = 32;
constexpr int FOCUS_INSET = 4;

constexpr int recentCoverX(const int slot) { return MARGIN + slot * (RECENT_COVER_W + RECENT_GAP); }

const char* tabLabel(const HomeActivity::Tab tab) {
  switch (tab) {
    case HomeActivity::Tab::Library:
      return tr(STR_LIBRARY);
    case HomeActivity::Tab::Settings:
    default:
      return tr(STR_SETTINGS_TITLE);
  }
}
}  // namespace

int HomeActivity::recentCount() const {
  return std::max(0, std::min(static_cast<int>(recentBooks.size()) - 1, RECENT_SLOTS));
}

bool HomeActivity::tabEnabled(const Tab) { return true; }

void HomeActivity::loadLibraryCount() {
  // Read the count from an existing index only; a rebuild just for the header is not worth the wait.
  auto index = makeUniqueNoThrow<library::LibraryIndexFile>();
  if (!index) {
    LOG_ERR("HOME", "OOM: library index");
    return;
  }
  if (index->open(library::libraryIndexPath())) libraryBookCount = index->bookCount();
  index->close();
}

void HomeActivity::ensureThumb(RecentBook& book, const int height, bool& showingLoading, Rect& popupRect) {
  if (!book.coverBmpPath.empty() && Storage.exists(UITheme::getCoverThumbPath(book.coverBmpPath, height).c_str()))
    return;

  const auto showLoadingOnce = [&] {
    if (showingLoading) return;
    showingLoading = true;
    popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    GUI.fillPopupProgress(renderer, popupRect, 0);
  };

  // Only one parser lives at a time; EPUB/XTC objects exceed the stack budget.
  if (FsHelpers::hasReflowableBookExtension(book.path)) {
    auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
    if (!epub) {
      LOG_ERR("HOME", "OOM: cover EPUB");
      return;
    }
    book.coverBmpPath = epub->getThumbBmpPath();
    const auto thumbPath = epub->getThumbBmpPath(height);
    if (Storage.exists(thumbPath.c_str())) return;

    const bool isTextBook = Txt::isTxtOrMd(book.path);
    const auto companionCover = isTextBook ? Txt::findCompanionCoverImage(book.path) : std::string();
    if (isTextBook && companionCover.empty()) {
      book.coverBmpPath.clear();
      return;
    }

    showLoadingOnce();
    if (isTextBook) {
      epub->setupCacheDir();
      if (Txt::convertCoverImageToBmp(companionCover, thumbPath, height)) return;
    } else if (epub->generateThumbBmpFromSource(height)) {
      return;
    }
  } else if (FsHelpers::hasXtcExtension(book.path)) {
    auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
    if (!xtc) {
      LOG_ERR("HOME", "OOM: cover XTC");
      return;
    }
    book.coverBmpPath = xtc->getThumbBmpPath();
    if (Storage.exists(xtc->getThumbBmpPath(height).c_str())) return;
    if (xtc->load()) {
      showLoadingOnce();
      if (xtc->generateThumbBmp(height)) return;
    }
  }
  book.coverBmpPath.clear();
}

// Generates missing thumbs at the exact slot heights (rescaling a dithered
// thumb aliases badly) and resolves their paths once.
void HomeActivity::loadCovers() {
  bool showingLoading = false;
  Rect popupRect;
  const int count = recentBooks.empty() ? 0 : 1 + recentCount();
  for (int i = 0; i < count; ++i) {
    const int height = i == 0 ? CARD_COVER_H : RECENT_COVER_H;
    ensureThumb(recentBooks[i], height, showingLoading, popupRect);
    thumbPaths[i] =
        recentBooks[i].coverBmpPath.empty() ? std::string() : UITheme::getCoverThumbPath(recentBooks[i].coverBmpPath, height);
    if (showingLoading) GUI.fillPopupProgress(renderer, popupRect, (i + 1) * 100 / count);
  }
  coversLoaded = true;
}

void HomeActivity::prepareText() {
  const int cardTextW = renderer.getScreenWidth() - MARGIN - CARD_PAD - CARD_TEXT_X;
  cardTitleLines = {};
  if (recentBooks.empty()) {
    cardTitleLines[0] = tr(STR_HOME_START_READING);
  } else {
    const auto lines = renderer.wrappedText(UI_12_FONT_ID, recentBooks[0].title.c_str(), cardTextW, 2);
    for (size_t i = 0; i < lines.size() && i < cardTitleLines.size(); ++i) cardTitleLines[i] = lines[i];
  }
  for (int slot = 0; slot < RECENT_SLOTS; ++slot) {
    recentTitleLines[slot] = {};
    if (slot >= recentCount()) continue;
    const auto lines =
        renderer.wrappedText(SMALL_FONT_ID, recentBooks[slot + 1].title.c_str(), RECENT_COVER_W, 2);
    for (size_t i = 0; i < lines.size() && i < 2; ++i) recentTitleLines[slot][i] = lines[i];
  }
  if (continueProgress >= 0) {
    snprintf(percentText, sizeof(percentText), "%d%%", continueProgress);
  } else {
    snprintf(percentText, sizeof(percentText), "%s", tr(STR_BOOK_NEW));
  }
  bookCountText[0] = '\0';
  if (libraryBookCount >= 0) {
    snprintf(bookCountText, sizeof(bookCountText),
             libraryBookCount == 1 ? tr(STR_HOME_BOOKS_ONE) : tr(STR_HOME_BOOKS_MANY), libraryBookCount);
  }
}

void HomeActivity::onEnter() {
  Activity::onEnter();

  recentBooks.clear();
  recentBooks.reserve(1 + RECENT_SLOTS);
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) {
    if (static_cast<int>(recentBooks.size()) >= 1 + RECENT_SLOTS) break;
    if (RecentBooksStore::isMissing(book)) continue;
    recentBooks.push_back(book);
  }
  continueProgress = recentBooks.empty() ? -1 : std::min(100, loadBookProgress(recentBooks.front().path));
  loadLibraryCount();
  prepareText();

  // One snapshot spans every cover slot; it is ~8 KB on 792x528, not a framebuffer.
  coverRectX = coverRectY = coverRectW = coverRectH = 0;
  if (!recentBooks.empty()) {
    coverRectX = recentCount() > 0 ? MARGIN : CARD_COVER_X;
    coverRectY = CARD_COVER_Y;
    const int right = recentCount() > 0 ? recentCoverX(recentCount() - 1) + RECENT_COVER_W : CARD_COVER_X + CARD_COVER_W;
    const int bottom = recentCount() > 0 ? RECENT_COVER_Y + RECENT_COVER_H : CARD_COVER_Y + CARD_COVER_H;
    coverRectW = right - coverRectX;
    coverRectH = bottom - coverRectY;
  }

  focus = Section::Card;
  recentIndex = 0;
  tabIndex = 0;
  if (initialMenuItem == HomeMenuItem::LIBRARY || initialMenuItem == HomeMenuItem::SETTINGS_MENU) {
    focus = Section::Tabs;
    tabIndex = static_cast<int>(initialMenuItem == HomeMenuItem::LIBRARY ? Tab::Library : Tab::Settings);
  }

  requestUpdate();
}

void HomeActivity::onExit() {
  Activity::onExit();
  freeCoverBuffer();
}

bool HomeActivity::storeCoverBuffer() {
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  // Kept for the screen's lifetime so focus moves repaint covers without SD reads.
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  coverBufferInverted = display.isInverted();
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    freeCoverBuffer();
    return false;
  }
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  free(coverBuffer);
  coverBuffer = nullptr;
  coverBufferSize = 0;
  coverRendered = false;
}

void HomeActivity::moveTab(const int dir) {
  for (int step = 1; step <= TAB_COUNT; ++step) {
    const int next = (tabIndex + dir * step + TAB_COUNT * TAB_COUNT) % TAB_COUNT;
    if (tabEnabled(static_cast<Tab>(next))) {
      tabIndex = next;
      return;
    }
  }
}

void HomeActivity::activateTab(const Tab tab) {
  switch (tab) {
    case Tab::Library:
      activityManager.goToLibrary();
      return;
    case Tab::Settings:
      activityManager.goToSettings();
      return;
    default:
      return;
  }
}

void HomeActivity::activateFocus() {
  switch (focus) {
    case Section::Card:
      if (recentBooks.empty()) {
        activityManager.goToLibrary();
      } else {
        activityManager.goToReader(recentBooks[0].path);
      }
      return;
    case Section::Recent:
      if (recentIndex < recentCount()) activityManager.goToReader(recentBooks[recentIndex + 1].path);
      return;
    case Section::Tabs:
      activateTab(static_cast<Tab>(tabIndex));
      return;
  }
}

// Up/Down move between sections; Left/Right move within the recent row or tab bar.
void HomeActivity::loop() {
  using Button = MappedInputManager::Button;

  // Both side buttons held on the home screen open Sync. The tab bar only
  // carries Library and Settings so it stays slim; sync is a hold away.
#if HOME_HAS_READANY_SYNC
  {
    static unsigned long bothDownSince = 0;
    const bool bothDown = mappedInput.isPressed(Button::Up) && mappedInput.isPressed(Button::Down);
    if (bothDown) {
      if (bothDownSince == 0) bothDownSince = millis();
      else if (millis() - bothDownSince >= 400) {
        bothDownSince = 0;
        activityManager.replaceActivity(std::make_unique<ReadAnySyncActivity>(renderer, mappedInput));
        return;
      }
    } else {
      bothDownSince = 0;
    }
  }
#endif

  if (mappedInput.wasReleased(Button::Confirm)) {
    activateFocus();
    return;
  }
  // Back is otherwise unused on the home screen: resume the last book.
  if (mappedInput.wasReleased(Button::Back) && !recentBooks.empty()) {
    activityManager.goToReader(recentBooks[0].path);
    return;
  }

  // The X3's side buttons are Up/Down, and they are the ones a thumb finds.
  // On the home screen they switch tabs directly, the way a bottom nav bar
  // behaves: Up = previous tab, Down = next, Enter opens it. The continue card
  // keeps the initial focus; Back still resumes the last book from anywhere.
  buttonNavigator.onPressAndContinuous({Button::Up}, [this] {
    focus = Section::Tabs;
    moveTab(-1);
    requestUpdate();
  });
  buttonNavigator.onPressAndContinuous({Button::Down}, [this] {
    focus = Section::Tabs;
    moveTab(1);
    requestUpdate();
  });
  const auto moveWithin = [this](const int dir) {
    if (focus == Section::Recent) {
      const int count = recentCount();
      recentIndex = (recentIndex + dir + count) % count;
    } else if (focus == Section::Tabs) {
      moveTab(dir);
    } else {
      return;
    }
    requestUpdate();
  };
  buttonNavigator.onPressAndContinuous({Button::Left}, [&moveWithin] { moveWithin(-1); });
  buttonNavigator.onPressAndContinuous({Button::Right}, [&moveWithin] { moveWithin(1); });
}

// Draws cover art only, into a framebuffer that is still blank in the cover
// region, so the snapshot holds art and nothing that depends on focus.
void HomeActivity::drawCovers() {
  const int count = recentBooks.empty() ? 0 : 1 + recentCount();
  for (int i = 0; i < count; ++i) {
    if (thumbPaths[i].empty()) continue;
    const Rect slot = i == 0 ? Rect{CARD_COVER_X, CARD_COVER_Y, CARD_COVER_W, CARD_COVER_H}
                             : Rect{recentCoverX(i - 1), RECENT_COVER_Y, RECENT_COVER_W, RECENT_COVER_H};
    HalFile file;
    if (!Storage.openFileForRead("HOME", thumbPaths[i], file)) continue;
    Bitmap bitmap(file);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) BaseTheme::drawCoverThumbFill(renderer, bitmap, slot);
    file.close();
  }
}

void HomeActivity::drawHeader() const {
  const int width = renderer.getScreenWidth();
  renderer.drawText(UI_12_FONT_ID, MARGIN, HEADER_Y, tr(STR_LIBRARY), true, EpdFontFamily::BOLD);
  if (bookCountText[0] != '\0') {
    const int textW = renderer.getTextWidth(SMALL_FONT_ID, bookCountText);
    const int y = HEADER_Y + HEADER_H - renderer.getLineHeight(SMALL_FONT_ID);
    renderer.drawText(SMALL_FONT_ID, width - MARGIN - textW, y, bookCountText);
  }
}

void HomeActivity::drawHero() const {
  const int width = renderer.getScreenWidth();
  // The art is 1bpp and byte-aligned into the framebuffer, so place it on a
  // multiple of 8 to keep the blit on its fast path.
  const int artX = width - MARGIN - readanyart::HERO_WIDTH;
  // Per-pixel rather than GfxRenderer::drawImage: that blit does not rotate its
  // bits (see the TODO there) and lands off-panel in Portrait.
  const int rowBytes = (readanyart::HERO_WIDTH + 7) / 8;
  for (int row = 0; row < readanyart::HERO_HEIGHT; ++row) {
    for (int col = 0; col < readanyart::HERO_WIDTH; ++col) {
      const uint8_t byte = readanyart::HERO_ART[row * rowBytes + (col >> 3)];
      const bool ink = ((byte >> (7 - (col & 7))) & 1) == 0;
      if (ink) renderer.drawPixel(artX + col, HERO_Y + row, true);
    }
  }
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  const int textY = HERO_Y + (readanyart::HERO_HEIGHT - lineH) / 2;
  renderer.drawText(UI_12_FONT_ID, MARGIN, textY, tr(STR_HOME_HERO), true, EpdFontFamily::BOLD);
}

void HomeActivity::drawCard() const {
  const int width = renderer.getScreenWidth();
  const int cardW = width - 2 * MARGIN;
  // Focus thickens the border; inversion is reserved for the tab bar.
  renderer.drawRoundedRect(MARGIN, CARD_Y, cardW, CARD_H, focus == Section::Card ? 3 : 1, CARD_RADIUS, true);

  const int textRight = width - MARGIN - CARD_PAD;
  if (recentBooks.empty()) {
    const int y = CARD_Y + (CARD_H - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
    renderer.drawText(UI_12_FONT_ID, CARD_COVER_X, y, cardTitleLines[0].c_str(), true, EpdFontFamily::BOLD);
    return;
  }

  renderer.drawRect(CARD_COVER_X, CARD_COVER_Y, CARD_COVER_W, CARD_COVER_H);
  const int labelY = CARD_COVER_Y;
  renderer.drawText(SMALL_FONT_ID, CARD_TEXT_X, labelY, tr(STR_HOME_CONTINUE_LABEL));
  int y = labelY + renderer.getLineHeight(SMALL_FONT_ID) + 2;
  for (const auto& line : cardTitleLines) {
    if (line.empty()) break;
    renderer.drawText(UI_12_FONT_ID, CARD_TEXT_X, y, line.c_str());
    y += renderer.getLineHeight(UI_12_FONT_ID);
  }

  const int barW = textRight - PERCENT_W - CARD_TEXT_X;
  renderer.drawRect(CARD_TEXT_X, BAR_Y, barW, BAR_H);
  if (continueProgress > 0) renderer.fillRect(CARD_TEXT_X, BAR_Y, barW * continueProgress / 100, BAR_H);
  const int percentW = renderer.getTextWidth(SMALL_FONT_ID, percentText);
  const int percentY = BAR_Y + BAR_H / 2 - renderer.getLineHeight(SMALL_FONT_ID) / 2;
  renderer.drawText(SMALL_FONT_ID, textRight - percentW, percentY, percentText);
}

void HomeActivity::drawRecent() const {
  const int count = recentCount();
  if (count == 0) return;
  renderer.drawText(SMALL_FONT_ID, MARGIN, RECENT_LABEL_Y, tr(STR_HOME_RECENTLY_READ));
  const int lineH = renderer.getLineHeight(SMALL_FONT_ID);
  for (int slot = 0; slot < count; ++slot) {
    const int x = recentCoverX(slot);
    renderer.drawRect(x, RECENT_COVER_Y, RECENT_COVER_W, RECENT_COVER_H);
    if (focus == Section::Recent && slot == recentIndex) {
      renderer.drawRect(x - FOCUS_INSET, RECENT_COVER_Y - FOCUS_INSET, RECENT_COVER_W + 2 * FOCUS_INSET,
                        RECENT_COVER_H + 2 * FOCUS_INSET, 2, true);
    }
    for (int line = 0; line < 2; ++line) {
      const auto& text = recentTitleLines[slot][line];
      if (text.empty()) break;
      renderer.drawText(SMALL_FONT_ID, x, RECENT_TITLE_Y + line * lineH, text.c_str());
    }
  }
}

void HomeActivity::drawTabs() const {
  const int width = renderer.getScreenWidth();
  const int slotW = (width - 2 * MARGIN) / TAB_COUNT;
  const int tabY = renderer.getScreenHeight() - 96;  // above the hint band, with clearance
  // The rule sits under the labels, so the tab bar reads as a bar with the
  // labels on top of it rather than as a header over them.
  renderer.drawLine(MARGIN, tabY + TAB_H + 2, width - MARGIN - 1, tabY + TAB_H + 2);
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  for (int i = 0; i < TAB_COUNT; ++i) {
    const auto tab = static_cast<Tab>(i);
    const char* label = tabLabel(tab);
    const int x = MARGIN + i * slotW;
    // Always mark the tab that Enter would open, like a bottom nav bar.
    // Highlighting only while the bar has focus left the screen with no
    // visible selection at all, so Left/Right looked like dead keys.
    const bool active = i == tabIndex;
    if (active) renderer.fillRect(x + 2, tabY + 3, slotW - 4, TAB_H - 3);
    // A disabled tab is drawn in the small font and skipped by navigation.
    const int font = tabEnabled(tab) ? UI_12_FONT_ID : SMALL_FONT_ID;
    const int textW = renderer.getTextWidth(font, label);
    const int textH = font == UI_12_FONT_ID ? lineH : renderer.getLineHeight(SMALL_FONT_ID);
    renderer.drawText(font, x + (slotW - textW) / 2, tabY + 2 + (TAB_H - textH) / 2, label, !active);
  }
}

void HomeActivity::render(RenderLock&&) {
  // One-time SD work (thumb generation may show a progress popup) before the first paint.
  if (!coversLoaded) loadCovers();

  // A snapshot taken in the other output polarity would paste back as a negative.
  if (coverBuffer && coverBufferInverted != display.isInverted()) freeCoverBuffer();

  renderer.clearScreen();
  if (!(coverRendered && restoreCoverBuffer())) {
    drawCovers();
    coverRendered = storeCoverBuffer();
  }
  drawHeader();
  drawHero();
  drawCard();
  drawRecent();
  drawTabs();

  // The hint bar is the only thing that says what the four unlabeled buttons do
  // here; the tab bar above it is content, not chrome, so both fit.
  const auto labels = mappedInput.mapLabels(recentBooks.empty() ? "" : tr(STR_RESUME), tr(STR_SELECT),
                                            tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstRenderDone = true;
}
