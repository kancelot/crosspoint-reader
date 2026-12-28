#pragma once

#include <Epub/Page.h>
#include <GfxRenderer.h>

#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Shows one footnote in a panel over the book page, next to the tapped word. Finishing with a
// FootnoteResult asks the reader to open the note in the book; cancelling just closes.
class FootnotePopupActivity final : public Activity {
 public:
  // The tapped link in screen coordinates; a zero height means unknown and docks the panel at the bottom.
  struct Anchor {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  // `page` redraws the book page when the framebuffer no longer holds it.
  FootnotePopupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string html, std::string href,
                        const Anchor& anchor, std::unique_ptr<Page> page, int marginLeft, int marginTop,
                        bool framebufferHasPage)
      : Activity("FootnotePopup", renderer, mappedInput),
        html(std::move(html)),
        href(std::move(href)),
        anchor(anchor),
        page(std::move(page)),
        marginLeft(marginLeft),
        marginTop(marginTop),
        framebufferHasPage(framebufferHasPage) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isReaderActivity() const override { return true; }

 private:
  struct Box {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool contains(const int px, const int py) const { return px >= x && px < x + width && py >= y && py < y + height; }
  };

  void layout();
  void drawBackground();
  void drawPanel();
  void close();
  void openInBook();
  void turnPage(int delta);

  std::string html;
  std::string href;
  const Anchor anchor;
  std::unique_ptr<Page> page;
  const int marginLeft;
  const int marginTop;
  const bool framebufferHasPage;

  std::vector<std::unique_ptr<Page>> notePages;
  std::unique_ptr<uint8_t[]> background;
  bool backgroundSaved = false;
  bool firstFrameDrawn = false;
  int currentPage = 0;
  Box panel;
  Box button;
  int footerHeight = 0;
  GfxRenderer::Orientation orientation = GfxRenderer::Orientation::Portrait;
  uint8_t settingsOrientation = 0;
};
