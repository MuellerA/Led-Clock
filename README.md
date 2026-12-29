# LED Clock

<img align="right" src="hardware/images/Clock5.jpg" alt="Clock" width="400"/>

Clock with WS2812 LEDs, controlled by an **ESP32** (e.g. Seeed XIAO ESP32C5, XIAO ESP32S3, or any other ESP32 with WiFi and sufficient flash) running **ESP-IDF 6.1**.

The original NodeMCU v2 / ESP8266 Arduino sketch is preserved as a legacy variant in [source/esp8266-arduino/README.md](source/esp8266-arduino/README.md).

> [!CAUTION]
> **DO NOT EXPOSE THE CLOCK TO THE INTERNET**
> The clock stores your WiFi credentials and supports remote updates.

## Features

- Configurable colors for hour, minute, and second
- Automatic brightness control with configurable min/max range
- NTP time synchronization with timezone and DST support
- Manual time setting (persists across soft reboots)
- Manual and automatic time-triggered On/Off
- Modern responsive Web-UI (Dark/Light mode, DE/EN, live clock preview)
- HTTPS enabled by default with automatic HTTP → HTTPS redirect
- OTA firmware updates
- Configurable WiFi regulatory country code

## Setup & Build (ESP-IDF 6.1)

1. Activate your ESP-IDF 6.1 environment and enter `source/esp32-idf/`:

   ```bash
   cd source/esp32-idf
   idf.py set-target esp32c5   # or: idf.py set-target esp32s3
   idf.py menuconfig           # optional: GPIOs, default password, HTTPS, WiFi country default
   idf.py build flash monitor
   ```

2. **Storage Partition:** Uses LittleFS (wear-leveling) at `/storage` for `settings.json`, Web-UI assets (`www/`), and optional custom TLS certificates (`certs/`).
3. **Custom HTTPS Certificate (optional):** Run `source/esp32-idf/make-cert.sh` to generate your own ECDSA P-256 certificate in `source/esp32-idf/storage/certs/` before flashing.

## First Start & Usage

- Power on the Clock and connect to the SoftAP `Clock-xxxxxx` using the password configured in `menuconfig` (default: `clock1234`).
- Open `https://192.168.4.1` in your browser (HTTP on port 80 redirects automatically to HTTPS).
- Enter your WiFi SSID, password, and regulatory country code, then save. The clock connects, disables the SoftAP, and syncs time via NTP.
- For **OTA firmware updates**, upload `build/led_clock.bin` in the Web-UI using the configured device name as username and the password from `menuconfig`.

## Web-UI

<a href="images/Clock-ESP32.png"><img src="images/Clock-ESP32.png" alt="Web-UI" width="350" align="top"/></a>
<a href="images/Clock-ESP32.system.png"><img src="images/Clock-ESP32.system.png" alt="Web-UI System" width="350" align="top"/></a>

## REST API

The clock can also be controlled directly via its HTTP/HTTPS JSON API (use `-k` with `curl` when using the default self-signed HTTPS certificate):

| Endpoint | Description |
|---|---|
| `GET /api/status` | Live status (time, NTP sync, brightness, LDR raw value, WiFi/channel/RSSI, power, firmware version) |
| `GET /api/settings` | All stored settings as JSON (passwords omitted) |
| `POST /api/settings` | Update one or more settings (partial JSON object, e.g. colors, brightness limits, auto on/off, WiFi, NTP, country) |
| `POST /api/power` | Turn LEDs on or off: `{"powerOn": true}` / `{"powerOn": false}` |
| `POST /api/time` | Set time manually: `{"time": "14:30:00"}` |
| `POST /api/reboot` | Trigger a soft reboot |
| `POST /api/ota` | Upload firmware binary (HTTP Basic Auth: `<device-name>:<password>`) |
| `GET /api/backup` | Download full settings backup JSON incl. WiFi PSK (HTTP Basic Auth) |
| `POST /api/backup` | Restore settings from backup JSON (HTTP Basic Auth) |
| `POST /api/cert` | Upload custom HTTPS cert & key JSON `{"cert":"...","key":"..."}` (HTTP Basic Auth) |
| `DELETE /api/cert` | Remove custom HTTPS cert and revert to built-in certificate (HTTP Basic Auth) |
| `POST /api/www?file=<name>` | Update a Web-UI asset (`index.html`, `system.html`, `style.css`, `app.js`, `favicon.svg`) over the air (HTTP Basic Auth) |

```bash
# Turn LEDs off / on
curl -k -X POST https://<HOST>/api/power -H "Content-Type: application/json" -d '{"powerOn":false}'
curl -k -X POST https://<HOST>/api/power -H "Content-Type: application/json" -d '{"powerOn":true}'

# Read current status
curl -k https://<HOST>/api/status

# Update selected settings (e.g. hour color & max brightness)
curl -k -X POST https://<HOST>/api/settings -H "Content-Type: application/json" -d '{"colHour":"#ff0000","maxBrightness":0.8}'

# Upload OTA firmware
curl -k -u "<NAME>:<PASS>" --data-binary @source/esp32-idf/build/led_clock.bin https://<HOST>/api/ota
```

## Hardware

### Material

- ESP32 module with WiFi and 8 MB Flash (e.g. Seeed XIAO ESP32C5 or XIAO ESP32S3; other ESP32 boards are also supported)
- Buck converter 12V to 5V
- 60x WS2812 LEDs on PCB (or a 60-LED WS2812 ring)
- Photoresistor GL5539 + 100 kΩ resistor (voltage divider: `3V3 → LDR → GPIO1 → 100 kΩ → GND`)
- 3D-printed housing
- Acrylic glass front plate

<img src="images/Clock-ESP32.sch.png" alt="ESP32 schematic" width="700"/>

### Default Pins

All pins can be adjusted via `idf.py menuconfig` → *LED Clock Configuration*:

- **ESP32-C5:** WS2812 Data = `GPIO25`, LDR ADC = `GPIO1`
- **ESP32-S3 / other ESP32:** WS2812 Data = `GPIO2`, LDR ADC = `GPIO1`

### 3D Print

The OpenSCAD file to 3D print the housing is in the [hardware](hardware/) folder. STL files are available at [Thingiverse](https://www.thingiverse.com/thing:3130435).
An alternative to 3D printing is to use a WS2812 LED ring with 60 LEDs.

<a href="hardware/images/Clock1.jpg"><img src="hardware/images/Clock1.jpg" alt="clock 1" width="250" align="top"/></a>
<a href="hardware/images/Clock2.jpg"><img src="hardware/images/Clock2.jpg" alt="clock 2" width="250" align="top"/></a>
<a href="hardware/images/Clock3.jpg"><img src="hardware/images/Clock3.jpg" alt="clock 3" width="250" align="top"/></a>
<a href="hardware/images/Clock4.jpg"><img src="hardware/images/Clock4.jpg" alt="clock 4" width="250" align="top"/></a>
