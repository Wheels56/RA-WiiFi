/* PC stand-in for FreeRTOS, used by the wii-ra-adapter fork of rcheevos to evaluate
 * achievements on both ESP32 cores. Creating the semaphores fails here, so rc_client
 * takes its single-threaded path (rc_par_init returns 0). */
#ifndef WIIRA_FREERTOS_H
#define WIIRA_FREERTOS_H
typedef void* SemaphoreHandle_t;
typedef void* TaskHandle_t;
typedef int BaseType_t;
#define pdPASS 1
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xFFFFFFFFu
#define xSemaphoreCreateBinary() ((SemaphoreHandle_t)0)
#define xSemaphoreTake(s, t) ((void)(s), (void)(t), pdFALSE)
#define xSemaphoreGive(s) ((void)(s), pdFALSE)
#define vSemaphoreDelete(s) ((void)(s))
#define xTaskCreatePinnedToCore(fn, name, stack, arg, prio, handle, core) (0)
#endif
