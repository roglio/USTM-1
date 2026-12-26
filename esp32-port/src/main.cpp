#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFiManager.h>   /* tzapu/WiFiManager — captive portal AP setup */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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
#define USTM1_SERVER_STACK 16384   /* dedicated task stack for the web server */
#endif

/*---------------------------------------------------------------------------
  Globals
---------------------------------------------------------------------------*/
WebServer server(USTM1_HTTP_PORT);
static char g_reply_buf[512];
static bool g_wifi_ready = false;
static IPAddress g_local_ip;
static TaskHandle_t g_server_task_handle = NULL;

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
  Captive-portal custom content shown during Wi-Fi configuration.
  Advertises the mDNS name users should connect to after setup.
---------------------------------------------------------------------------*/
const char PORTAL_HTML[] PROGMEM = R"rawliteral(
<style>
  body{font-family:sans-serif;background:#fff0f5;color:#4a0e2e;padding:20px;}
  h1{color:#c2185b;}
  .box{background:#fff;border:1px solid #f8bbd0;border-radius:12px;padding:20px;max-width:420px;margin:auto;}
  .mdns{background:#fce4ec;border:1px solid #f48fb1;border-radius:8px;padding:12px;margin-top:16px;text-align:center;}
  .mdns b{color:#ad1457;}
  a{color:#e91e63;text-decoration:underline;}
  .note{font-size:0.85rem;color:#8d4e73;margin-top:10px;}
</style>
<h1>USTM-1 Setup</h1>
<div class="box">
  <p>Connect this ESP32 to your Wi-Fi so you can chat with USTM-1 over the web.</p>
  <div class="mdns">
    <b>After setup, open:</b><br>
    <a href="http://grumpy.local">http://grumpy.local</a><br>
    <span class="note">(mDNS name: grumpy.local)</span>
  </div>
  <p class="note">If the link doesn't resolve, find the ESP32's IP in your router's DHCP list.</p>
</div>
)rawliteral";

/*---------------------------------------------------------------------------
  Web server task: runs server.handleClient() + MDNS.update() on its own
  stack so the HTTP handlers (which block during model inference) do not
  overflow the Arduino loopTask stack.
---------------------------------------------------------------------------*/
static void server_task(void *param) {
    for (;;) {
        server.handleClient();
        MDNS.update();
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    vTaskDelete(NULL);
}

/*---------------------------------------------------------------------------
  setup
---------------------------------------------------------------------------*/
void setup() {
    Serial.begin(115200);
    delay(200);

    Serial.println(F("\r\n=== USTM-1 ESP32 Web Chat ==="));

    /* --- WiFiManager captive portal --- */
    WiFiManager wifiManager;
    wifiManager.setConfigPortalTimeout(180); /* 3 min to configure */
    wifiManager.setConfigPortalContent(PORTAL_HTML);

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

    /* --- Run the server loop on a dedicated task with a large stack. --- */
    xTaskCreatePinnedToCore(
        server_task,
        "webServer",
        USTM1_SERVER_STACK,
        NULL,
        1,              /* priority */
        &g_server_task_handle,
        1               /* core 1 */
    );

    /* --- Init the MXFP4 engine --- */
    ustm1_init();
    Serial.println(F("USTM-1 engine ready. Chat at http://grumpy.local"));
}

/*---------------------------------------------------------------------------
  Arduino loop — nothing to do; the server task handles everything.
---------------------------------------------------------------------------*/
void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
