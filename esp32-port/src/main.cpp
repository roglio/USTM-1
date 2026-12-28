#include <Arduino.h>
#include <string.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFiManager.h>   /* tzapu/WiFiManager — captive portal AP setup */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "ustm1_engine.h"
#include "webpage.h"

/*---------------------------------------------------------------------------
  Compile-time knobs (overridable via platformio.ini build_flags)
---------------------------------------------------------------------------*/
#ifndef USTM1_AP_NAME
#define USTM1_AP_NAME "USTM-1"
#endif
#ifndef USTM1_MDNS_NAME
#define USTM1_MDNS_NAME "grumpy"
#endif
#ifndef USTM1_HTTP_PORT
#define USTM1_HTTP_PORT 80
#endif
#ifndef USTM1_SERVER_STACK
#define USTM1_SERVER_STACK 16384   /* web server task stack (core 1) */
#endif
#ifndef USTM1_CHAT_STACK
#define USTM1_CHAT_STACK 16384     /* chat inference task stack (core 1) */
#endif

#define LINE_MAX 200
#define QUEUE_LEN 8

/*---------------------------------------------------------------------------
  Globals
---------------------------------------------------------------------------*/
WebServer server(USTM1_HTTP_PORT);
static char g_reply_buf[512];
static bool g_wifi_ready = false;
static IPAddress g_local_ip;
static TaskHandle_t g_server_task_handle = NULL;

/* UART serial chat */
static char g_line[LINE_MAX + 1];
static int  g_len = 0;
static QueueHandle_t g_chat_queue = NULL;
static TaskHandle_t  g_chat_task_handle = NULL;

/*---------------------------------------------------------------------------
  Forward declarations
---------------------------------------------------------------------------*/
static void print_prompt(void);
static void print_help(void);
static void handle_command(const char *cmd);

/*---------------------------------------------------------------------------
  chat_task: runs model inference on a dedicated stack so it never
  overflows the Arduino loopTask stack. Used by both UART serial and web.
---------------------------------------------------------------------------*/
static void chat_task(void *param) {
    char msg[LINE_MAX + 1];
    for (;;) {
        if (xQueueReceive(g_chat_queue, msg, portMAX_DELAY) == pdTRUE) {
            handle_command(msg);
        }
    }
    vTaskDelete(NULL);
}

