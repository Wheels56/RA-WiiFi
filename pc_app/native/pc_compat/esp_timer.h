/* PC stand-in for ESP-IDF's esp_timer.h: the wii-ra-adapter fork of rcheevos times its
 * frame work with esp_timer_get_time() (microseconds). */
#ifndef WIIRA_ESP_TIMER_H
#define WIIRA_ESP_TIMER_H
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
static int64_t esp_timer_get_time(void)
{
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return (int64_t)(c.QuadPart * 1000000 / f.QuadPart);
}
#endif
#endif
