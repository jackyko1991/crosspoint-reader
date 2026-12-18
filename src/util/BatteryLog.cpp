#include "BatteryLog.h"

#if FREEINK_DEVICE_LILYGO
#include <Arduino.h>
#include <BatteryMonitor.h>
#include <HalStorage.h>
#include <Logging.h>
#include <esp_attr.h>
#include <esp_sleep.h>
#include <sys/time.h>

#ifndef BATTERY_LOG_INTERVAL_MS
#define BATTERY_LOG_INTERVAL_MS 60000UL
#endif
#ifndef BATTERY_LOG_FLUSH_SAMPLES
#define BATTERY_LOG_FLUSH_SAMPLES 30
#endif

namespace BatteryLog {
namespace {

constexpr int kCapacity = 720;  // 12 h at one sample per minute (~10 KB)
constexpr const char* kPath = kCsvPath;

Sample* ring = nullptr;
int head = 0;     // next write slot
int count = 0;    // valid samples in the ring
int unsaved = 0;  // newest samples not yet appended to the SD card
unsigned long lastSampleMs = 0;
uint8_t periodFlags = 0xFF;  // AND of FLAG_* seen this period (sticky "all period")
bool activityThisPeriod = false;
uint32_t currentBoot = 0;

void writeRow(Print& out, const Sample& s) {
  out.printf("%lu,%lu,%u,%d,%d,%u,%u,%u\n", static_cast<unsigned long>(currentBoot),
             static_cast<unsigned long>(s.uptimeS), s.millivolts, s.currentMa, s.avgCurrentMa, s.remainingMah,
             s.percent, s.flags);
}

void takeSample(uint8_t flags) {
  if (!ring) {
    ring = static_cast<Sample*>(malloc(sizeof(Sample) * kCapacity));
    if (!ring) return;
    currentBoot = esp_random();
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

uint32_t bootId() { return currentBoot; }

void forEachUnsaved(void (*fn)(const Sample&, void*), void* ctx) {
  if (!ring) return;
  for (int i = unsaved; i > 0; --i) fn(ring[(head - i + kCapacity) % kCapacity], ctx);
}

namespace {
struct SleepMark {
  uint32_t magic;
  int64_t timeS;
  uint16_t remainingMah;
  uint16_t millivolts;
  uint8_t percent;
  uint8_t usb;
};
constexpr uint32_t kSleepMagic = 0x51EE9D17;
RTC_NOINIT_ATTR SleepMark sleepMark;

int64_t wallSeconds() {
  timeval tv{};
  gettimeofday(&tv, nullptr);  // RTC-backed: keeps counting through deep sleep
  return tv.tv_sec;
}
}  // namespace

void markDeepSleep(const bool usb) {
  static const BatteryMonitor battery;
  BatteryMonitor::GaugeSample g;
  sleepMark.magic = 0;
  if (!battery.readGaugeSample(g)) return;
  sleepMark =
      SleepMark{kSleepMagic, wallSeconds(), g.remainingMah, g.millivolts, g.percentage, static_cast<uint8_t>(usb)};
}

void reportDeepSleep(const bool usb) {
  if (sleepMark.magic != kSleepMagic) return;
  sleepMark.magic = 0;
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED) return;  // not a deep-sleep wake
  static const BatteryMonitor battery;
  BatteryMonitor::GaugeSample g;
  if (!battery.readGaugeSample(g)) return;
  const int64_t slept = wallSeconds() - sleepMark.timeS;
  if (slept <= 0) return;
  const int drop = static_cast<int>(sleepMark.remainingMah) - static_cast<int>(g.remainingMah);
  const float avgMa = drop * 3600.0f / static_cast<float>(slept);
  const bool usbSeen = sleepMark.usb || usb;
  LOG_INF("BATLOG", "Deep sleep %.2f h: %u -> %u mAh (%d mAh), %u -> %u mV, avg %.2f mA%s", slept / 3600.0f,
          sleepMark.remainingMah, g.remainingMah, drop, sleepMark.millivolts, g.millivolts, avgMa,
          usbSeen ? " (USB attached: not a battery figure)" : "");
  constexpr const char* kSleepPath = "/.crosspoint/sleep.csv";
  const bool isNew = !Storage.exists(kSleepPath);
  HalFile f = Storage.open(kSleepPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!f) return;
  if (isNew) f.print("slept_s,remain_before,remain_after,mV_before,mV_after,avg_mA,usb\n");
  f.printf("%lld,%u,%u,%u,%u,%.2f,%d\n", static_cast<long long>(slept), sleepMark.remainingMah, g.remainingMah,
           sleepMark.millivolts, g.millivolts, avgMa, usbSeen ? 1 : 0);
  f.close();
}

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

#else  // Other boards: no history, no RAM ring.

namespace BatteryLog {
uint32_t bootId() { return 0; }
void forEachUnsaved(void (*)(const Sample&, void*), void*) {}
void tick(uint8_t) {}
void noteActivity() {}
void flush() {}
void markDeepSleep(bool) {}
void reportDeepSleep(bool) {}
void dump(Print&) {}
}  // namespace BatteryLog

#endif  // FREEINK_DEVICE_LILYGO
