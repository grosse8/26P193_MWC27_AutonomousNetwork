# Haptic Interface – CrowPanel Rotary Knob ↔ TouchDesigner

Firmware for the **Elecrow CrowPanel 1.28" ESP32-S3 Rotary Display** (240×240 round touch screen + knob).
The knob sends turns, presses and touches to TouchDesigner over USB serial; TouchDesigner sends back what the screen shows.

```
HapticInterface/
├─ KnobSerial/KnobSerial.ino   firmware (flash this)
├─ KnobSerial/fonts.h          TeleNeo Bold, converted (generated, don't edit)
├─ tools/otf2vlw.py            font converter
└─ TeleNeo-Bold.otf            source font (licensed)
```

## Setup (Arduino IDE)

1. **Boards Manager:** install `esp32` by Espressif, version **3.0.x**.
2. **Library Manager:** install
   - **LovyanGFX** (display + touch)
   - **Adafruit NeoPixel** (only to switch the LED ring off)
3. **Tools menu:**

   | Setting | Value |
   |---|---|
   | Board | ESP32S3 Dev Module |
   | USB CDC On Boot | Enabled |
   | PSRAM | OPI PSRAM |
   | Flash Size | 16MB |
   | Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |

4. Open `KnobSerial/KnobSerial.ino`, select the COM port, upload.
   If the upload fails: hold **BOOT**, press **RESET**, release BOOT, upload again.

## Serial protocol

USB serial, **115200 baud**, one text line per message, ending in `\n`. Format: `TYPE,value`.

### Knob → TouchDesigner

| Message | Meaning |
|---|---|
| `ENC,+1` / `ENC,-1` | knob turned, in clicks since the last message (can be `+2` etc. when turned fast) |
| `BTN,1` / `BTN,0` | knob pressed / released |
| `TCH,1,x,y` | finger down or moving; x, y in px `0–239`, origin top-left |
| `TCH,0,x,y` | finger lifted (last position) |
| `HB` | heartbeat, once per second |

### TouchDesigner → Knob

| Message | Shows |
|---|---|
| `TXT,Kapitel 1` | text line at the top (empty at start; `TXT,` clears it) |
| `VAL,42` | big value in the center, exactly as sent (`0.75`, `12 dB`, …) |
| `NAV,1-3` | chapter dots at the bottom: 3 dots, 1st filled (max 7; `NAV,0-0` hides them) |

Max 64 bytes per line (umlauts count as 2). Fits roughly: top text ~9 characters, value ~5.

The knob only **shows** what TD sends. TD keeps the state: it receives `ENC`/`BTN`, updates its values and sends `VAL`/`TXT`/`NAV` back.

## TouchDesigner

- **Serial DAT:** port = the knob's COM port, baud 115200, one row per line, callbacks on.
- Parse with `kind, _, val = message.strip().partition(',')` (works for `HB` too, which has no comma).
- Send with `op('serial1').send('VAL,42', terminator='\n')`.
- Touch as UV: `u = x / 239`, `v = 1 - y / 239`.
- **Replugging:** the Serial DAT keeps a dead connection after the knob is unplugged. Reopen it (Active off → on) when no `HB` arrives for ~3 s, then resend the last `TXT`/`VAL`/`NAV`; the knob restarts with an empty screen.

## Changing the look

- **Colors:** `BG_COLOR`, `TEXT_COLOR` at the top of the sketch (now black / `#E20074`).
- **Font or size:** regenerate `fonts.h`, then adjust the `*_TOP / *_H / *_BASE` values in the sketch so the lines don't overlap:
  ```
  python tools/otf2vlw.py TeleNeo-Bold.otf KnobSerial/fonts.h font_value:85 font_subline:43
  ```
  (`font_value` = big number, `font_subline` = top text; needs Python + Pillow.)
- **Dots:** `NAV_Y`, `NAV_R`, `NAV_GAP` in the sketch.

## Hardware notes

| Part | Pins |
|---|---|
| Display GC9A01 (SPI) | SCLK 10, MOSI 11, DC 3, CS 9, RST 14, backlight 46 |
| Touch CST816D (I2C 0x15) | SDA 6, SCL 7, RST 13 (INT 5 unused) |
| Encoder | A 45, B 42, press 41 |
| LED ring WS2812 ×5 / power LED | 48 / 40 (both switched off at boot) |
| Power rails | GPIO 1 and 2 held HIGH (required by the display) |

**If something is off on a new board:**
- one click sends `ENC,+2` or nothing → change `EDGES_PER_DETENT` (try 2)
- `BTN` reversed → remove the `!` in front of `digitalRead(ENC_SW)`
- touch rotated/mirrored → `t.offset_rotation` (1–7); no touches at all → `t.pin_int = 5`
- power LED stays lit → `POWER_LIGHT_OFF = LOW`

Docs: [Elecrow wiki](https://www.elecrow.com/wiki/CrowPanel_1.28inch-HMI_ESP32_Rotary_Display.html) ·
[Elecrow GitHub](https://github.com/Elecrow-RD/CrowPanel-1.28inch-HMI-ESP32-Rotary-Display-240-240-IPS-Round-Touch-Knob-Screen)
