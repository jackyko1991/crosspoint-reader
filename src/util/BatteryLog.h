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
};

// Call every loop iteration; cheap unless a sample or flush is due.
// `flags` describes the current state (see Flags).
void tick(uint8_t flags);

// Mark that user input happened (clears FLAG_IDLE for the current period).
void noteActivity();

// Append pending samples to the SD card now (before sleep / power-off).
void flush();

// Print the RAM history as CSV.
void dump(Print& out);

}  // namespace BatteryLog
