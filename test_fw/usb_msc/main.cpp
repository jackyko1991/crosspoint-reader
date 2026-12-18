// USB mass-storage bench firmware for the LilyGo T5S3 (SD over SPI).
//
// Isolates "SD card as a USB drive" from the reader: no display, no reader
// tasks, no power management. Settings can be changed at runtime over the
// USB serial port so one flash covers many combinations:
//
//   CFG spi=<MHz> cpu=<MHz> cache=<KB> lunfix=<0|1>   then
//   START   (card shown to the host)    STOP   (medium removed)
//   STAT    (counters)
//
// Every SCSI command other than READ10/WRITE10 is logged, with timing, so a
// stall shows which command the host was waiting on.
// Build: pio run -e t5s3_msc_test -t upload

#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>
#include <USB.h>

#include "esp32-hal-tinyusb.h"

namespace {

constexpr int kSclk = 14, kMiso = 21, kMosi = 13, kCs = 12;
constexpr uint16_t kBlock = 512;

SPIClass sdSpi(FSPI);
SdFs sd;

// ---- runtime config -------------------------------------------------------
uint32_t cfgSpiMhz = 40;
uint32_t cfgCpuMhz = 240;
uint32_t cfgCacheKb = 0;  // read-ahead window, 0 = off
bool cfgLunFix = true;    // report max LUN 0 (one disk) instead of 1

volatile bool mediaPresent = false;
volatile bool ejected = false;
uint32_t blockCount = 0;

// ---- statistics -------------------------------------------------------------
volatile uint32_t nRead = 0, nWrite = 0, nReadFail = 0, nWriteFail = 0, nCacheHit = 0, nOther = 0;
volatile uint64_t usRead = 0, usWrite = 0, bytesRead = 0, bytesWrite = 0;
volatile uint32_t maxReadUs = 0, maxWriteUs = 0;
volatile uint32_t lastCmdMs = 0;
volatile uint32_t inCallSince = 0;

// Trace of the last MSC callbacks, dumped when the link goes quiet.
struct Trace {
  uint32_t ms;
  char kind;  // R read, W write
  uint32_t lba;
  uint16_t n;
  uint32_t us;
  int32_t ret;
  uint8_t hit;
};
Trace trace[32];
volatile uint32_t traceHead = 0;
void noteTrace(char kind, uint32_t lba, uint16_t n, uint32_t us, int32_t ret, uint8_t hit) {
  const uint32_t h = traceHead;
  trace[h % 32] = {millis(), kind, lba, n, us, ret, hit};
  traceHead = h + 1;
}

// SCSI command log ring (written from the TinyUSB task, printed by loop()).
struct CmdLog {
  uint32_t ms;
  uint8_t op;
  uint8_t a, b;
};
CmdLog cmdLog[64];
volatile uint32_t cmdHead = 0;
uint32_t cmdTail = 0;

void noteCmd(uint8_t op, uint8_t a = 0, uint8_t b = 0) {
  const uint32_t h = cmdHead;
  cmdLog[h % 64] = {millis(), op, a, b};
  cmdHead = h + 1;
  lastCmdMs = millis();
}

bool sdBegin() {
  sd.end();
  sdSpi.end();
  sdSpi.begin(kSclk, kMiso, kMosi, kCs);
  if (!sd.begin(SdSpiConfig(kCs, SHARED_SPI, SD_SCK_MHZ(cfgSpiMhz), &sdSpi))) {
    Serial.printf("SD begin failed err=0x%02X\n", sd.sdErrorCode());
    return false;
  }
  blockCount = sd.card()->sectorCount();
  Serial.printf("SD ok: %lu sectors, spi %lu MHz\n", (unsigned long)blockCount, (unsigned long)cfgSpiMhz);
  return true;
}

// ---- card access: one owner at a time (TinyUSB task, read-ahead task, writer task)
SemaphoreHandle_t cardMtx = nullptr;

// ---- read-ahead (prefetch=1): two windows of cfgCacheKb each, filled by a
// background task while the host is still receiving the previous block.
struct RSlot {
  uint8_t* buf = nullptr;
  uint32_t lba = 0, n = 0, seq = 0;
  bool valid = false;
};
RSlot rslot[2];
uint32_t rCap = 0;  // sectors per slot
uint32_t rSeq = 0;
volatile uint32_t prefetchReq = UINT32_MAX;
TaskHandle_t prefetchTask = nullptr;
bool cfgPrefetch = false;

// ---- write-behind (wbehind=1): consecutive host writes are gathered into
// one of two 32 KB slots; a writer task puts a full (or idle) slot on the card.
constexpr uint32_t kWCapSectors = 64;
struct WSlot {
  uint8_t* buf = nullptr;
  uint32_t lba = 0, n = 0, seq = 0;
  volatile int state = 0;  // 0 free, 1 filling, 2 sealed, 3 writing
};
WSlot wslot[2];
uint32_t wSeq = 0;
volatile uint32_t lastAppendMs = 0;
SemaphoreHandle_t wMtx = nullptr;
SemaphoreHandle_t wSpace = nullptr;
TaskHandle_t writerTask = nullptr;
bool cfgWBehind = false;

void invalidateRead(uint32_t lba, uint32_t n) {
  for (auto& r : rslot)
    if (r.valid && lba < r.lba + r.n && lba + n > r.lba) r.valid = false;
}

bool covered(uint32_t lba) {
  for (auto& r : rslot)
    if (r.valid && lba >= r.lba && lba < r.lba + r.n) return true;
  return false;
}

void prefetchLoop(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint32_t lba = prefetchReq;
    if (lba == UINT32_MAX || lba >= blockCount || !rCap) continue;
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    if (!covered(lba)) {
      RSlot& r = (rslot[0].seq <= rslot[1].seq) ? rslot[0] : rslot[1];
      uint32_t n = rCap;
      if (lba + n > blockCount) n = blockCount - lba;
      r.valid = false;
      if (sd.card()->readSectors(lba, r.buf, n)) {
        r.lba = lba;
        r.n = n;
        r.seq = ++rSeq;
        r.valid = true;
      }
    }
    xSemaphoreGive(cardMtx);
  }
}

