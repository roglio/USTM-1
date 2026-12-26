#include <Arduino.h>
#include "ustm1_engine.h"

/*---------------------------------------------------------------------------
  Pull in the zero-dependency pure-C engine + exported weights.
  Expect calcseek_engine.{c,h} and calcseek_weights.{c,h} in the include path
  (see platformio.ini build_flags -I../c_engine -I../native, or copied to src/).
---------------------------------------------------------------------------*/
extern "C" {
#include "calcseek_engine.h"
#include "calcseek_weights.h"
}

/*---------------------------------------------------------------------------
  Special-token IDs (match tokenizer/tokenizer_summary.json)
---------------------------------------------------------------------------*/
#ifndef CS_TOK_PAD
#define CS_TOK_PAD  0
#endif
#ifndef CS_TOK_BOS
#define CS_TOK_BOS  1
#endif
#ifndef CS_TOK_EOS
#define CS_TOK_EOS  2
#endif
#ifndef CS_TOK_USER
#define CS_TOK_USER 3
#endif
#ifndef CS_TOK_A
#define CS_TOK_A    4
#endif
#ifndef CS_TOK_S
#define CS_TOK_S    5
#endif

/*---------------------------------------------------------------------------
  Static model state (allocated in BSS, no malloc after init)
---------------------------------------------------------------------------*/
static CalcSeekState   g_state;
static float           g_kda_s[6 * CS_N_Q_HEADS * CS_D_HEAD * CS_D_HEAD];
static uint32_t        g_gqa_kv[2 * USTM1_MAX_SEQ * CS_N_KV_HEADS * CS_D_HEAD];

int   g_greedy   = 0;   /* 0 = sampling, 1 = greedy */
float g_temp     = USTM1_TEMP;
float g_top_p    = USTM1_TOP_P;

void ustm1_set_greedy(int on) { g_greedy = on ? 1 : 0; }
void ustm1_set_temp(float t)    { g_temp = t > 0.0f ? t : 0.05f; }
void ustm1_set_top_p(float p)   { g_top_p = p > 0.0f && p <= 1.0f ? p : 1.0f; }

/*---------------------------------------------------------------------------
  Chip-specific hot helpers (currently no-op; SIMD dot-product hooks can be
  added inside #ifdef USTM1_HAVE_SIMD blocks below).
---------------------------------------------------------------------------*/
#if defined(USTM1_HAVE_SIMD)
/* Example hook: ESP32-S3 could accelerate the KDA / GQA matmul inner loops
   using Xtensa SIMD intrinsics here. The pure-C fallback is used otherwise. */
USTM1_HOT_ATTR static float ustm1_dot_f32(const float *a, const float *b, int n) {
    float acc = 0.0f;
    for (int i = 0; i < n; i++) acc += a[i] * b[i];
    return acc;
}
#else
USTM1_HOT_ATTR static float ustm1_dot_f32(const float *a, const float *b, int n) {
    float acc = 0.0f;
    for (int i = 0; i < n; i++) acc += a[i] * b[i];
    return acc;
}
#endif

/*---------------------------------------------------------------------------
  Encode + feed prompt tokens into the model.
---------------------------------------------------------------------------*/
static void ustm1_feed_text(const char *text) {
    int ids[256];
    int n = cs_bpe_encode(text, ids, 256);
    if (n < 0) n = 0;
    if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
        cs_step(&g_state, ids[i]);
    }
}

/*---------------------------------------------------------------------------
  Initialise engine once at boot.
---------------------------------------------------------------------------*/
void ustm1_init(void) {
    cs_init(&g_state, g_kda_s, g_gqa_kv, USTM1_MAX_SEQ, 42u);
    cs_reset(&g_state, 42u);
}

