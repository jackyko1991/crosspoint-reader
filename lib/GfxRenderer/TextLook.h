#pragma once

#include <cstdint>

// Text look choices for 2-bit fonts (CROSSPOINT_T5S3_RENDER): how heavy glyphs
// are in B/W, and how dark their anti-aliased edges are on a true gray page.
namespace textLook {

enum class Weight : uint8_t { Thin = 0, Regular = 1, Bold = 2 };
enum class Darkness : uint8_t { Soft = 0, Medium = 1, Dark = 2 };

// GlyphBitmap B/W level mask: bit n set paints 2-bit sample n (3 = black).
constexpr uint8_t bwLevels(const Weight weight) {
  switch (weight) {
    case Weight::Thin:
      return 0x08;
    case Weight::Bold:
      return 0x0e;
    default:
      return 0x0c;
  }
}

// Gray for dark and light glyph edges (0 black .. 255 white).
struct GrayLevels {
  uint8_t dark;
  uint8_t light;
};

constexpr GrayLevels grayLevels(const Darkness darkness) {
  switch (darkness) {
    case Darkness::Soft:
      return {85, 170};
    case Darkness::Dark:
      return {20, 120};
    default:
      return {50, 150};
  }
}

}  // namespace textLook