void requestPrefetch(uint32_t lba) {
  if (!cfgPrefetch || !prefetchTask || covered(lba)) return;
  prefetchReq = lba;
  xTaskNotifyGive(prefetchTask);
}

bool anyWritePending() {
  for (auto& w : wslot)
    if (w.state != 0) return true;
  return false;
}

void writerLoop(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
    WSlot* todo = nullptr;
    xSemaphoreTake(wMtx, portMAX_DELAY);
    for (auto& w : wslot)
      if (w.state == 1 && millis() - lastAppendMs >= 2) w.state = 2;  // host went quiet: seal
    for (auto& w : wslot)
      if (w.state == 2 && (!todo || w.seq < todo->seq)) todo = &w;
    if (todo) todo->state = 3;
    xSemaphoreGive(wMtx);
    if (!todo) continue;
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    const uint32_t t0 = micros();
    const bool ok = sd.card()->writeSectors(todo->lba, todo->buf, todo->n);
    invalidateRead(todo->lba, todo->n);  // a prefetch may have read the old data
    xSemaphoreGive(cardMtx);
    usWrite += micros() - t0;
    if (!ok) nWriteFail++;
    xSemaphoreTake(wMtx, portMAX_DELAY);
    todo->state = 0;
    xSemaphoreGive(wMtx);
    xSemaphoreGive(wSpace);
  }
}

