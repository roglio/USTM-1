#ifndef USTM1_ENGINE_H
#define USTM1_ENGINE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*---------------------------------------------------------------------------
  Chip identification (set via platformio.ini build_flags)
---------------------------------------------------------------------------*/
#if defined(USTM1_CHIP_ESP32S3)
#define USTM1_CHIP_NAME "ESP32-S3"
#define USTM1_ARCH_NAME "Xtensa LX7"
#elif defined(USTM1_CHIP_ESP32C3)
#define USTM1_CHIP_NAME "ESP32-C3"
#define USTM1_ARCH_NAME "RISC-V"
#else
#define USTM1_CHIP_NAME "ESP32"
#define USTM1_ARCH_NAME "Xtensa LX6"
#endif

/* Hot-function attribute: place performance-critical code in IRAM where
   supported (ESP32 / ESP32-S3). Empty on C3 by default. */
#ifndef USTM1_HOT_ATTR
#define USTM1_HOT_ATTR
#endif

/* Max context length (compile-time overridable via -DUSTM1_MAX_SEQ=N).
   Defaults: 128 for ESP32 / ESP32-S3, 64 for ESP32-C3. */
#ifndef USTM1_MAX_SEQ
#define USTM1_MAX_SEQ 128
#endif

#ifndef USTM1_MAX_NEW
#define USTM1_MAX_NEW 48
#endif
#ifndef USTM1_UART_BAUD
#define USTM1_UART_BAUD 115200
#endif
#ifndef USTM1_TEMP
#define USTM1_TEMP 0.65f
#endif
#ifndef USTM1_TOP_P
#define USTM1_TOP_P 0.90f
#endif

/*---------------------------------------------------------------------------
  Public API
---------------------------------------------------------------------------*/
/* One-time initialisation: reset model state, seed RNG. */
void ustm1_init(void);

/* Process a single user turn: encode prompt, run model, stream reply to UART. */
void ustm1_chat_turn(const char *user_text);

/* Generate a reply into a caller-supplied buffer (for the web server).
   Returns the number of bytes written (not including NUL). */
int ustm1_chat_reply(const char *user_text, char *out_reply, int out_max);

/* Runtime decoding controls (settable via serial commands). */
extern int   g_greedy;
extern float g_temp;
extern float g_top_p;
void ustm1_set_greedy(int on);
void ustm1_set_temp(float t);
void ustm1_set_top_p(float p);

/* Print chip / model info to UART. */
void ustm1_print_info(void);

#ifdef __cplusplus
}
#endif

#endif /* USTM1_ENGINE_H */