/*---------------------------------------------------------------------------
  Web server task: runs server.handleClient() on its own stack so the HTTP
  handlers (which block during model inference) do not overflow the Arduino
  loopTask stack.
---------------------------------------------------------------------------*/
static void server_task(void *param) {
    for (;;) {
        server.handleClient();
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    vTaskDelete(NULL);
}

/*---------------------------------------------------------------------------
  Print helpers
---------------------------------------------------------------------------*/
static void print_prompt(void) {
    Serial.print(F("> "));
}

static void print_help(void) {
    Serial.println(F("Commands:"));
    Serial.println(F("  info        - show chip / model info"));
    Serial.println(F("  greedy on   - force deterministic argmax decoding"));
    Serial.println(F("  greedy off  - use temperature / top-p sampling"));
    Serial.println(F("  temp X.X    - set sampling temperature (e.g. temp 0.8)"));
    Serial.println(F("  topp X.X    - set top-p nucleus sampling (e.g. topp 0.9)"));
    Serial.println(F("  help        - show this help"));
    Serial.println(F("Anything else is sent to USTM-1 as a chat message."));
}

/*---------------------------------------------------------------------------
  HTTP handlers
---------------------------------------------------------------------------*/

/* GET / — serve the embedded chat webpage (stored in flash). */
void handle_root() {
    server.send(200, "text/html", WEBPAGE);
}

/* GET /status — JSON: ip + mDNS name for the frontend status bar. */
void handle_status() {
    char json[160];
    snprintf(json, sizeof(json),
             "{\"ip\":\"%s\",\"mdns\":\"%s\"}",
             g_local_ip.toString().c_str(), USTM1_MDNS_NAME);
    server.send(200, "application/json", json);
}

/* POST /chat — JSON body {"message":"..."} -> {"reply":"..."} */
void handle_chat() {
    if (!g_wifi_ready) {
        server.send(503, "application/json", "{\"error\":\"not ready\"}");
        return;
    }

    String body = server.arg("plain");
    if (body.length() == 0) {
        server.send(400, "application/json", "{\"error\":\"empty body\"}");
        return;
    }

    /* Extract "message" field (no ArduinoJSON dep to keep it lean). */
    char message[256] = {0};
    int keyIdx = body.indexOf("\"message\"");
    if (keyIdx >= 0) {
        int colon = body.indexOf(':', keyIdx);
        int q1 = body.indexOf('"', colon + 1);
        int q2 = body.indexOf('"', q1 + 1);
        if (q1 >= 0 && q2 > q1 && (q2 - q1 - 1) < (int)sizeof(message) - 1) {
            body.substring(q1 + 1, q2).toCharArray(message, sizeof(message));
            /* Unescape \\n and \\" minimally */
            String m(message);
            m.replace("\\n", "\n");
            m.replace("\\\"", "\"");
            m.toCharArray(message, sizeof(message));
        }
    }

    /* Trim leading/trailing whitespace. */
    {
        String m(message);
        m.trim();
        m.toCharArray(message, sizeof(message));
    }

    if (message[0] == '\0') {
        server.send(400, "application/json", "{\"error\":\"empty message\"}");
        return;
    }

    /* Generate reply via the native MXFP4 engine (blocking, ~1 tok/s). */
    int n = ustm1_chat_reply(message, g_reply_buf, sizeof(g_reply_buf));
    if (n <= 0) {
        snprintf(g_reply_buf, sizeof(g_reply_buf), "...");
    }

    /* Build JSON reply, escaping quotes/backslashes/newlines into a fixed buffer. */
    char out[1024];
    int o = 0;
    o += snprintf(out + o, sizeof(out) - o, "{\"reply\":\"");
    for (int i = 0; i < n && o < (int)sizeof(out) - 4; i++) {
        char c = g_reply_buf[i];
        switch (c) {
            case '"':  o += snprintf(out + o, sizeof(out) - o, "\\\""); break;
            case '\\': o += snprintf(out + o, sizeof(out) - o, "\\\\"); break;
            case '\n': o += snprintf(out + o, sizeof(out) - o, "\\n");  break;
            case '\r': o += snprintf(out + o, sizeof(out) - o, "\\r");  break;
            default:   out[o++] = c;                                     break;
        }
    }
    snprintf(out + o, sizeof(out) - o, "\"}");

    server.send(200, "application/json", out);
}

/*---------------------------------------------------------------------------
  handle_command: runs on chat_task (large stack). Safe to call the model.
---------------------------------------------------------------------------*/
static void handle_command(const char *cmd) {
    char copy[LINE_MAX + 1];
    strncpy(copy, cmd, LINE_MAX);
    copy[LINE_MAX] = '\0';

    /* Split into command + optional argument */
    char *arg = strchr(copy, ' ');
    if (arg) {
        *arg = '\0';
        arg += 1;
        while (*arg == ' ') arg++;  /* skip leading spaces */
    }

    if (strcmp(copy, "info") == 0 || strcmp(copy, "i") == 0) {
        ustm1_print_info();
    } else if (strcmp(copy, "greedy") == 0 || strcmp(copy, "g") == 0) {
        if (arg && strcmp(arg, "on") == 0) {
            ustm1_set_greedy(1);
            Serial.println(F("Greedy mode: ON"));
        } else if (arg && strcmp(arg, "off") == 0) {
            ustm1_set_greedy(0);
            Serial.println(F("Greedy mode: OFF"));
        } else {
            Serial.print(F("Greedy mode: "));
            Serial.println(g_greedy ? F("ON") : F("OFF"));
        }
    } else if (strcmp(copy, "temp") == 0) {
        if (arg) {
            float t = atof(arg);
            ustm1_set_temp(t);
            Serial.print(F("Temperature set to "));
            Serial.println(g_temp);
        } else {
            Serial.print(F("Temperature: "));
            Serial.println(g_temp);
        }
    } else if (strcmp(copy, "topp") == 0 || strcmp(copy, "top_p") == 0) {
        if (arg) {
            float p = atof(arg);
            ustm1_set_top_p(p);
            Serial.print(F("Top-p set to "));
            Serial.println(g_top_p);
        } else {
            Serial.print(F("Top-p: "));
            Serial.println(g_top_p);
        }
    } else if (strcmp(copy, "help") == 0 || strcmp(copy, "h") == 0 || copy[0] == '\0') {
        print_help();
    } else {
        ustm1_chat_turn(cmd);
    }

    print_prompt();
}

/*---------------------------------------------------------------------------
  setup
---------------------------------------------------------------------------*/
void setup() {
    Serial.begin(USTM1_UART_BAUD);
    while (!Serial) {
        delay(10);  /* wait for USB-Serial on native-USB boards (S3) */
    }
    delay(200);

    Serial.println(F("\r\n=== USTM-1 ESP32 Port ==="));

    /* --- WiFiManager captive portal --- */
    WiFiManager wifiManager;
    wifiManager.setConfigPortalTimeout(180); /* 3 min to configure */

    /* AP name shown while configuring: "USTM-1" */
    bool connected = wifiManager.autoConnect(USTM1_AP_NAME);

    if (!connected) {
        Serial.println(F("WiFi config timed out / failed. Retrying autoConnect..."));
        delay(3000);
        ESP.restart();
    }

    g_local_ip = WiFi.localIP();
    g_wifi_ready = true;

    Serial.print(F("WiFi connected. IP: "));
    Serial.println(g_local_ip);

    /* --- mDNS: grumpy.local --- */
    if (!MDNS.begin(USTM1_MDNS_NAME)) {
        Serial.println(F("mDNS failed to start!"));
    } else {
        Serial.print(F("mDNS responder started: "));
        Serial.print(USTM1_MDNS_NAME);
        Serial.println(F(".local"));
        MDNS.addService("http", "tcp", USTM1_HTTP_PORT);
    }

    /* --- HTTP routes --- */
    server.on("/", handle_root);
    server.on("/status", handle_status);
    server.on("/chat", HTTP_POST, handle_chat);
    server.begin();
    Serial.print(F("HTTP server on port "));
    Serial.println(USTM1_HTTP_PORT);

    /* --- Run the web server loop on a dedicated task (core 1). --- */
    xTaskCreatePinnedToCore(
        server_task,
        "webServer",
        USTM1_SERVER_STACK,
        NULL,
        1,              /* priority */
        &g_server_task_handle,
        1               /* core 1 */
    );

    /* --- Create chat task with a large stack (avoids loopTask overflow). --- */
    g_chat_queue = xQueueCreate(QUEUE_LEN, LINE_MAX + 1);
    xTaskCreatePinnedToCore(
        chat_task,
        "chatTask",
        USTM1_CHAT_STACK,
        NULL,
        2,              /* priority (above loopTask) */
        &g_chat_task_handle,
        1               /* core 1 */
    );

    /* --- Init the MXFP4 engine --- */
    ustm1_init();
    Serial.println(F("USTM-1 engine ready. Chat at http://grumpy.local"));
    Serial.println(F("Type a message and press Enter. Commands: info, greedy, help"));
    print_prompt();
}

/*---------------------------------------------------------------------------
  loop: reads serial and enqueues complete lines for the chat task.
---------------------------------------------------------------------------*/
void loop() {
    while (Serial.available()) {
        int c = Serial.read();
        if (c < 0) continue;

        /* Enter / Return -> submit line */
        if (c == '\r' || c == '\n') {
            Serial.println();
            if (g_len > 0) {
                g_line[g_len] = '\0';
                /* Non-blocking enqueue; drop if queue full (shouldn't happen). */
                xQueueSend(g_chat_queue, g_line, 0);
                g_len = 0;
            }
            print_prompt();
            continue;
        }

        /* Backspace / Delete */
        if (c == '\b' || c == 0x7F) {
            if (g_len > 0) {
                g_len--;
                Serial.write(c);
            }
            continue;
        }

        /* Ignore other control chars */
        if (c < 0x20) continue;

        /* Store + echo */
        if (g_len < LINE_MAX) {
            g_line[g_len++] = (char)c;
            Serial.write(c);
        }
    }
    vTaskDelay(pdMS_TO_TICKS(2));
}
