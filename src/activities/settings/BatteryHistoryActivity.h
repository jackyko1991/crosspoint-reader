#pragma once

#include <cstdint>

#include "activities/Activity.h"

// Battery history viewer: a battery-% graph built from the tail of
// /.crosspoint/battery.csv plus the not-yet-flushed RAM samples of
// BatteryLog, and a few drain statistics below it. Up/Down (NavPrevious /
// NavNext) or the on-screen range buttons switch between 12 h and 48 h.
class BatteryHistoryActivity final : public Activity {
 public:
  explicit BatteryHistoryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("BatteryHistory", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

  // One parsed sample on a synthetic, monotonic time axis (seconds). Boots are
  // laid out back to back since deep-sleep gaps are not recorded.
  struct Point {
    uint32_t t;
    int16_t currentMa;
    uint16_t remainingMah;
    uint16_t millivolts;
    uint8_t percent;
    uint8_t flags;  // BatteryLog::Flags, plus kBootStart
  };
  static constexpr uint8_t kBootStart = 0x80;  // first sample of a boot (not the first overall)

  // Parser state, public so the C-style BatteryLog callback can reach it.
  void addPoint(uint32_t boot, uint32_t uptimeS, uint16_t mV, int16_t mA, uint16_t remain, uint8_t pct,
                uint8_t flags);

 private:
  Point* points = nullptr;  // ring buffer of kMaxPoints
  int pointCount = 0;
  int pointHead = 0;  // next write slot
  uint32_t lastBoot = 0;
  uint32_t lastUptime = 0;
  uint32_t lastT = 0;

  bool rangeLong = false;  // false = 12 h, true = 48 h

  // Live gauge readout (falls back to the newest sample).
  bool haveNow = false;
  uint8_t nowPct = 0;
  uint16_t nowMv = 0;
  int16_t nowMa = 0;
  uint16_t nowRemain = 0;

  // Last line of sleep.csv, if present.
  bool haveSleep = false;
  uint32_t sleepSeconds = 0;
  int sleepAvgMa = 0;

  const Point& pointAt(int i) const;  // 0 = oldest
  void loadCsvTail();
  void loadSleepCsv();
  void toggleRange();

  struct Layout;
  Layout layout() const;
};
