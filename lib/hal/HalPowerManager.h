#pragma once

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <InputManager.h>
#include <Logging.h>
#include <freertos/semphr.h>
#include <sdkconfig.h>
#if CONFIG_PM_ENABLE
#include <esp_pm.h>
#endif

#include <atomic>

#include <cassert>

#include "HalGPIO.h"

class HalPowerManager;
extern HalPowerManager powerManager;  // Singleton

class HalPowerManager {
  int normalFreq = 0;  // MHz
  bool isLowPower = false;

  mutable int _batteryCachedPercent = 0;         // Last read battery percentage (0-100)
  mutable unsigned long _batteryLastPollMs = 0;  // Timestamp of last battery read in milliseconds

  enum LockMode { None, NormalSpeed };
  LockMode currentLockMode = None;
  SemaphoreHandle_t modeMutex = nullptr;  // Protect access to currentLockMode

#if CONFIG_PM_ENABLE
  // With ESP-IDF power management the CPU clock and light sleep are governed
  // by PM locks instead of setCpuFrequencyMhz(): holding cpuMaxLock_ keeps the
  // CPU at full speed, holding noSleepLock_ keeps the chip out of automatic
  // light sleep. Both are held except while idle.
  esp_pm_lock_handle_t cpuMaxLock_ = nullptr;
  esp_pm_lock_handle_t noSleepLock_ = nullptr;
  std::atomic<bool> cpuMaxHeld_{false};
  std::atomic<bool> noSleepHeld_{false};
  bool pmConfigured_ = false;
#endif

 public:
#if BOARD_HAS_PSRAM
  static constexpr int LOW_POWER_FREQ = 80;  // MHz
#else
  static constexpr int LOW_POWER_FREQ = 10;  // MHz
#endif
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;  // ms
  static constexpr unsigned long BATTERY_POLL_MS = 1500;       // ms

  void begin();

  // Control CPU frequency for power saving
  void setPowerSaving(bool enabled);

  // Allow automatic light sleep between loop iterations (needs CONFIG_PM_ENABLE
  // and tickless idle). Refused while a Lock is held or Wi-Fi is on. Callers
  // must also keep it off while USB serial or a PWM front light is in use:
  // both stop in light sleep. Returns the state now in effect.
  bool setLightSleepAllowed(bool allowed);
  bool lightSleepAllowed() const;

  // Setup wake up GPIO and enter deep sleep
  // Should be called inside main loop() to handle the currentLockMode
  // wakeOnHeldButton: arm the wake without waiting for the power button's
  // release, so a press that is still down wakes the device straight back up
  // through the normal power-button wake path.
  void startDeepSleep(HalGPIO& gpio, bool wakeOnHeldButton = false) const;

#if FREEINK_DEVICE_PICCO
  // While USB powers the device, light-sleep instead of deep sleep (deep sleep
  // cannot observe the charger), calling onStatus whenever the charging state
  // or percentage changes. Returns true when the power button ended the hold,
  // false when USB went away or was never present.
  bool holdWhileUsbPowered(HalGPIO& gpio, void (*onStatus)(bool charging, uint16_t percent)) const;
#endif

  // Get battery percentage (range 0-100)
  uint16_t getBatteryPercentage() const;

  // Disconnects the battery from the system rail via the charger IC (see
  // BatteryMonitor::requestShutdown()) — an actual power-off, not deep sleep.
  // Only the physical power button (wired to the charger's hardware wake
  // pin) or plugging in USB brings the board back; nothing here does.
  // Returns false on boards without a BQ25896 charger, or while USB is connected.
  bool requestShutdown() const;
  // One fresh reading. False when the battery cannot be read, which
  // getBatteryPercentage() reports as its last value or 0.
  bool readBatteryPercentage(uint16_t& percent) const;

  // RAII helper class to manage power saving locks
  // Usage: create an instance of Lock in a scope to disable power saving, for example when running a task that needs
  // full performance. When the Lock instance is destroyed (goes out of scope), power saving will be re-enabled.
  class Lock {
    friend class HalPowerManager;
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();

    // Non-copyable and non-movable
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    Lock(Lock&&) = delete;
    Lock& operator=(Lock&&) = delete;
  };
};
