#include "FootnotePopupActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/DictHtmlPages.h"

namespace {
constexpr int SCREEN_MARGIN = 14;
constexpr int BORDER = 2;
constexpr int PADDING = 12;
constexpr int FOOTER_PADDING = 10;
constexpr int BUTTON_PADDING = 14;
constexpr int ANCHOR_GAP = 8;
}  // namespace

void FootnotePopupActivity::onEnter() {
  Activity::onEnter();
  orientation = renderer.getOrientation();
  settingsOrientation = SETTINGS.orientation;
  layout();
  if (notePages.empty()) return;  // loop() opens the note in the book instead

  background = makeUniqueNoThrow<uint8_t[]>(renderer.getBufferSize());
  if (!background) {
    LOG_ERR("FNP", "OOM: %zu byte page snapshot", renderer.getBufferSize());
  }
  requestUpdate();
}

void FootnotePopupActivity::layout() {
  const int screenHeight = renderer.getScreenHeight();
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  if (!mappedInput.hasTouch()) bottom += UITheme::getInstance().getMetrics().buttonHintsHeight;

  footerHeight = renderer.getLineHeight(UI_10_FONT_ID) + 2 * FOOTER_PADDING;
  panel.x = left + SCREEN_MARGIN;
  panel.width = renderer.getScreenWidth() - left - right - 2 * SCREEN_MARGIN;

  const int usableTop = top + SCREEN_MARGIN;
  const int usableBottom = screenHeight - bottom - SCREEN_MARGIN;
  bool above = false;
  int space = usableBottom - usableTop;
  if (anchor.height > 0) {
    const int spaceAbove = anchor.y - ANCHOR_GAP - usableTop;
    const int spaceBelow = usableBottom - (anchor.y + anchor.height + ANCHOR_GAP);
    above = spaceAbove >= screenHeight * 35 / 100 || spaceAbove >= spaceBelow;
    space = above ? spaceAbove : spaceBelow;
  }

  const int chrome = 2 * (BORDER + PADDING) + footerHeight;
  const int bodyWidth = panel.width - 2 * (BORDER + PADDING);
  const int fontId = SETTINGS.getReaderFontId();
  const int lineHeight =
      std::max(renderer.getLineHeight(fontId), renderer.getLineHeight(fontId, SETTINGS.getReaderLineCompression()));
  int height = std::min(screenHeight * 55 / 100, space);
  if (bodyWidth <= 0 || height - chrome < 2 * lineHeight) return;
  if (!buildDictionaryHtmlPages(renderer, html, static_cast<uint16_t>(bodyWidth),
                                static_cast<uint16_t>(height - chrome), notePages)) {
    return;
  }

  // A short note gets a panel no taller than its text.
  if (notePages.size() == 1) {
    int used = 0;
    for (const auto& element : notePages[0]->elements) used = std::max<int>(used, element->yPos);
    height = std::min(height, used + lineHeight + lineHeight / 2 + chrome);
  }

  if (anchor.height == 0) {
    panel.y = usableBottom - height;
  } else {
    panel.y = above ? anchor.y - ANCHOR_GAP - height : anchor.y + anchor.height + ANCHOR_GAP;
  }
  panel.height = height;

  button.width = renderer.getTextWidth(UI_10_FONT_ID, tr(STR_GO_TO_PASSAGE)) + 2 * BUTTON_PADDING;
  button.height = footerHeight;
  button.x = panel.x + panel.width - BORDER - PADDING - button.width;
  button.y = panel.y + panel.height - BORDER - footerHeight;
}

