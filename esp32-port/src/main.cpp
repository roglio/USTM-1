#include <Arduino.h>
#include <string.h>
#include "ustm1_engine.h"

#define LINE_MAX 200

static char g_line[LINE_MAX + 1];
static int  g_len = 0;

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
}

void setup() {
    Serial.begin(USTM1_UART_BAUD);
    while (!Serial) {
        delay(10);  /* wait for USB-Serial on native-USB boards (S3) */
    }
    delay(200);

    Serial.println(F("\r\nUSTM-1 starting..."));
    ustm1_init();
    ustm1_print_info();
    Serial.println(F("Type a message and press Enter. Commands: info, greedy, help"));
    print_prompt();
}

void loop() {
    while (Serial.available()) {
        int c = Serial.read();
        if (c < 0) continue;

        /* Enter / Return -> submit line */
        if (c == '\r' || c == '\n') {
            Serial.println();
            if (g_len > 0) {
                g_line[g_len] = '\0';
                handle_command(g_line);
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
}
