#include "ReaderTestHooks.h"

#if defined(CROSSPOINT_SERIAL_TEST_HOOKS) && FREEINK_DEVICE_LILYGO

#include <Arduino.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <GfxRenderer.h>
#include <Logging.h>

#include <string>

namespace readertest {
void dumpPage(const GfxRenderer& renderer, const Page& page, const int fontId, const int spine, const int pageNumber) {
  LOG_INF("PT", "BEGIN spine=%d page=%d", spine, pageNumber);
  for (const auto& el : page.elements) {
    if (el->getTag() != TAG_PageLine) continue;
    const TextBlock* block = static_cast<const PageLine*>(el.get())->getBlock();
    if (!block) continue;
    std::string line, zero;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* w = block->wordText(i);
      line += w;
      if (*w && *w != ' ' && renderer.getTextAdvanceX(fontId, w, block->wordStyle(i)) <= 0) {
        zero += " [";
        zero += w;
        zero += "]";
      }
    }
    LOG_INF("PT", "L %s", line.c_str());
    delay(3);  // keep the serial log from merging lines
    if (!zero.empty()) LOG_INF("PT", "ZERO%s", zero.c_str());
  }
  LOG_INF("PT", "END");
}
}  // namespace readertest

#endif  // CROSSPOINT_SERIAL_TEST_HOOKS
