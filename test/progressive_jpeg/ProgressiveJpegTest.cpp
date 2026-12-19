// The patched stb_image decodes progressive JPEGs luma-only, optionally at
// 1/2, 1/4 or 1/8 scale. Full scale must match stock stb byte for byte; a
// reduced scale must stay close to a box average of the full decode.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "Fixtures.h"
#include "lib/stb_image/stb_image.h"

namespace {
struct Gray {
  std::vector<uint8_t> px;
  int w = 0;
  int h = 0;
};

Gray decode(const unsigned char* data, const unsigned len, const bool lumaOnly, const int scale) {
  stbi__jpeg_luma_only_request = lumaOnly ? 1 : 0;
  stbi__jpeg_luma_scale_request = scale;
  Gray out;
  int comp = 0;
  uint8_t* px = stbi_load_from_memory(data, static_cast<int>(len), &out.w, &out.h, &comp, 1);
  stbi__jpeg_luma_only_request = 0;
  stbi__jpeg_luma_scale_request = 1;
  if (px) {
    out.px.assign(px, px + static_cast<size_t>(out.w) * out.h);
    stbi_image_free(px);
  }
  return out;
}

// Mean of each s x s block (clipped at the right and bottom edges).
Gray boxAverage(const Gray& full, const int s) {
  Gray out{{}, (full.w + s - 1) / s, (full.h + s - 1) / s};
  for (int y = 0; y < out.h; ++y) {
    for (int x = 0; x < out.w; ++x) {
      int sum = 0, n = 0;
      for (int yy = y * s; yy < std::min(full.h, (y + 1) * s); ++yy) {
        for (int xx = x * s; xx < std::min(full.w, (x + 1) * s); ++xx, ++n) sum += full.px[yy * full.w + xx];
      }
      out.px.push_back(static_cast<uint8_t>((sum + n / 2) / n));
    }
  }
  return out;
}

void expectCloseToBoxAverage(const unsigned char* data, const unsigned len) {
  const Gray full = decode(data, len, false, 1);
  ASSERT_FALSE(full.px.empty());
  for (const int s : {2, 4, 8}) {
    SCOPED_TRACE(s);
    const Gray scaled = decode(data, len, true, s);
    const Gray expected = boxAverage(full, s);
    ASSERT_EQ(scaled.w, expected.w);
    ASSERT_EQ(scaled.h, expected.h);
    double total = 0;
    for (size_t i = 0; i < scaled.px.size(); ++i) total += std::abs(scaled.px[i] - expected.px[i]);
    EXPECT_LT(total / scaled.px.size(), 4.0);
  }
}
}  // namespace

TEST(ProgressiveJpeg, LumaOnlyFullScaleMatchesStockDecode) {
  for (const auto& [data, len] : {std::pair{prog_color_jpg, prog_color_jpg_len},
                                  {prog_gray_jpg, prog_gray_jpg_len},
                                  {prog_odd_jpg, prog_odd_jpg_len}}) {
    const Gray stock = decode(data, len, false, 1);
    const Gray luma = decode(data, len, true, 1);
    ASSERT_FALSE(stock.px.empty());
    EXPECT_EQ(luma.w, stock.w);
    EXPECT_EQ(luma.h, stock.h);
    EXPECT_EQ(luma.px, stock.px);
  }
}

TEST(ProgressiveJpeg, ReducedScaleIsCloseToABoxAverage) {
  expectCloseToBoxAverage(prog_color_jpg, prog_color_jpg_len);
  expectCloseToBoxAverage(prog_odd_jpg, prog_odd_jpg_len);
}

TEST(ProgressiveJpeg, BaselineIgnoresTheScaleRequest) {
  const Gray stock = decode(base_color_jpg, base_color_jpg_len, false, 1);
  const Gray asked = decode(base_color_jpg, base_color_jpg_len, true, 4);
  ASSERT_FALSE(stock.px.empty());
  EXPECT_EQ(asked.w, stock.w);
  EXPECT_EQ(asked.h, stock.h);
  EXPECT_EQ(asked.px, stock.px);
}
