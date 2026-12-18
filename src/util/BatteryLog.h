#pragma once

#include <Print.h>

#include <cstdint>

// Battery history: samples the fuel gauge once a minute into a RAM ring and
// appends the samples to /.crosspoint/battery.csv in batches, so the SD card
// is only touched every ~30 minutes (or before sleep/power-off), never woken
// just for a log line. dump() prints the in-RAM history over serial.
namespace BatteryLog {

// Per-sample state flags (CSV column "flags").
enum Flags : uint8_t {
  FLAG_USB = 1 << 0,          // external power present
  FLAG_LIGHT_SLEEP = 1 << 1,  // automatic light sleep allowed during the sample period
  FLAG_FRONTLIGHT = 1 << 2,   // front light on
  FLAG_IDLE = 1 << 3,         // no user input during the sample period
  FLAG_EXP_TICK = 1 << 4,     // slow (500 ms) idle loop tick
  FLAG_TOUCH_SLEEP = 1 << 5,  // touch controller asleep
};

// One in-RAM sample (same fields as a CSV row, minus the boot id).
struct Sample {
  uint32_t uptimeS;
  int16_t currentMa;  // negative = discharging
  int16_t avgCurrentMa;
  uint16_t millivolts;
  uint16_t remainingMah;
  uint8_t percent;
  uint8_t flags;
};

// CSV path the samples are appended to.
constexpr const char* kCsvPath = "/.crosspoint/battery.csv";

// Random id of this boot (CSV column "boot"); 0 until the first sample.
uint32_t bootId();

// Calls fn(sample, ctx) for each RAM sample not yet appended to the CSV,
// oldest first. Together with the CSV this is the complete history.
void forEachUnsaved(void (*fn)(const Sample&, void*), void* ctx);

// Call every loop iteration; cheap unless a sample or flush is due.
// `flags` describes the current state (see Flags).
void tick(uint8_t flags);

// Mark that user input happened (clears FLAG_IDLE for the current period).
void noteActivity();

// Append pending samples to the SD card now (before sleep / power-off).
void flush();

// Deep-sleep drain measurement: markDeepSleep() just before deep sleep stores the
// gauge charge and wall time in RTC memory; reportDeepSleep() on the next boot
// logs the sleep length and average current and appends a row to
// /.crosspoint/sleep.csv.
void markDeepSleep(bool usb);
void reportDeepSleep(bool usb);

// Print the RAM history as CSV.
void dump(Print& out);

}  // namespace BatteryLog
