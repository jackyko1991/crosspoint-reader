#include "ReaderTestHooks.h"

#if defined(CROSSPOINT_SERIAL_TEST_HOOKS) && FREEINK_DEVICE_LILYGO

#include <Arduino.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <GfxRenderer.h>
#include <Logging.h>

#include <string>

namespace readertest {
TurnTimer::TurnTimer() : start(millis()) {}

void TurnTimer::markBwShown() { bwShown = millis(); }

TurnTimer::~TurnTimer() {
  const unsigned long end = millis();
  const unsigned long key = lastKeyMs && lastKeyMs <= start ? start - lastKeyMs : 0;
  LOG_INF("PT", "TURN key_to_render=%lu bw_shown=%lu total=%lu images=%d", key, bwShown ? bwShown - start : 0,
          end - start, images);
  lastKeyMs = 0;
}

void dumpPage(const GfxRenderer& renderer, const Page& page, const int fontId, const int spine, const int pageNumber) {
  LOG_INF("PT", "BEGIN spine=%d page=%d", spine, pageNumber);
  for (const auto& el : page.elements) {
    if (el->getTag() != TAG_PageLine) continue;
    const TextBlock* block = static_cast<const PageLine*>(el.get())->getBlock();
    if (!block) continue;
    std::string line, zero, overlap;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* w = block->wordText(i);
      line += w;
      const int advance = renderer.getTextAdvanceX(block->wordFontId(i, fontId), w, block->wordStyle(i));
      if (*w && *w != ' ' && advance <= 0) {
        zero += " [";
        zero += w;
        zero += "]";
      }
      // A word that runs into the next one is drawn on top of it.
      if (i + 1 < block->wordCount() && block->wordXpos(i) + advance > block->wordXpos(i + 1) + 1) {
        overlap += " [" + std::string(w) + "|" + block->wordText(i + 1) + " by " +
                   std::to_string(block->wordXpos(i) + advance - block->wordXpos(i + 1)) + "]";
      }
    }
    LOG_INF("PT", "L %s", line.c_str());
    delay(3);  // keep the serial log from merging lines
    if (!zero.empty()) LOG_INF("PT", "ZERO%s", zero.c_str());
    if (!overlap.empty()) LOG_INF("PT", "OVERLAP%s", overlap.c_str());
  }
  LOG_INF("PT", "END");
}
}  // namespace readertest

#endif  // CROSSPOINT_SERIAL_TEST_HOOKS
