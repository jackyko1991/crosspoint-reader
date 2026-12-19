#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "lib/Epub/Epub/converters/Gray8ImageFile.h"

TEST(Gray8ImageFile, HeaderRoundTrips) {
  uint8_t header[px8::HEADER_SIZE];
  px8::writeHeader(header, 524, 843);
  uint16_t w = 0, h = 0;
  ASSERT_TRUE(px8::readHeader(header, w, h));
  EXPECT_EQ(w, 524);
  EXPECT_EQ(h, 843);
}

TEST(Gray8ImageFile, RejectsOtherFilesAndEmptySizes) {
  uint8_t header[px8::HEADER_SIZE];
  uint16_t w, h;
  px8::writeHeader(header, 10, 10);
  header[0] = 'X';
  EXPECT_FALSE(px8::readHeader(header, w, h));
  px8::writeHeader(header, 0, 10);
  EXPECT_FALSE(px8::readHeader(header, w, h));
  px8::writeHeader(header, 10, 10);
  header[3] = 99;  // unknown version
  EXPECT_FALSE(px8::readHeader(header, w, h));
}

TEST(Gray8ImageFile, PathReplacesExtension) {
  EXPECT_EQ(px8::pathFor("/.crosspoint/epub_1/img_5_0.jpg"), "/.crosspoint/epub_1/img_5_0.px8");
  EXPECT_EQ(px8::pathFor("/a.b/img"), "/a.b/img.px8");
}

TEST(Gray8ImageFile, BwInkFollowsLuminance) {
  int black = 0, white = 0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      black += px8::bwInk(4, x, y);
      white += px8::bwInk(252, x, y);
    }
  }
  EXPECT_EQ(black, 16);
  EXPECT_EQ(white, 0);
  int mid = 0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) mid += px8::bwInk(128, x, y);
  }
  EXPECT_GT(mid, 4);  // mid gray dithers to a mix
  EXPECT_LT(mid, 12);
}

namespace {
// Reads from an in-memory "file", as the device reads from the card.
struct Bytes {
  std::vector<uint8_t> data;
  bool operator()(const size_t offset, uint8_t* out, const size_t n) const {
    if (offset + n > data.size()) return false;
    std::copy_n(data.begin() + offset, n, out);
    return true;
  }
};

// SOI, an APP0 segment, a DQT segment, then the given frame marker.
Bytes jpegWithFrame(const uint8_t sof) {
  return Bytes{{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x04, 'J', 'F', 0xFF, 0xDB, 0x00, 0x03, 0x00, 0xFF, sof, 0x00, 0x02}};
}
}  // namespace

TEST(Gray8ImageFile, JpegFrameFindsTheFrameMarker) {
  EXPECT_EQ(px8::jpegFrame(jpegWithFrame(0xC0)), px8::JpegFrame::Baseline);
  EXPECT_EQ(px8::jpegFrame(jpegWithFrame(0xC1)), px8::JpegFrame::Baseline);
  EXPECT_EQ(px8::jpegFrame(jpegWithFrame(0xC2)), px8::JpegFrame::Progressive);
  EXPECT_EQ(px8::jpegFrame(jpegWithFrame(0xC3)), px8::JpegFrame::Unknown);  // lossless
}

TEST(Gray8ImageFile, JpegFrameSkipsFillBytes) {
  const Bytes jpeg{{0xFF, 0xD8, 0xFF, 0xFF, 0xC2, 0x00, 0x02}};
  EXPECT_EQ(px8::jpegFrame(jpeg), px8::JpegFrame::Progressive);
}

TEST(Gray8ImageFile, JpegFrameRejectsOtherData) {
  EXPECT_EQ(px8::jpegFrame(Bytes{{0x89, 'P', 'N', 'G', 0, 0}}), px8::JpegFrame::Unknown);
  EXPECT_EQ(px8::jpegFrame(Bytes{{0xFF, 0xD8, 0xFF, 0xE0, 0x00}}), px8::JpegFrame::Unknown);        // truncated
  EXPECT_EQ(px8::jpegFrame(Bytes{{0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02}}), px8::JpegFrame::Unknown);  // scan first
  EXPECT_EQ(px8::jpegFrame(Bytes{{0xFF, 0xD8, 0x12, 0x34}}), px8::JpegFrame::Unknown);
}

TEST(Gray8ImageFile, LumaScaleIsTheSmallestDecodeThatCoversTheTarget) {
  EXPECT_EQ(px8::lumaScale(2000, 3000, 514, 771), 2);
  EXPECT_EQ(px8::lumaScale(4000, 6000, 500, 750), 8);
  EXPECT_EQ(px8::lumaScale(600, 800, 514, 685), 1);
  EXPECT_EQ(px8::lumaScale(1028, 1370, 514, 685), 2);  // exactly twice the target
  EXPECT_EQ(px8::lumaScale(1027, 1370, 514, 685), 2);  // ceil(1027 / 2) still covers 514
  EXPECT_EQ(px8::lumaScale(1026, 1370, 514, 685), 1);
  EXPECT_EQ(px8::lumaScale(100000, 100000, 10, 10), 8);  // 1/8 is the smallest
}

TEST(Gray8ImageFile, ResampleCopiesAtTheSameSize) {
  const uint8_t src[] = {1, 2, 3, 4, 5, 6};
  uint8_t dst[6] = {};
  px8::resample(src, 3, 2, dst, 3, 2);
  EXPECT_TRUE(std::equal(src, src + 6, dst));
}

TEST(Gray8ImageFile, ResampleAveragesBlocksWhenShrinking) {
  // 4x2 -> 2x1: each output pixel is the mean of a 2x2 block.
  const uint8_t src[] = {0, 100, 200, 200, 100, 200, 40, 40};
  uint8_t dst[2] = {};
  px8::resample(src, 4, 2, dst, 2, 1);
  EXPECT_EQ(dst[0], 100);
  EXPECT_EQ(dst[1], 120);
}

TEST(Gray8ImageFile, ResampleInterpolatesWhenGrowing) {
  const uint8_t src[] = {0, 240};
  uint8_t dst[4] = {};
  px8::resample(src, 2, 1, dst, 4, 1);
  EXPECT_EQ(dst[0], 0);
  EXPECT_EQ(dst[3], 240);
  EXPECT_LT(dst[1], dst[2]);
  EXPECT_GT(dst[1], 0);
  EXPECT_LT(dst[2], 240);
}
