#include "BatteryHistoryActivity.h"

#include <BatteryMonitor.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BatteryLog.h"

namespace {

constexpr uint32_t kHour = 3600;
constexpr uint32_t kMaxFileMinutes = 48 * 60;           // rows read from the CSV tail at most
constexpr int kMaxPoints = kMaxFileMinutes + 720 + 64;  // + full RAM ring + slack
constexpr size_t kAvgRowBytes = 46;                     // generous CSV row estimate for the tail seek
constexpr const char* kSleepPath = "/.crosspoint/sleep.csv";

// Parses up to `maxFields` comma-separated integers. Returns the field count.
int parseFields(const char* line, long* out, int maxFields) {
  int n = 0;
  const char* p = line;
  while (n < maxFields) {
    char* end = nullptr;
    // strtoll so that 32-bit unsigned boot ids survive on a 32-bit long.
    const long long v = strtoll(p, &end, 10);
    if (end == p) break;
    out[n++] = static_cast<long>(v);
    if (*end != ',') break;
    p = end + 1;
  }
  return n;
}

void formatDuration(char* buf, size_t len, uint32_t seconds) {
  const uint32_t minutes = seconds / 60;
  if (minutes >= 48 * 60) {
    snprintf(buf, len, "%lud %luh", static_cast<unsigned long>(minutes / 1440),
             static_cast<unsigned long>((minutes % 1440) / 60));
  } else {
    snprintf(buf, len, "%luh %02lum", static_cast<unsigned long>(minutes / 60), static_cast<unsigned long>(minutes % 60));
  }
}

bool inRect(int x, int y, const Rect& r) { return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height; }

}  // namespace

struct BatteryHistoryActivity::Layout {
  Rect range12;
  Rect range48;
  Rect graph;  // plot area (inside the axes)
  int usbBarY;
  Rect exitBtn;
  int statsY;
};

BatteryHistoryActivity::Layout BatteryHistoryActivity::layout() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  Layout l;
  const int top = metrics.topPadding + metrics.headerHeight + 10;
  l.range12 = Rect{w - 20 - 2 * 90 - 10, top, 90, 40};
  l.range48 = Rect{w - 20 - 90, top, 90, 40};
  const int graphTop = top + 40 + 20;
  const int graphLeft = 56;
  const int graphH = std::min(380, h * 2 / 5);
  l.graph = Rect{graphLeft, graphTop, w - graphLeft - 20, graphH};
  l.usbBarY = graphTop + graphH + 4;
  l.statsY = l.usbBarY + 8 + 50;
  l.exitBtn = Rect{20, h - 20 - 56, 150, 56};
  return l;
}

const BatteryHistoryActivity::Point& BatteryHistoryActivity::pointAt(const int i) const {
  return points[(pointHead - pointCount + i + kMaxPoints) % kMaxPoints];
}

void BatteryHistoryActivity::addPoint(const uint32_t boot, const uint32_t uptimeS, const uint16_t mV, const int16_t mA,
                                      const uint16_t remain, const uint8_t pct, const uint8_t flags) {
  if (!points) return;
  uint8_t f = flags & 0x7F;
  uint32_t t = 0;
  if (pointCount > 0) {
    if (boot != lastBoot || uptimeS < lastUptime) {
      // New boot: the uptime clock restarted. Place it one sample after the
      // previous boot's last sample.
      t = lastT + 60;
      f |= kBootStart;
    } else {
      // Same boot: real elapsed time, clamped so a stalled clock can't
      // squeeze or stretch the axis absurdly.
      t = lastT + std::clamp<uint32_t>(uptimeS - lastUptime, 1, kHour);
    }
  }
  Point& p = points[pointHead];
  p.t = t;
  p.currentMa = mA;
  p.remainingMah = remain;
  p.millivolts = mV;
  p.percent = pct;
  p.flags = f;
  pointHead = (pointHead + 1) % kMaxPoints;
  if (pointCount < kMaxPoints) pointCount++;
  lastBoot = boot;
  lastUptime = uptimeS;
  lastT = t;
}

