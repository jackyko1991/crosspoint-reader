#pragma once

// Persistent text log: every LOG_* line (INF and above; DBG too when built
// with SD_LOG_DEBUG=1) is copied into a RAM buffer by the logging sink, and
// the main loop appends the buffer to /.crosspoint/logs/log.txt in batches.
// log.txt is rotated to log.1.txt once it grows past ~512 KB.
namespace SdLog {

// Call every loop iteration from the main loop (the only place that touches
// the SD card); `enabled` is the user setting. Cheap unless a flush is due.
void tick(bool enabled);

// Append pending lines to the SD card now (before sleep / power-off).
void flush();

}  // namespace SdLog
