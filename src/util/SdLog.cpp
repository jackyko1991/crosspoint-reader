#include "SdLog.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>

#include <cstring>

#ifndef SD_LOG_DEBUG
#define SD_LOG_DEBUG 0
#endif

namespace SdLog {
namespace {

constexpr size_t kBufSize = 16 * 1024;             // per buffer; two are used (double buffering)
constexpr size_t kFlushAt = kBufSize * 3 / 4;      // flush when the active buffer is 3/4 full
constexpr size_t kMaxFileSize = 512 * 1024;        // rotate log.txt -> log.1.txt past this
constexpr unsigned long kFlushIntervalMs = 60000;  // max age of pending data
constexpr unsigned long kErrorFlushMs = 2000;      // flush delay after an ERR line
constexpr const char* kDir = "/.crosspoint/logs";
constexpr const char* kPath = "/.crosspoint/logs/log.txt";
constexpr const char* kOldPath = "/.crosspoint/logs/log.1.txt";

// Everything below `mux` is shared with the sink, which may run on any task.
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
char* bufs[2] = {nullptr, nullptr};
char* active = nullptr;  // buffer the sink appends to
size_t used = 0;
uint32_t dropped = 0;
bool errorPending = false;
bool flushing = false;
volatile bool enabled = false;

// Main-loop only.
unsigned long lastFlushMs = 0;
bool lastFlushFailed = false;
bool dirReady = false;

void sink(const char* level, const char* line) {
  if (!enabled) return;
#if !SD_LOG_DEBUG
  if (level[0] == 'D') return;
#endif
  const size_t len = strlen(line);
  portENTER_CRITICAL_SAFE(&mux);
  if (enabled && active) {
    if (used + len <= kBufSize) {
      memcpy(active + used, line, len);
      used += len;
    } else {
      dropped++;
    }
    if (level[0] == 'E') errorPending = true;
  }
  portEXIT_CRITICAL_SAFE(&mux);
}

bool writeOut(const char* data, size_t n, uint32_t lost) {
  if (!Storage.ready()) return false;
  if (!dirReady) dirReady = Storage.ensureDirectoryExists(kDir);
  HalFile f = Storage.open(kPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!f.isOpen()) {
    dirReady = false;  // the folder may have been deleted: recreate next time
    return false;
  }
  if (f.fileSize() > kMaxFileSize) {
    f.close();
    Storage.remove(kOldPath);
    Storage.rename(kPath, kOldPath);
    f = Storage.open(kPath, O_WRONLY | O_CREAT | O_APPEND);
    if (!f.isOpen()) return false;
  }
  bool ok = f.write(data, n) == n;
  if (lost) {
    f.printf("[%lu] [ERR] [SDLOG] dropped %lu lines (buffer full)\n", millis(), static_cast<unsigned long>(lost));
  }
  ok = f.close() && ok;
  return ok;
}

void setEnabled(bool on) {
  if (on) {
    for (auto& b : bufs) {
      if (!b) b = static_cast<char*>(heap_caps_malloc(kBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (!b) b = static_cast<char*>(malloc(kBufSize));
    }
    if (!bufs[0] || !bufs[1]) return;
    portENTER_CRITICAL(&mux);
    active = bufs[0];
    used = 0;
    dropped = 0;
    errorPending = false;
    enabled = true;
    portEXIT_CRITICAL(&mux);
    lastFlushMs = millis();
    lastFlushFailed = false;
    setLogSink(sink);
    LOG_INF("SDLOG", "SD card log started");
  } else {
    flush();
    portENTER_CRITICAL(&mux);
    enabled = false;
    active = nullptr;
    used = 0;
    portEXIT_CRITICAL(&mux);
    // Buffers stay allocated: a flush on another task may still be writing one.
  }
}

}  // namespace

void flush() {
  // Swap buffers under the lock so logging continues while we write.
  char* out = nullptr;
  size_t n = 0;
  uint32_t lost = 0;
  portENTER_CRITICAL(&mux);
  if (active && !flushing && (used > 0 || dropped > 0)) {
    out = active;
    n = used;
    lost = dropped;
    active = (active == bufs[0]) ? bufs[1] : bufs[0];
    used = 0;
    dropped = 0;
    errorPending = false;
    flushing = true;
  }
  portEXIT_CRITICAL(&mux);
  if (!out) return;
  lastFlushMs = millis();
  lastFlushFailed = !writeOut(out, n, lost);
  portENTER_CRITICAL(&mux);
  flushing = false;
  portEXIT_CRITICAL(&mux);
}

void tick(bool wantEnabled) {
  if (wantEnabled != enabled) setEnabled(wantEnabled);
  if (!enabled) return;

  portENTER_CRITICAL(&mux);
  const size_t n = used;
  const bool pending = used > 0 || dropped > 0;
  const bool err = errorPending;
  portEXIT_CRITICAL(&mux);
  if (!pending) return;

  const unsigned long since = millis() - lastFlushMs;
  // After a failed write (no card, card error) don't retry more than once a
  // minute, so SD errors logged by the write itself can't cause a flush storm.
  if (lastFlushFailed && since < kFlushIntervalMs) return;
  if (n >= kFlushAt || since >= kFlushIntervalMs || (err && since >= kErrorFlushMs)) flush();
}

}  // namespace SdLog
