#include <gtest/gtest.h>

#include "lib/GfxRenderer/TextLook.h"

using textLook::Darkness;
using textLook::Weight;

TEST(TextLook, WeightPicksBwInkSamples) {
  EXPECT_EQ(textLook::bwLevels(Weight::Thin), 0x08);     // black only
  EXPECT_EQ(textLook::bwLevels(Weight::Regular), 0x0c);  // black and dark gray
  EXPECT_EQ(textLook::bwLevels(Weight::Bold), 0x0e);     // every non-white sample
  EXPECT_EQ(textLook::bwLevels(static_cast<Weight>(9)), 0x0c);
}

TEST(TextLook, DarknessPicksEdgeGrays) {
  const auto soft = textLook::grayLevels(Darkness::Soft);
  const auto medium = textLook::grayLevels(Darkness::Medium);
  const auto dark = textLook::grayLevels(Darkness::Dark);
  EXPECT_EQ(medium.dark, 50);
  EXPECT_EQ(medium.light, 150);
  EXPECT_GT(soft.dark, medium.dark);
  EXPECT_GT(medium.dark, dark.dark);
  EXPECT_GT(soft.light, dark.light);
  EXPECT_EQ(textLook::grayLevels(static_cast<Darkness>(9)).dark, medium.dark);
}
