#include <gtest/gtest.h>

#include <cstdint>

#include "util/T5S3SettingsMigration.h"

namespace m = t5s3migration;
using L = m::LegacyShortClick;

namespace {
uint8_t v(L legacy) { return static_cast<uint8_t>(legacy); }
}  // namespace

// Settings files from the fork store these numbers: they must never move.
TEST(T5S3SettingsMigration, LegacyNumberingIsFixed) {
  EXPECT_EQ(v(L::Ignore), 0);
  EXPECT_EQ(v(L::Sleep), 1);
  EXPECT_EQ(v(L::PageUp), 2);
  EXPECT_EQ(v(L::PageTurn), 3);
  EXPECT_EQ(v(L::ForceRefresh), 4);
  EXPECT_EQ(v(L::Footnotes), 5);
  EXPECT_EQ(v(L::FrontLight), 6);
  EXPECT_EQ(v(L::Count), 7);
}

TEST(T5S3SettingsMigration, PowerKeyKeepsEveryAction) {
  EXPECT_EQ(m::powerAction(v(L::Ignore)), m::power::IGNORE);
  EXPECT_EQ(m::powerAction(v(L::Sleep)), m::power::SLEEP);
  EXPECT_EQ(m::powerAction(v(L::PageUp)), m::power::PAGE_UP);
  EXPECT_EQ(m::powerAction(v(L::PageTurn)), m::power::PAGE_TURN);
  EXPECT_EQ(m::powerAction(v(L::ForceRefresh)), m::power::FORCE_REFRESH);
  EXPECT_EQ(m::powerAction(v(L::Footnotes)), m::power::FOOTNOTES);
  EXPECT_EQ(m::powerAction(v(L::FrontLight)), m::power::FRONTLIGHT);
}

TEST(T5S3SettingsMigration, PowerKeyOutOfRangeIsIgnore) {
  EXPECT_EQ(m::powerAction(v(L::Count)), m::power::IGNORE);
  EXPECT_EQ(m::powerAction(255), m::power::IGNORE);
}

TEST(T5S3SettingsMigration, HomeKeyMapsToNearestHomeAction) {
  // The home key had no "ignore", "sleep" or "page up" of its own: those fell
  // back to going home, which is also the new default.
  EXPECT_EQ(m::homeTapAction(v(L::Ignore)), HomeButtonAction::Home);
  EXPECT_EQ(m::homeTapAction(v(L::Sleep)), HomeButtonAction::Home);
  EXPECT_EQ(m::homeTapAction(v(L::PageUp)), HomeButtonAction::Home);
  EXPECT_EQ(m::homeTapAction(v(L::PageTurn)), HomeButtonAction::NextPage);
  EXPECT_EQ(m::homeTapAction(v(L::ForceRefresh)), HomeButtonAction::Refresh);
  EXPECT_EQ(m::homeTapAction(v(L::Footnotes)), HomeButtonAction::Footnotes);
  EXPECT_EQ(m::homeTapAction(v(L::FrontLight)), HomeButtonAction::ToggleFrontlight);
}

TEST(T5S3SettingsMigration, HomeKeyOutOfRangeIsHome) {
  EXPECT_EQ(m::homeTapAction(v(L::Count)), HomeButtonAction::Home);
  EXPECT_EQ(m::homeTapAction(200), HomeButtonAction::Home);
}