// Wait until every buffered write is on the card.
void drainWrites() {
  if (!cfgWBehind) return;
  for (int i = 0; i < 5000; i++) {
    xSemaphoreTake(wMtx, portMAX_DELAY);
    for (auto& w : wslot)
      if (w.state == 1) w.state = 2;
    const bool pending = anyWritePending();
    xSemaphoreGive(wMtx);
    if (!pending) return;
    xTaskNotifyGive(writerTask);
    vTaskDelay(1);
  }
}

void setupCache() {
  drainWrites();
  if (!cardMtx) cardMtx = xSemaphoreCreateMutex();
  if (!wMtx) {
    wMtx = xSemaphoreCreateMutex();
    wSpace = xSemaphoreCreateCounting(8, 0);
  }
  xSemaphoreTake(cardMtx, portMAX_DELAY);
  for (auto& r : rslot) {
    free(r.buf);
    r = RSlot();
  }
  rCap = 0;
  if (cfgCacheKb) {
    bool ok = true;
    for (auto& r : rslot) {
      r.buf = static_cast<uint8_t*>(heap_caps_malloc(cfgCacheKb * 1024, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
      ok = ok && r.buf;
    }
    if (ok) rCap = cfgCacheKb * 1024 / kBlock;
  }
  for (auto& w : wslot) {
    if (!w.buf) w.buf = static_cast<uint8_t*>(heap_caps_malloc(kWCapSectors * kBlock, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w.state = 0;
  }
  xSemaphoreGive(cardMtx);
  if (!prefetchTask) xTaskCreatePinnedToCore(prefetchLoop, "prefetch", 4096, nullptr, 5, &prefetchTask, 1);
  if (!writerTask) xTaskCreatePinnedToCore(writerLoop, "writer", 4096, nullptr, 5, &writerTask, 1);
}

int32_t doRead(uint32_t lba, void* buffer, uint32_t bufsize) {
  const uint32_t ns = bufsize / kBlock;
  uint8_t* out = static_cast<uint8_t*>(buffer);
  drainWrites();  // reads must see every acknowledged write
  xSemaphoreTake(cardMtx, portMAX_DELAY);
  bool ok = false, hit = false;
  uint32_t slotEnd = 0;
  for (auto& r : rslot) {
    if (r.valid && lba >= r.lba && lba + ns <= r.lba + r.n) {
      memcpy(out, r.buf + (lba - r.lba) * kBlock, bufsize);
      r.seq = ++rSeq;
      slotEnd = r.lba + r.n;
      ok = hit = true;
      break;
    }
  }
  if (!hit) ok = sd.card()->readSectors(lba, out, ns);
  xSemaphoreGive(cardMtx);
  if (hit) nCacheHit++;
  // Keep one window ahead of the host.
  if (ok) requestPrefetch(hit ? slotEnd : lba + ns);
  return ok ? static_cast<int32_t>(bufsize) : -1;
}

int32_t doWrite(uint32_t lba, uint8_t* buffer, uint32_t ns) {
  if (!cfgWBehind) {
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    invalidateRead(lba, ns);
    const uint32_t t0 = micros();
    const bool ok = sd.card()->writeSectors(lba, buffer, ns);
    usWrite += micros() - t0;
    xSemaphoreGive(cardMtx);
    if (!ok) nWriteFail++;
    return ok ? static_cast<int32_t>(ns * kBlock) : -1;
  }
  for (;;) {
    xSemaphoreTake(wMtx, portMAX_DELAY);
    WSlot* f = nullptr;
    for (auto& w : wslot)
      if (w.state == 1) f = &w;
    if (f && f->lba + f->n == lba && f->n + ns <= kWCapSectors) {
      memcpy(f->buf + f->n * kBlock, buffer, ns * kBlock);
      f->n += ns;
      if (f->n == kWCapSectors) f->state = 2;
    } else {
      if (f) f->state = 2;
      WSlot* freeSlot = nullptr;
      for (auto& w : wslot)
        if (w.state == 0) freeSlot = &w;
      if (!freeSlot) {
        xSemaphoreGive(wMtx);
        xTaskNotifyGive(writerTask);
        xSemaphoreTake(wSpace, pdMS_TO_TICKS(50));
        continue;
      }
      freeSlot->lba = lba;
      freeSlot->n = ns;
      freeSlot->seq = ++wSeq;
      memcpy(freeSlot->buf, buffer, ns * kBlock);
      freeSlot->state = (ns == kWCapSectors) ? 2 : 1;
    }
    lastAppendMs = millis();
    xSemaphoreGive(wMtx);
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    invalidateRead(lba, ns);
    xSemaphoreGive(cardMtx);
    xTaskNotifyGive(writerTask);
    return static_cast<int32_t>(ns * kBlock);
  }
}

}  // namespace

// ---- TinyUSB MSC callbacks (replace Arduino's USBMSC) -----------------------
extern "C" uint16_t tusb_msc_load_descriptor(uint8_t* dst, uint8_t* itf) {
  uint8_t str_index = tinyusb_add_string_descriptor("T5S3 SD");
  uint8_t ep_num = tinyusb_get_free_duplex_endpoint();
  TU_VERIFY(ep_num != 0);
  uint8_t descriptor[TUD_MSC_DESC_LEN] = {
      TUD_MSC_DESCRIPTOR(*itf, str_index, ep_num, (uint8_t)(0x80 | ep_num), CFG_TUD_ENDOINT_SIZE)};
  *itf += 1;
  memcpy(dst, descriptor, TUD_MSC_DESC_LEN);
  return TUD_MSC_DESC_LEN;
}

uint8_t tud_msc_get_maxlun_cb(void) { return cfgLunFix ? 0 : 1; }

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
  noteCmd(0x12, lun);
  memcpy(vendor_id, "T5S3    ", 8);
  memcpy(product_id, "SD Card         ", 16);
  memcpy(product_rev, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
  noteCmd(0x00, lun, mediaPresent);
  if (lun != 0 || !mediaPresent) {
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);  // medium not present
    return false;
  }
  return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t* block_count, uint16_t* block_size) {
  noteCmd(0x25, lun);
  *block_count = (lun == 0 && mediaPresent) ? blockCount : 0;
  *block_size = kBlock;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
  noteCmd(0x1B, start, load_eject);
  if (!start && load_eject) {
    drainWrites();
    mediaPresent = false;
    ejected = true;
  }
  return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize) {
  if (lun != 0 || !mediaPresent || bufsize % kBlock) return -1;
  lastCmdMs = millis();
  inCallSince = millis() | 1;
  const uint32_t t0 = micros();
  const int32_t r = doRead(lba + offset / kBlock, buffer, bufsize);
  const uint32_t dt = micros() - t0;
  inCallSince = 0;
  usRead += dt;
  if (dt > maxReadUs) maxReadUs = dt;
  nRead++;
  if (r < 0) nReadFail++; else bytesRead += bufsize;
  noteTrace('R', lba + offset / kBlock, bufsize / kBlock, dt, r, 0);
  return r;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize) {
  if (lun != 0 || !mediaPresent || bufsize % kBlock) return -1;
  lastCmdMs = millis();
  inCallSince = millis() | 1;
  const uint32_t t0 = micros();
  const int32_t r = doWrite(lba + offset / kBlock, buffer, bufsize / kBlock);
  const uint32_t dt = micros() - t0;
  inCallSince = 0;
  if (dt > maxWriteUs) maxWriteUs = dt;
  nWrite++;
  if (r > 0) bytesWrite += bufsize;
  noteTrace('W', lba + offset / kBlock, bufsize / kBlock, dt, r, 0);
  return r;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void* buffer, uint16_t bufsize) {
  noteCmd(scsi_cmd[0], lun);
  nOther++;
  if (lun != 0 || !mediaPresent) {
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);
    return -1;
  }
  switch (scsi_cmd[0]) {
    case SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL:
      return 0;
    case 0x35:  // SYNCHRONIZE CACHE (10): put buffered writes on the card
      drainWrites();
      xSemaphoreTake(cardMtx, portMAX_DELAY);
      sd.card()->syncDevice();
      xSemaphoreGive(cardMtx);
      return 0;
    default:
      tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
      return -1;
  }
}

bool tud_msc_is_writable_cb(uint8_t lun) { return lun == 0; }

// -----------------------------------------------------------------------------
namespace {

void printStats() {
  Serial.printf(
      "STAT up=%lus rd=%lu (%lu KB, %lu ms, max %lu ms, hit %lu, fail %lu) wr=%lu (%lu KB, %lu ms, max %lu ms, fail "
      "%lu) other=%lu idle=%lums media=%d ejected=%d mounted=%d\n",
      (unsigned long)(millis() / 1000), (unsigned long)nRead, (unsigned long)(bytesRead >> 10),
      (unsigned long)(usRead / 1000), (unsigned long)(maxReadUs / 1000), (unsigned long)nCacheHit,
      (unsigned long)nReadFail, (unsigned long)nWrite, (unsigned long)(bytesWrite >> 10),
      (unsigned long)(usWrite / 1000), (unsigned long)(maxWriteUs / 1000), (unsigned long)nWriteFail,
      (unsigned long)nOther, (unsigned long)(millis() - lastCmdMs), mediaPresent, ejected, (int)tud_mounted());
}

void resetStats() {
  nRead = nWrite = nReadFail = nWriteFail = nCacheHit = nOther = 0;
  usRead = usWrite = bytesRead = bytesWrite = 0;
  maxReadUs = maxWriteUs = 0;
}

void handle(String line) {
  line.trim();
  if (line.startsWith("CFG")) {
    int i = 3;
    while (i < (int)line.length()) {
      while (i < (int)line.length() && line[i] == ' ') i++;
      int sp = line.indexOf(' ', i);
      if (sp < 0) sp = line.length();
      String kv = line.substring(i, sp);
      const int eq = kv.indexOf('=');
      if (eq > 0) {
        const String k = kv.substring(0, eq);
        const uint32_t v = kv.substring(eq + 1).toInt();
        if (k == "spi") cfgSpiMhz = v;
        else if (k == "cpu") cfgCpuMhz = v;
        else if (k == "cache") cfgCacheKb = v;
        else if (k == "lunfix") cfgLunFix = v != 0;
        else if (k == "prefetch") cfgPrefetch = v != 0;
        else if (k == "wbehind") cfgWBehind = v != 0;
      }
      i = sp + 1;
    }
    mediaPresent = false;
    delay(50);
    drainWrites();
    setCpuFrequencyMhz(cfgCpuMhz);
    setupCache();
    const bool ok = sdBegin();
    resetStats();
    Serial.printf("CFG done spi=%lu cpu=%lu cache=%lu lunfix=%d prefetch=%d wbehind=%d sd=%d\n",
                  (unsigned long)cfgSpiMhz, (unsigned long)getCpuFrequencyMhz(), (unsigned long)cfgCacheKb,
                  cfgLunFix, cfgPrefetch, cfgWBehind, ok);
  } else if (line == "START") {
    ejected = false;
    for (auto& r : rslot) r.valid = false;
    mediaPresent = blockCount > 0;
    Serial.printf("START media=%d\n", mediaPresent);
  } else if (line == "STOP") {
    drainWrites();
    mediaPresent = false;
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    sd.card()->syncDevice();
    xSemaphoreGive(cardMtx);
    Serial.println("STOP");
  } else if (line.startsWith("HEX ")) {
    // HEX <lba>: dump one sector (only while the host does not own the card).
    static uint8_t sec[512];
    const uint32_t lba = line.substring(4).toInt();
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    const bool ok = sd.card()->readSectors(lba, sec, 1);
    xSemaphoreGive(cardMtx);
    Serial.printf("HEX %lu ok=%d\n", (unsigned long)lba, ok);
    for (int r = 0; r < 32 && ok; r++) {
      Serial.printf("H %03X:", r * 16);
      for (int c = 0; c < 16; c++) Serial.printf(" %02X", sec[r * 16 + c]);
      Serial.println();
    }
  } else if (line.startsWith("PATCH ")) {
    // PATCH <lba> <offset> <old> <new>: one-byte read-modify-write, only if the
    // byte still holds <old> (all decimal). Card must not be shown to a host.
    if (mediaPresent) {
      Serial.println("PATCH refused: media present");
      return;
    }
    static uint8_t sec[512];
    uint32_t v[4] = {0, 0, 0, 0};
    int k = 0, pos = 6;
    while (k < 4 && pos < (int)line.length()) {
      int sp = line.indexOf(' ', pos);
      if (sp < 0) sp = line.length();
      v[k++] = line.substring(pos, sp).toInt();
      pos = sp + 1;
    }
    xSemaphoreTake(cardMtx, portMAX_DELAY);
    bool ok = k == 4 && v[1] < 512 && sd.card()->readSectors(v[0], sec, 1) && sec[v[1]] == v[2];
    if (ok) {
      sec[v[1]] = static_cast<uint8_t>(v[3]);
      ok = sd.card()->writeSectors(v[0], sec, 1) && sd.card()->syncDevice();
    }
    xSemaphoreGive(cardMtx);
    Serial.printf("PATCH %lu %lu ok=%d\n", (unsigned long)v[0], (unsigned long)v[1], ok);
  } else if (line == "STAT") {
    printStats();
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // USB (CDC + MSC) is started by the core at boot; the MSC interface is in the
  // descriptor because tusb_msc_load_descriptor is registered below before begin.
  delay(200);
  setupCache();
  sdBegin();
}

// Register the MSC interface before USB.begin() runs (static init order: this
// object's constructor runs before setup()).
struct MscRegistrar {
  MscRegistrar() { tinyusb_enable_interface(USB_INTERFACE_MSC, TUD_MSC_DESC_LEN, tusb_msc_load_descriptor); }
} mscRegistrar;

void loop() {
  static String buf;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == '\n') {
      handle(buf);
      buf = "";
    } else if (c != '\r') {
      buf += c;
    }
  }
  // Drain the SCSI command log.
  while (cmdTail != cmdHead) {
    const CmdLog& e = cmdLog[cmdTail % 64];
    Serial.printf("[%lu] SCSI 0x%02X %u %u\n", (unsigned long)e.ms, e.op, e.a, e.b);
    cmdTail++;
  }
  static uint32_t lastStat = 0;
  if (millis() - lastStat > 2000) {
    lastStat = millis();
    if (mediaPresent || ejected) printStats();
    static uint32_t dumpedAt = 0;
    if (mediaPresent && tud_mounted() && millis() - lastCmdMs > 3000 && lastCmdMs != dumpedAt && traceHead) {
      dumpedAt = lastCmdMs;
      Serial.printf("QUIET %lu ms after last command; last callbacks:\n", (unsigned long)(millis() - lastCmdMs));
      const uint32_t h = traceHead;
      for (uint32_t i = (h > 32 ? h - 32 : 0); i < h; i++) {
        const Trace& t = trace[i % 32];
        Serial.printf("  T %lu %c lba=%lu n=%u us=%lu ret=%ld\n", (unsigned long)t.ms, t.kind, (unsigned long)t.lba,
                      t.n, (unsigned long)t.us, (long)t.ret);
      }
    }
    if (inCallSince && millis() - inCallSince > 1000)
      Serial.printf("STUCK in read/write callback for %lu ms\n", (unsigned long)(millis() - inCallSince));
  }
  delay(5);
}
