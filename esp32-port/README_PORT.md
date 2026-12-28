# USTM-1 → ESP32 Port (PlatformIO, UART-only)

Native MXFP4 W4A8 inference for the **Casio-trained** USTM-1 tsundere model,
ported to all ESP32 variants (plain ESP32, ESP32-S3, ESP32-C3) using the
existing zero-dependency C engine (`c_engine/`) and exported weights (`native/`).

## Prerequisites

- [PlatformIO](https://platformio.org/) (CLI or VS Code extension)
- An ESP32 board (ESP32-DevKitC, ESP32-S3-DevKitC-1, ESP32-C3-DevKitC, etc.)
- USB-to-UART cable or native USB (S3)

## One-time setup

Copy the C engine and weight arrays from the main repository into the port's
`src/` folder so PlatformIO compiles them together:

```bash
cd USTM-1
cp c_engine/calcseek_engine.{c,h} esp32-port/src/
cp native/calcseek_weights.{c,h} esp32-port/src/
```

(`calcseek_weights.c` is ~587 KB and defines the packed MXFP4 weights.)

## Build

```bash
cd USTM-1/esp32-port

# Plain ESP32
pio run -e esp32dev

# ESP32-S3 (SIMD switch enabled)
pio run -e esp32s3dev

# ESP32-C3 (RISC-V)
pio run -e esp32c3dev
```

## Upload

```bash
pio run -e esp32dev -t upload
pio run -e esp32-s3-devkitc-1 -t upload
pio run -e esp32-c3-devkitc-02 -t upload
```

## Serial monitor

```bash
pio device monitor -e esp32dev -b 115200
```

# Or for S3:
pio device monitor -e esp32-s3-devkitc-1 -b 115200

Example session:

```
> hi
USTM-1: Oh, hello. What do you want?
> you're cute
USTM-1: Shut up! I'm just bored, you know.
> info
Chip:   ESP32-S3
Arch:   Xtensa LX7
...
```

Commands: `info`, `greedy on/off`, `temp X.X`, `topp X.X`, `help`.
Anything else is treated as a chat message.

## Architecture switches

| Macro | Boards | Meaning |
|-------|--------|---------|
| `USTM1_CHIP_ESP32` | `esp32dev` | Original Xtensa LX6 |
| `USTM1_CHIP_ESP32S3` | `esp32-s3-devkitc-1` | Xtensa LX7 + `USTM1_HAVE_SIMD` hook |
| `USTM1_CHIP_ESP32C3` | `esp32-c3-devkitc-02` | RISC-V |
| `USTM1_HOT_ATTR` | all | `IRAM_ATTR` on ESP32/S3, empty on C3 |
| `USTM1_FORCE_GREEDY` | all | Add to `build_flags` to force deterministic argmax decoding |

The SIMD hook (`ustm1_dot_f32`) is currently a portable C fallback. You can
replace its body inside `#ifdef USTM1_HAVE_SIMD` with Xtensa intrinsics for
the KDA / GQA inner loops on ESP32-S3.

## Memory footprint

- Flash: ~90 KB (weights) + ~20 KB (code) — fits any ESP32
- SRAM: ~7 KB state + ~24 KB KDA recurrent state + KV cache
  (`USTM1_MAX_SEQ` × 256 B). Default 128 → ~32 KB KV. Total well under 100 KB.

## Notes

- UART runs at 115200 baud (configurable via `USTM1_UART_BAUD`).
- No RoPE in v1 config, so no trig tables needed — ideal for microcontrollers.
- `cs_sample()` uses a simple xorshift RNG seeded at reset; good enough for
  chat, not cryptographic.
- Sequence length must be a multiple of 32 internally (the engine pads).

## Built-in Web UI (this build)

The ESP32 port now serves a chat webpage directly. On first boot it starts a
WiFiManager captive portal (AP `USTM-1`) so you can enter your Wi-Fi
credentials. After connecting, the ESP32 advertises itself via mDNS as
**`grumpy.local`** and serves:

- `GET /` — the tsundere chat webpage
- `POST /chat` — JSON `{"message":"..."}` → `{"reply":"..."}`
- `GET /status` — JSON IP + mDNS name

Open `http://grumpy.local` from any device on the same network. The captive
portal itself also advertises the `grumpy.local` link during Wi-Fi setup.

The mDNS name and AP name are overridable via build flags:
  -DUSTM1_MDNS_NAME="grumpy" -DUSTM1_AP_NAME="USTM-1"

---

## Roadmap (optional)

- OLED / TFT display driver (SSD1306, ILI9341)
- LittleFS conversation history
- Bluetooth Serial
