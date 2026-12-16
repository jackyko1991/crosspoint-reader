#include "BatteryLog.h"

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <HalStorage.h>
#include <Logging.h>

#ifndef BATTERY_LOG_INTERVAL_MS
#define BATTERY_LOG_INTERVAL_MS 60000UL
#endif
#ifndef BATTERY_LOG_FLUSH_SAMPLES
#define BATTERY_LOG_FLUSH_SAMPLES 30
#endif

namespace BatteryLog {
namespace {

struct Sample {
  uint32_t uptimeS;
  int16_t currentMa;
  int16_t avgCurrentMa;
  uint16_t millivolts;
  uint16_t remainingMah;
  uint8_t percent;
  uint8_t flags;
};

constexpr int kCapacity = 720;  // 12 h at one sample per minute (~10 KB)
constexpr const char* kPath = "/.crosspoint/battery.csv";

Sample* ring = nullptr;
int head = 0;      // next write slot
int count = 0;     // valid samples in the ring
int unsaved = 0;   // newest samples not yet appended to the SD card
unsigned long lastSampleMs = 0;
uint8_t periodFlags = 0xFF;  // AND of FLAG_* seen this period (sticky "all period")
bool activityThisPeriod = false;
uint32_t bootId = 0;

void writeRow(Print& out, const Sample& s) {
  out.printf("%lu,%lu,%u,%d,%d,%u,%u,%u\n", static_cast<unsigned long>(bootId), static_cast<unsigned long>(s.uptimeS),
             s.millivolts, s.currentMa, s.avgCurrentMa, s.remainingMah, s.percent, s.flags);
}

void takeSample(uint8_t flags) {
  if (!ring) {
    ring = static_cast<Sample*>(malloc(sizeof(Sample) * kCapacity));
    if (!ring) return;
    bootId = esp_random();
  }
  static const BatteryMonitor battery;
  BatteryMonitor::GaugeSample g;
  if (!battery.readGaugeSample(g)) return;
  Sample& s = ring[head];
  s.uptimeS = millis() / 1000;
  s.currentMa = g.currentMa;
  s.avgCurrentMa = g.averageCurrentMa;
  s.millivolts = g.millivolts;
  s.remainingMah = g.remainingMah;
  s.percent = g.percentage;
  s.flags = flags;
  head = (head + 1) % kCapacity;
  if (count < kCapacity) count++;
  if (unsaved < kCapacity) unsaved++;
}

}  // namespace

void noteActivity() { activityThisPeriod = true; }

void tick(uint8_t flags) {
  // Light sleep / front light / USB count for the period only if they held
  // throughout it; idle means no input at all during the period.
  if (periodFlags == 0xFF) periodFlags = flags | FLAG_IDLE;
  periodFlags &= (flags | FLAG_IDLE);

  const unsigned long now = millis();
  if (lastSampleMs != 0 && now - lastSampleMs < BATTERY_LOG_INTERVAL_MS) return;
  lastSampleMs = now;

  uint8_t f = periodFlags;
  if (activityThisPeriod) f &= ~FLAG_IDLE;
  takeSample(f);
  periodFlags = 0xFF;
  activityThisPeriod = false;

  if (unsaved >= BATTERY_LOG_FLUSH_SAMPLES) flush();
}

void flush() {
  if (!ring || unsaved == 0 || !Storage.ready()) return;
  const bool isNew = !Storage.exists(kPath);
  HalFile f = Storage.open(kPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!f.isOpen()) {
    LOG_ERR("BATLOG", "Cannot open %s", kPath);
    return;
  }
  if (isNew) f.print("boot,uptime_s,mV,mA,avg_mA,remain_mAh,pct,flags\n");
  for (int i = unsaved; i > 0; --i) {
    writeRow(f, ring[(head - i + kCapacity) % kCapacity]);
  }
  f.close();
  LOG_DBG("BATLOG", "Appended %d samples", unsaved);
  unsaved = 0;
}

void dump(Print& out) {
  out.print("[BATLOG] boot,uptime_s,mV,mA,avg_mA,remain_mAh,pct,flags\n");
  if (!ring) return;
  for (int i = count; i > 0; --i) {
    out.print("[BATLOG] ");
    writeRow(out, ring[(head - i + kCapacity) % kCapacity]);
  }
}

}  // namespace BatteryLog