void FootnotePopupActivity::loop() {
  if (notePages.empty()) {
    openInBook();
    return;
  }
  // The control center rotated the screen: the layout no longer fits, the reader reflows.
  if (SETTINGS.orientation != settingsOrientation || renderer.getOrientation() != orientation) {
    close();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasPowerSingleClick()) {
    openInBook();
    return;
  }

  int touchX = 0;
  int touchY = 0;
  if (mappedInput.hasTouch() && mappedInput.wasScreenTapped(touchX, touchY)) {
    haptic_feedback::touchAction();
    if (!panel.contains(touchX, touchY)) {
      close();
    } else if (button.contains(touchX, touchY)) {
      openInBook();
    } else {
      turnPage(touchX < panel.x + panel.width / 2 ? -1 : 1);
    }
    return;
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Up ||
      mappedInput.wasPressed(MappedInputManager::Button::ScreenRight) ||
      mappedInput.wasPressed(MappedInputManager::Button::ScreenDown) ||
      mappedInput.wasPressed(MappedInputManager::Button::PageForward)) {
    turnPage(1);
  } else if (swipe == MappedInputManager::SwipeDir::Right || swipe == MappedInputManager::SwipeDir::Down ||
             mappedInput.wasPressed(MappedInputManager::Button::ScreenLeft) ||
             mappedInput.wasPressed(MappedInputManager::Button::ScreenUp) ||
             mappedInput.wasPressed(MappedInputManager::Button::PageBack)) {
    turnPage(-1);
  }
}

void FootnotePopupActivity::turnPage(const int delta) {
  {
    RenderLock lock;
    const int next = currentPage + delta;
    if (next < 0 || next >= static_cast<int>(notePages.size())) return;
    currentPage = next;
  }
  requestUpdate();
}

void FootnotePopupActivity::close() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void FootnotePopupActivity::openInBook() {
  ActivityResult result;
  result.data = FootnoteResult{href};
  setResult(std::move(result));
  finish();
}

void FootnotePopupActivity::drawBackground() {
  if (!backgroundSaved && (!framebufferHasPage || firstFrameDrawn)) {
    renderer.clearScreen();
    if (page) page->render(renderer, SETTINGS.getReaderFontId(), marginLeft, marginTop);
  }
  if (!background) return;

  const int width = renderer.getScreenWidth();
  const int height = renderer.getScreenHeight();
  if (backgroundSaved) {
    renderer.writeFramebufferRegion(0, 0, width, height, background.get());
  } else {
    backgroundSaved =
        renderer.readFramebufferRegion(0, 0, width, height, background.get(), renderer.getBufferSize()) > 0;
  }
}

void FootnotePopupActivity::drawPanel() {
  if (anchor.height > 0) {
    renderer.drawRect(anchor.x - 2, anchor.y - 2, anchor.width + 4, anchor.height + 4, true);
  }
  renderer.fillRect(panel.x, panel.y, panel.width, panel.height, false);
  renderer.drawRect(panel.x, panel.y, panel.width, panel.height, BORDER, true);

  const int fontId = SETTINGS.getReaderFontId();
  const int bodyX = panel.x + BORDER + PADDING;
  const int bodyY = panel.y + BORDER + PADDING;
  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  notePages[currentPage]->render(renderer, fontId, bodyX, bodyY);  // scan pass: records codepoints only
  scope.endScanAndPrewarm();
  notePages[currentPage]->render(renderer, fontId, bodyX, bodyY);

  renderer.drawLine(panel.x, button.y, panel.x + panel.width - 1, button.y, true);
  const int textY = button.y + FOOTER_PADDING;
  if (notePages.size() > 1) {
    char counter[16];
    snprintf(counter, sizeof(counter), "%d/%d", currentPage + 1, static_cast<int>(notePages.size()));
    renderer.drawText(UI_10_FONT_ID, bodyX, textY, counter);
  }
  renderer.drawRoundedRect(button.x, button.y + 4, button.width, button.height - 8, 1, 6, true);
  renderer.drawText(UI_10_FONT_ID, button.x + BUTTON_PADDING, textY, tr(STR_GO_TO_PASSAGE));
}

void FootnotePopupActivity::render(RenderLock&&) {
  if (notePages.empty()) return;
  drawBackground();
  firstFrameDrawn = true;
  drawPanel();
  if (!mappedInput.hasTouch()) {
    const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_LEFT),
                                                         tr(STR_DIR_RIGHT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
