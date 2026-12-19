#include <gtest/gtest.h>

#include <vector>

#include "lib/GfxRenderer/Gray8Page.h"

namespace {
constexpr int W = 8;
constexpr int H = 6;

struct Page {
  std::vector<uint8_t> buf = std::vector<uint8_t>(W * H, 0x55);
  Gray8Page page{buf.data(), W, H};
  uint8_t at(int x, int y) const { return buf[y * W + x]; }
};

// One 2-bit glyph row: raw samples 3 (black), 2, 1, 0 (white).
const uint8_t kRamp[] = {0b11100100};
const uint8_t kMap[4] = {0, 80, 160, 255};
}  // namespace

TEST(Gray8Page, ClearFillsEveryPixel) {
  Page p;
  p.page.clear(200);
  for (int i = 0; i < W * H; ++i) EXPECT_EQ(p.buf[i], 200);
}

TEST(Gray8Page, FillRectIsInclusiveAndClipped) {
  Page p;
  p.page.clear(255);
  p.page.fillRect(-3, 1, 2, 2, 0);
  EXPECT_EQ(p.at(0, 1), 0);
  EXPECT_EQ(p.at(2, 2), 0);
  EXPECT_EQ(p.at(3, 1), 255);
  EXPECT_EQ(p.at(0, 0), 255);
  EXPECT_EQ(p.at(0, 3), 255);
}

TEST(Gray8Page, BlackTextDarkensAndWhiteTextLightens) {
  Page p;
  p.page.clear(128);
  p.page.blend(1, 1, 60, /*black=*/true);
  p.page.blend(2, 1, 200, /*black=*/true);  // lighter than the page: no change
  p.page.blend(3, 1, 60, /*black=*/false);  // white ink at 60 -> 195
  EXPECT_EQ(p.at(1, 1), 60);
  EXPECT_EQ(p.at(2, 1), 128);
  EXPECT_EQ(p.at(3, 1), 195);
}

TEST(Gray8Page, OutOfRangeWritesAreIgnored) {
  Page p;
  p.page.set(-1, 0, 0);
  p.page.set(W, 0, 0);
  p.page.blend(0, H, 0, true);
  for (int i = 0; i < W * H; ++i) EXPECT_EQ(p.buf[i], 0x55);
}

TEST(Gray8Page, InvertFlipsLevels) {
  Page p;
  p.page.clear(0);
  p.page.set(1, 1, 200);
  p.page.invert();
  EXPECT_EQ(p.at(0, 0), 255);
  EXPECT_EQ(p.at(1, 1), 55);
}

TEST(Gray8Page, GlyphMapsSamplesToLevelsAndSkipsWhite) {
  Page p;
  p.page.clear(255);
  const glyphBitmap::Frame frame{2, 3, 1, 0, 0, 1};
  p.page.drawGlyph(kRamp, 4, 1, /*twoBit=*/true, frame, {0, 0, 4, 1}, kMap, /*black=*/true);
  EXPECT_EQ(p.at(2, 3), 0);
  EXPECT_EQ(p.at(3, 3), 80);
  EXPECT_EQ(p.at(4, 3), 160);
  EXPECT_EQ(p.at(5, 3), 255);
}

TEST(Gray8Page, GlyphFollowsRotatedFrame) {
  Page p;
  p.page.clear(255);
  // Glyph x runs up the panel, as in 90-degree rotated text.
  const glyphBitmap::Frame frame{1, 4, 0, -1, 1, 0};
  p.page.drawGlyph(kRamp, 4, 1, true, frame, {0, 0, 4, 1}, kMap, true);
  EXPECT_EQ(p.at(1, 4), 0);
  EXPECT_EQ(p.at(1, 3), 80);
  EXPECT_EQ(p.at(1, 2), 160);
}

TEST(Gray8Page, GlyphHonoursClipAndOneBitFonts) {
  Page p;
  p.page.clear(255);
  const uint8_t oneBit[] = {0b10100000};
  const glyphBitmap::Frame frame{0, 0, 1, 0, 0, 1};
  p.page.drawGlyph(oneBit, 4, 1, /*twoBit=*/false, frame, {1, 0, 4, 1}, kMap, true);
  EXPECT_EQ(p.at(0, 0), 255);  // clipped away
  EXPECT_EQ(p.at(2, 0), 0);
  EXPECT_EQ(p.at(1, 0), 255);
}

TEST(Gray8Page, RunWritesAlongAStep) {
  Page p;
  p.page.clear(255);
  const uint8_t src[] = {10, 20, 30};
  p.page.writeRun(1, 4, 0, -1, src, 3);  // up the panel, as in portrait
  EXPECT_EQ(p.at(1, 4), 10);
  EXPECT_EQ(p.at(1, 3), 20);
  EXPECT_EQ(p.at(1, 2), 30);
  p.page.writeRun(5, 0, 1, 0, src, 3);
  EXPECT_EQ(p.at(7, 0), 30);
}

TEST(Gray8Page, RunOutsideThePageIsDropped) {
  Page p;
  p.page.clear(255);
  const uint8_t src[] = {1, 2, 3, 4};
  p.page.writeRun(6, 0, 1, 0, src, 4);   // would run past the right edge
  p.page.writeRun(0, 1, 0, -1, src, 3);  // would run above the top
  for (int i = 0; i < W * H; ++i) EXPECT_EQ(p.buf[i], 255);
}