void BatteryHistoryActivity::loadCsvTail() {
  if (!Storage.ready() || !Storage.exists(BatteryLog::kCsvPath)) return;
  HalFile file;
  if (!Storage.openFileForRead("BATV", BatteryLog::kCsvPath, file)) return;

  const size_t size = file.size();
  const size_t window = kMaxFileMinutes * kAvgRowBytes;
  bool skipPartial = false;
  if (size > window) {
    file.seek(size - window);
    skipPartial = true;  // landed mid-row; drop up to the first newline
  }

  char chunk[512];
  char line[96];
  size_t lineLen = 0;
  bool overflow = false;
  long fields[8];
  int n;
  while ((n = file.read(chunk, sizeof(chunk))) > 0) {
    for (int i = 0; i < n; ++i) {
      const char c = chunk[i];
      if (c != '\n') {
        if (lineLen < sizeof(line) - 1) {
          line[lineLen++] = c;
        } else {
          overflow = true;
        }
        continue;
      }
      line[lineLen] = '\0';
      const bool usable = !skipPartial && !overflow && lineLen > 0 && line[0] >= '0' && line[0] <= '9';
      skipPartial = false;
      overflow = false;
      lineLen = 0;
      if (!usable) continue;  // header, partial or garbage row
      if (parseFields(line, fields, 8) != 8) continue;
      addPoint(static_cast<uint32_t>(fields[0]), static_cast<uint32_t>(fields[1]), static_cast<uint16_t>(fields[2]),
               static_cast<int16_t>(fields[3]), static_cast<uint16_t>(fields[5]), static_cast<uint8_t>(fields[6]),
               static_cast<uint8_t>(fields[7]));
    }
  }
  file.close();
}

void BatteryHistoryActivity::loadSleepCsv() {
  if (!Storage.ready() || !Storage.exists(kSleepPath)) return;
  HalFile file;
  if (!Storage.openFileForRead("BATV", kSleepPath, file)) return;
  const size_t size = file.size();
  char buf[160];
  const size_t start = size > sizeof(buf) - 1 ? size - (sizeof(buf) - 1) : 0;
  file.seek(start);
  const int n = file.read(buf, sizeof(buf) - 1);
  file.close();
  if (n <= 0) return;
  buf[n] = '\0';
  // Find the last complete row: strip trailing newlines, then back up to the previous one.
  int end = n;
  while (end > 0 && (buf[end - 1] == '\n' || buf[end - 1] == '\r')) buf[--end] = '\0';
  int begin = end;
  while (begin > 0 && buf[begin - 1] != '\n') --begin;
  if (begin == 0 && start > 0) return;  // row longer than the buffer: ignore
  const char* row = buf + begin;
  if (*row < '0' || *row > '9') return;  // header only
  // slept_s,remain_before,remain_after,mV_before,mV_after,avg_mA,usb
  long fields[7];
  if (parseFields(row, fields, 7) < 6) return;
  haveSleep = true;
  sleepSeconds = static_cast<uint32_t>(fields[0]);
  sleepAvgMa = static_cast<int>(fields[5]);
}

void BatteryHistoryActivity::onEnter() {
  Activity::onEnter();
  points = static_cast<Point*>(heap_caps_malloc(sizeof(Point) * kMaxPoints, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!points) points = static_cast<Point*>(malloc(sizeof(Point) * kMaxPoints));
  pointCount = 0;
  pointHead = 0;

  // Make sure everything this boot has sampled is either in the file or in
  // the unsaved part of the RAM ring; then read file tail + unsaved samples.
  loadCsvTail();
  BatteryLog::forEachUnsaved(
      [](const BatteryLog::Sample& s, void* ctx) {
        static_cast<BatteryHistoryActivity*>(ctx)->addPoint(BatteryLog::bootId(), s.uptimeS, s.millivolts,
                                                            s.currentMa, s.remainingMah, s.percent, s.flags);
      },
      this);
  loadSleepCsv();

  static const BatteryMonitor battery;
  BatteryMonitor::GaugeSample g;
  if (battery.readGaugeSample(g) && g.millivolts > 0) {
    haveNow = true;
    nowPct = g.percentage;
    nowMv = g.millivolts;
    nowMa = g.currentMa;
    nowRemain = g.remainingMah;
  } else if (pointCount > 0) {
    const Point& p = pointAt(pointCount - 1);
    haveNow = true;
    nowPct = p.percent;
    nowMv = p.millivolts;
    nowMa = p.currentMa;
    nowRemain = p.remainingMah;
  }
  LOG_DBG("BATV", "Loaded %d battery samples", pointCount);
  requestUpdate();
}

void BatteryHistoryActivity::onExit() {
  Activity::onExit();
  free(points);
  points = nullptr;
  pointCount = 0;
}

void BatteryHistoryActivity::toggleRange() {
  rangeLong = !rangeLong;
  requestUpdate();
}

void BatteryHistoryActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::NavPrevious) ||
      mappedInput.wasReleased(MappedInputManager::Button::NavNext)) {
    toggleRange();
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const Layout l = layout();
    if (inRect(tx, ty, l.exitBtn)) {
      finish();
    } else if (inRect(tx, ty, l.range12)) {
      if (rangeLong) toggleRange();
    } else if (inRect(tx, ty, l.range48)) {
      if (!rangeLong) toggleRange();
    }
  }
}

void BatteryHistoryActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const Layout l = layout();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_BATTERY_HISTORY));

  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int uiH = renderer.getLineHeight(UI_10_FONT_ID);
  char buf[96];

  // Range selector: the active one is drawn inverted.
  auto drawRangeBtn = [&](const Rect& r, const char* label, bool active) {
    if (active) {
      renderer.fillRect(r.x, r.y, r.width, r.height);
    } else {
      renderer.drawRect(r.x, r.y, r.width, r.height);
    }
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, label);
    renderer.drawText(UI_10_FONT_ID, r.x + (r.width - tw) / 2, r.y + (r.height - uiH) / 2, label, !active);
  };
  drawRangeBtn(l.range12, "12 h", !rangeLong);
  drawRangeBtn(l.range48, "48 h", rangeLong);

  const Rect& g = l.graph;

  // Axes, horizontal grid at 25 % steps with labels.
  renderer.drawRect(g.x, g.y, g.width, g.height);
  for (int pct = 0; pct <= 100; pct += 25) {
    const int y = g.y + g.height - 1 - (g.height - 1) * pct / 100;
    if (pct != 0 && pct != 100) {
      for (int x = g.x; x < g.x + g.width; x += 6) renderer.drawPixel(x, y);
    }
    snprintf(buf, sizeof(buf), "%d%%", pct);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, buf);
    renderer.drawText(SMALL_FONT_ID, g.x - 6 - tw, y - smallH / 2, buf);
  }

  const uint32_t range = (rangeLong ? 48 : 12) * kHour;
  // X tick labels: -range ... now, every quarter.
  for (int q = 0; q <= 4; ++q) {
    const int x = g.x + (g.width - 1) * q / 4;
    if (q == 4) {
      snprintf(buf, sizeof(buf), "%s", tr(STR_BATT_NOW));
    } else {
      snprintf(buf, sizeof(buf), "-%luh", static_cast<unsigned long>(range / kHour * (4 - q) / 4));
    }
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, buf);
    const int tx = std::clamp(x - tw / 2, 0, pageWidth - tw);
    renderer.drawText(SMALL_FONT_ID, tx, l.usbBarY + 10, buf);
    renderer.drawLine(x, g.y + g.height, x, g.y + g.height + 3);
  }

  if (pointCount == 0 || !points) {
    renderer.drawCenteredText(UI_10_FONT_ID, g.y + g.height / 2 - uiH / 2, tr(STR_BATT_NO_DATA));
  } else {
    const uint32_t tEnd = pointAt(pointCount - 1).t;
    const uint32_t tStart = tEnd > range ? tEnd - range : 0;
    auto xOf = [&](uint32_t t) {
      const uint32_t rel = t > tStart ? t - tStart : 0;
      return g.x + static_cast<int>(static_cast<uint64_t>(rel) * (g.width - 1) / range);
    };
    auto yOf = [&](int pct) {
      pct = std::clamp(pct, 0, 100);
      return g.y + g.height - 1 - (g.height - 1) * pct / 100;
    };

    // First index inside the window.
    int first = 0;
    while (first < pointCount && pointAt(first).t < tStart) ++first;

    // Pass 1: USB bar under the graph and dotted boot boundaries.
    for (int i = first; i < pointCount; ++i) {
      const Point& p = pointAt(i);
      if (p.flags & BatteryLog::FLAG_USB) {
        const int x1 = xOf(p.t >= 60 ? p.t - 60 : 0);
        const int x2 = xOf(p.t);
        renderer.fillRect(std::max(g.x, x1), l.usbBarY, std::max(1, x2 - x1 + 1), 6);
      }
      if ((p.flags & kBootStart) && i > first) {
        const int x = xOf(p.t);
        for (int y = g.y; y < g.y + g.height; y += 4) renderer.fillRect(x, y, 1, 2);
      }
    }

    // Pass 2: the % line, decimated to one point per pixel column (the
    // column's last sample), so at most g.width segments are drawn.
    int prevX = -1, prevY = -1;
    int colX = -1, colY = -1;
    for (int i = first; i <= pointCount; ++i) {
      int x = -1, y = -1;
      if (i < pointCount) {
        const Point& p = pointAt(i);
        x = xOf(p.t);
        y = yOf(p.percent);
        if (x == colX) {
          colY = y;
          continue;
        }
      }
      if (colX >= 0) {
        if (prevX >= 0) {
          renderer.drawLine(prevX, prevY, colX, colY, 2, true);
        } else {
          renderer.fillRect(colX - 1, colY - 1, 3, 3);
        }
        prevX = colX;
        prevY = colY;
      }
      colX = x;
      colY = y;
    }

    // Statistics over the last 24 h.
    const uint32_t statStart = tEnd > 24 * kHour ? tEnd - 24 * kHour : 0;
    int32_t idleSum = 0, activeSum = 0;
    int idleN = 0, activeN = 0;
    for (int i = 0; i < pointCount; ++i) {
      const Point& p = pointAt(i);
      if (p.t < statStart || (p.flags & BatteryLog::FLAG_USB)) continue;
      if (p.flags & BatteryLog::FLAG_IDLE) {
        idleSum += -p.currentMa;
        idleN++;
      } else {
        activeSum += -p.currentMa;
        activeN++;
      }
    }

    int y = l.statsY;
    const int lineStep = uiH + 12;
    auto row = [&](const char* label, const char* value) {
      renderer.drawText(UI_10_FONT_ID, 20, y, label);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, value, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, pageWidth - 20 - vw, y, value, true, EpdFontFamily::BOLD);
      y += lineStep;
    };

    if (haveNow) {
      snprintf(buf, sizeof(buf), "%u%%  %u mV  %d mA", nowPct, nowMv, nowMa);
      row(tr(STR_BATT_NOW), buf);
    }
    float idleMa = 0;
    if (idleN > 0) {
      idleMa = static_cast<float>(idleSum) / idleN;
      snprintf(buf, sizeof(buf), "%.1f mA  (%d min)", idleMa, idleN);
    } else {
      snprintf(buf, sizeof(buf), "-");
    }
    row(tr(STR_BATT_IDLE_DRAIN), buf);
    if (idleN > 0 && idleMa > 0.05f && nowRemain > 0) {
      formatDuration(buf, sizeof(buf), static_cast<uint32_t>(nowRemain / idleMa * 3600.0f));
    } else {
      snprintf(buf, sizeof(buf), "-");
    }
    row(tr(STR_BATT_IDLE_LEFT), buf);
    if (activeN > 0) {
      snprintf(buf, sizeof(buf), "%.1f mA  (%d min)", static_cast<float>(activeSum) / activeN, activeN);
    } else {
      snprintf(buf, sizeof(buf), "-");
    }
    row(tr(STR_BATT_ACTIVE_DRAIN), buf);
    if (haveSleep) {
      char dur[24];
      formatDuration(dur, sizeof(dur), sleepSeconds);
      snprintf(buf, sizeof(buf), "%s, %d mA", dur, std::abs(sleepAvgMa));
      row(tr(STR_BATT_LAST_SLEEP), buf);
    }
  }

  // Legend just above the exit button.
  renderer.drawText(SMALL_FONT_ID, 20, l.exitBtn.y - smallH - 16, tr(STR_BATT_LEGEND));

  // On-screen exit button (the T5S3 has no front buttons).
  renderer.drawRect(l.exitBtn.x, l.exitBtn.y, l.exitBtn.width, l.exitBtn.height, 2, true);
  UITheme::drawCenteredText(renderer, l.exitBtn, UI_12_FONT_ID,
                            l.exitBtn.y + (l.exitBtn.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                            tr(STR_EXIT));

  renderer.displayBuffer();
}