/*---------------------------------------------------------------------------
  Single chat turn: encode user message, generate reply, stream over UART.
---------------------------------------------------------------------------*/
void ustm1_chat_turn(const char *user_text) {
    /* Reset conversational state for a clean turn (keeps UART demo simple). */
    cs_reset(&g_state, 42u);

    /* Prompt framing: <|u|> <user> <|e|> */
    int ids[256 + 4];
    int n = 0;
    ids[n++] = CS_TOK_USER;
    n += cs_bpe_encode(user_text, ids + n, 256);
    if (n < 1) n = 1;  /* at least the user token */
    ids[n++] = CS_TOK_EOS;
    if (n > 256) n = 256;

    for (int i = 0; i < n; i++) {
        cs_step(&g_state, ids[i]);
    }

    /* Stream reply */
    Serial.print(F("USTM-1: "));
    for (int step = 0; step < USTM1_MAX_NEW; step++) {
        int nxt;
#if defined(USTM1_FORCE_GREEDY) || (g_greedy == 1)
        nxt = cs_argmax(&g_state);
#else
        nxt = cs_sample(&g_state, NULL, 0, g_temp, g_top_p, 0.0f);
#endif

        /* Stop on special tokens (EOS, user-turn, assistant-turn, pad) */
        if (nxt == CS_TOK_EOS || nxt == CS_TOK_USER || nxt == CS_TOK_A || nxt == CS_TOK_S || nxt == CS_TOK_PAD) {
            break;
        }

        char tok[16];
        int tl = cs_tok_str(nxt, tok, sizeof(tok));
        if (tl > 0) {
            Serial.write(reinterpret_cast<const uint8_t *>(tok), tl);
        }
        cs_step(&g_state, nxt);
    }
    Serial.println();
}

/*---------------------------------------------------------------------------
  Generate a reply into a caller-supplied buffer (for the web server).
  Returns bytes written (excluding NUL).
---------------------------------------------------------------------------*/
int ustm1_chat_reply(const char *user_text, char *out_reply, int out_max) {
    cs_reset(&g_state, 42u);

    int ids[256 + 4];
    int n = 0;
    ids[n++] = CS_TOK_USER;
    n += cs_bpe_encode(user_text, ids + n, 256);
    if (n < 1) n = 1;
    ids[n++] = CS_TOK_EOS;
    if (n > 256) n = 256;

    for (int i = 0; i < n; i++) {
        cs_step(&g_state, ids[i]);
    }

    int written = 0;
    for (int step = 0; step < USTM1_MAX_NEW; step++) {
        int nxt;
#if defined(USTM1_FORCE_GREEDY) || (g_greedy == 1)
        nxt = cs_argmax(&g_state);
#else
        nxt = cs_sample(&g_state, NULL, 0, g_temp, g_top_p, 0.0f);
#endif

        /* Stop on special tokens (EOS, user-turn, assistant-turn, pad) */
        if (nxt == CS_TOK_EOS || nxt == CS_TOK_USER || nxt == CS_TOK_A || nxt == CS_TOK_S || nxt == CS_TOK_PAD) {
            break;
        }

        char tok[16];
        int tl = cs_tok_str(nxt, tok, sizeof(tok));
        if (tl > 0 && written + tl < out_max - 1) {
            memcpy(out_reply + written, tok, tl);
            written += tl;
        }
        cs_step(&g_state, nxt);
    }
    out_reply[written] = '\0';
    return written;
}

/*---------------------------------------------------------------------------
  Print chip / model identification.
---------------------------------------------------------------------------*/
void ustm1_print_info(void) {
    Serial.println(F("\r\n=== USTM-1 ESP32 Port ==="));
    Serial.print(F("Chip:   "));
    Serial.println(USTM1_CHIP_NAME);
    Serial.print(F("Arch:   "));
    Serial.println(USTM1_ARCH_NAME);
    Serial.print(F("Model:  155,472 params, native MXFP4 W4A8, block-32"));
    Serial.println();
    Serial.print(F("SRAM state: core"));
    Serial.print(sizeof(g_state));
    Serial.print(F(" B + kda_s "));
    Serial.print(sizeof(g_kda_s));
    Serial.print(F(" B + kv "));
    Serial.print(sizeof(g_gqa_kv));
    Serial.println(F(" B"));
    Serial.println();
}
