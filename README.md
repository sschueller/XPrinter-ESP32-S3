# XPrinter ESP32-S3

ESP32-S3 replacement for the FSC-BT826F BLE module in XPrinter thermal label printers. Emulates the BLE module's AT command protocol over UART while adding a WiFi web interface for wireless label printing.

![PCB](pcb/20260628_153847.jpg)

![Web UI](pcb/web-ui.png)

## Hardware

### Pinout

| Function | GPIO | Notes |
|---|---|---|
| Printer TX (ESP → Printer) | 4 | UART1 data to printer mainboard |
| Printer RX (Printer → ESP) | 5 | UART1 data from printer mainboard |
| Printer RTS | 6 | Defined but **unused** |
| Printer CTS | 7 | Defined but **unused** |
| OLED SDA | 9 | I2C data |
| OLED SCL | 8 | I2C clock |
| Boot Button | 0 | GPIO0 on ESP32-S3 DevKit C-1 |

### Peripherals

- **Display:** SSD1306 128×32 monochrome OLED (I2C address 0x3D)
- **UART:** HardwareSerial1, 115200 baud, 8N1

## Default WiFi Password

The ESP32 starts in AP mode for initial setup:

- **SSID:** `XPrinter-Setup`
- **Password:** `12345678`

Connect to this network, then open a browser to configure your WiFi credentials. Credentials are stored in NVRAM and persist across reboots. Hold the boot button for 20 seconds to factory-reset WiFi settings.

## Features

### Working

- **BLE AT command emulation** — responds to `AT`, `AT+BDADDR`, `AT+BDVER`, `AT+BDNAME`, `AT+BDPIN`, `AT+SETUART`, `AT+RESET`, `AT+MINFO`
- **Transparent data passthrough** — enters raw binary mode when printer sends `AT+BDPIN=<pin>`, forwarding all data to the printer UART
- **Boot garbage emulation** — sends the 32-byte startup sequence the printer firmware expects from the FSC-BT826F module
- **WiFi AP mode** for initial configuration
- **WiFi STA mode** — connects to user-configured network
- **NVRAM credential storage** via ESP32 Preferences API
- **Web server** (AsyncWebServer on port 80):
  - `/` — web label printing interface (served from LittleFS)
  - `POST /config` — save WiFi credentials
  - `GET /status` — JSON device status
  - `GET /logs` — web log buffer
  - `POST /log` — client-side log messages
  - `POST /print` — receives binary print data, forwards to printer
- **OLED status display** with QR code, IP address, printer status, and firmware version
- **Web-based label printing** — PDF upload, preview, dithering, and TSPL/ESC-POS command generation
- **Paper presets** — Custom, 20×10mm, 30×40mm, 100×150mm
- **Calibration pattern** generation
- **Dark/light theme** (persisted in localStorage)
- **Automatic HTTP transport** — browser connects to ESP32 `/print` endpoint without manual pairing

### Not Working / Known Issues

- **Hardware flow control (RTS/CTS) is not functional.** Pins GPIO6 (RTS) and GPIO7 (CTS) are defined but not connected. Hardware flow control was added in an earlier commit but removed because it interfered with data transmission. These pins and flow control logic still need to be properly implemented and tested.
- **ESC/POS mode** is experimental — TSPL is the primary command set

## Emulated BLE Identity

| Parameter | Value |
|---|---|
| BDADDR | `DC0D30026342` |
| Device Name | `XP-D463B` |
| PIN | `0000` |
| Firmware | `9.2.2` (FSC-BT826F) |

## Build

### Prerequisites

- [PlatformIO](https://platformio.org/)
- ESP32-S3 DevKit C-1 (or compatible board)

### Firmware

```bash
# Build
pio run

# Upload firmware and LittleFS filesystem
pio run --target upload
pio run --target uploadfs
```

### Web Interface (data/)

The `data/` directory contains the LittleFS image. JavaScript files:

| File | Purpose |
|---|---|
| `index.html` | Main web UI |
| `app.js` | Status polling, transport, print orchestration |
| `http_transport.js` | HTTP transport to ESP32 `/print` endpoint |
| `transport.js` | Web Bluetooth / Web Serial (standalone mode, not used on ESP32) |
| `printer_commands.js` | TSPL and ESC/POS binary command generation |
| `image_processing.js` | PDF-to-bitmap conversion, dithering |
| `paper_presets.js` | Paper size presets |

The web interface can also run **standalone** in Chrome (open `data/index.html` directly) using Web Bluetooth or Web Serial to connect directly to the printer.

## Dependencies

- Adafruit SSD1306
- Adafruit GFX Library
- Adafruit BusIO
- ESPAsyncWebServer 3.6.0
- AsyncTCP 3.3.2
- QRCode (ricmoo)

## Adding Paper Presets

Paper presets are defined in `data/paper_presets.js`. Each preset is a JSON object with:

| Field | Description |
|---|---|
| `name` | Display name (e.g. `"50x30mm (Thermal)"`) |
| `paperWidth` | Paper width in mm |
| `paperHeight` | Paper height in mm |
| `marginX` | Horizontal margin in mm (accounts for label offset) |
| `marginY` | Vertical margin in mm |
| `dpi` | Print resolution (203 for thermal printers) |

Example — add a 50×30mm label:

```js
{
    "name": "50x30mm (Thermal)",
    "paperWidth": 50,
    "paperHeight": 30,
    "marginX": 16,
    "marginY": 0,
    "dpi": 203
}
```

After editing, rebuild and re-upload the LittleFS filesystem:

```bash
pio run --target buildfs
pio run --target uploadfs
```

## License

MIT — see [LICENSE](LICENSE).
