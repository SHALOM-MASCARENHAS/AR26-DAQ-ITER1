// Host stubs: just enough Arduino / FreeRTOS / ESP-IDF to compile the display UI on Linux.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <cstdarg>
#include <deque>
#include <vector>
#include <algorithm>
#include <string>
using std::min; using std::max;
extern uint32_t g_host_ms;
inline uint32_t millis() { return g_host_ms; }
inline uint32_t micros() { return g_host_ms * 1000u; }
inline void delay(uint32_t) {}
#define constrain(a, lo, hi) ((a) < (lo) ? (lo) : ((a) > (hi) ? (hi) : (a)))
#ifndef PI
#define PI 3.14159265358979f
#endif
#define IRAM_ATTR
#define DEG_TO_RAD 0.017453292519943295
#define RAD_TO_DEG 57.29577951308232
struct HostSerial {
  void begin(unsigned long, int = 0, int = -1, int = -1) {}
  int availableForWrite() { return 4096; }
  std::string log;
  size_t write(const uint8_t *p, size_t n) { log.append((const char *)p, n); return n; }
  size_t write(uint8_t) { return 1; }
  int available() { return 0; }
  int read() { return -1; }
  size_t readBytes(uint8_t *, size_t) { return 0; }
  void setRxBufferSize(size_t) {}
  void flush() {}
  void updateBaudRate(unsigned long) {}
  void println(const char *s = "") { (void)s; }
  void print(const char *s) { (void)s; }
  int printf(const char *, ...) { return 0; }
};
extern HostSerial Serial, Serial1;
#define SERIAL_8N1 0
struct HostESP { uint32_t getFreeHeap() { return 182000; } uint32_t getFreePsram() { return 7600000; } };
extern HostESP ESP;
// ---- FreeRTOS (single-threaded host) ----
typedef uint32_t TickType_t; typedef int BaseType_t; typedef unsigned UBaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(x) (x)
struct HostQueue { std::deque<std::vector<uint8_t>> q; size_t item; size_t cap; int count; };
typedef HostQueue *QueueHandle_t; typedef HostQueue *SemaphoreHandle_t; typedef void *TaskHandle_t;
inline QueueHandle_t xQueueCreate(size_t n, size_t sz) { auto *h = new HostQueue; h->item = sz; h->cap = n; h->count = 0; return h; }
inline BaseType_t xQueueSend(QueueHandle_t h, const void *p, TickType_t) {
  if (h->q.size() >= h->cap) return pdFALSE;
  h->q.emplace_back((const uint8_t *)p, (const uint8_t *)p + h->item); return pdTRUE; }
inline BaseType_t xQueueReceive(QueueHandle_t h, void *p, TickType_t) {
  if (h->q.empty()) return pdFALSE; memcpy(p, h->q.front().data(), h->item); h->q.pop_front(); return pdTRUE; }
inline BaseType_t xQueueReset(QueueHandle_t h) { h->q.clear(); return pdTRUE; }
inline SemaphoreHandle_t xSemaphoreCreateBinary() { auto *h = new HostQueue; h->count = 0; h->cap = 1; h->item = 0; return h; }
inline SemaphoreHandle_t xSemaphoreCreateMutex() { auto *h = new HostQueue; h->count = 1; h->cap = 1; h->item = 0; return h; }
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t) { if (h->count <= 0) return pdFALSE; h->count--; return pdTRUE; }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t h) { if (h->count >= (int)h->cap) return pdFALSE; h->count++; return pdTRUE; }
inline UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t h) { return (UBaseType_t)h->count; }
inline BaseType_t xTaskCreatePinnedToCore(void (*)(void *), const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *, int) { return pdPASS; }
inline void vTaskDelay(TickType_t) {}
inline void vTaskDelete(TaskHandle_t) {}
inline TickType_t xTaskGetTickCount() { return g_host_ms; }
inline BaseType_t xTaskDelayUntil(TickType_t *, TickType_t) { return pdTRUE; }
inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 3000; }
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
// ---- ESP-IDF ----
typedef int esp_err_t;
#define ESP_OK 0
struct esp_task_wdt_config_t { uint32_t timeout_ms; uint32_t idle_core_mask; bool trigger_panic; };
inline esp_err_t esp_task_wdt_reconfigure(const esp_task_wdt_config_t *) { return ESP_OK; }
inline esp_err_t esp_task_wdt_init(const esp_task_wdt_config_t *) { return ESP_OK; }
inline esp_err_t esp_task_wdt_add(TaskHandle_t) { return ESP_OK; }
inline esp_err_t esp_task_wdt_reset() { return ESP_OK; }
typedef enum { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
               ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO } esp_reset_reason_t;
inline esp_reset_reason_t esp_reset_reason() { return ESP_RST_POWERON; }
// ---- Preferences ----
struct Preferences {
  bool begin(const char *, bool = false) { return true; }
  uint8_t getUChar(const char *, uint8_t d) { return d; } uint16_t getUShort(const char *, uint16_t d) { return d; }
  bool getBool(const char *, bool d) { return d; }
  size_t putUChar(const char *, uint8_t) { return 1; } size_t putUShort(const char *, uint16_t) { return 2; }
  size_t putBool(const char *, bool) { return 1; }
};
// v7 additions
inline void HostSerial_dummy() {}
