#pragma once
// Serial test hooks for on-device layout checks (CMD:PAGETEXT, CMD:SPINE).
// While page dumping is on, the reader does not save progress or touch
// Recents, so a scripted run leaves the user's reading state alone. Only T5S3
// builds with CROSSPOINT_SERIAL_TEST_HOOKS have them; others get no-ops.

class GfxRenderer;
class Page;

namespace readertest {
#if defined(CROSSPOINT_SERIAL_TEST_HOOKS) && FREEINK_DEVICE_LILYGO
inline bool dumpPageText = false;
// Spine item to jump to on the reader's next loop (-1 = none).
inline int pendingSpineJump = -1;

// Logs the page's laid-out text ("[PT] L <line>") and any visible word that
// measures zero width ("[PT] ZERO [word]"), framed by BEGIN/END lines.
void dumpPage(const GfxRenderer& renderer, const Page& page, int fontId, int spine, int pageNumber);
#else
constexpr bool dumpPageText = false;
constexpr int pendingSpineJump = -1;
inline void dumpPage(const GfxRenderer&, const Page&, int, int, int) {}
#endif
}  // namespace readertest
