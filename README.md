# Pool MQTT LED Matrix Display

An **ESP8266 (NodeMCU)** shows pool and house temperatures from MQTT on a **64×32 RGB LED matrix**. The panel shows up to 8 sensors on 2 pages, 4 per page. The pages slide from one to the next, values are colour-coded by temperature, and a value flashes if it drops below a temperature you set. A built-in web page shows the live readings and lets you change the setup.

## Features

- **2×2 grid per page:** each sensor shows a short label and its rounded °F value. An arrow appears when the value rises or falls by more than 0.5°.
- **Colour by temperature:** under 50°F blue, 50–60 cyan, 60–75 green, 75–86 yellow, 86–100 orange, 100 and up red.
- **Alerts:** a sensor's cell flashes red when its value drops below that sensor's alert temperature. By default the pool sensors alert below 65°F.
- **Up to 2 pages** that slide past each other, each with its own display time.
- **°C to °F conversion** for each sensor, for brokers that send Celsius.
- **Daily low/high:** each sensor's lowest and highest values, reset every 24 hours of uptime. The device has no clock, so this follows uptime, not midnight.
- **Web page** at `http://<device-ip>/`, behind a login:
  - live values with low/high, refreshed every 10 seconds;
  - a Config page for the MQTT broker, page names and times, and each sensor's label, topic, °C/°F setting and alert temperature;
  - buttons to add or remove a page.
- **Settings are kept in EEPROM**, so they survive restarts. To go back to the defaults, change `EEPROM_MAGIC` in the code.
- **Wireless firmware updates** with ArduinoOTA. A progress bar shows on the panel.
- **Start-up animation** ("POOL TEMPS") and automatic Wi-Fi and MQTT reconnects.

## Hardware

- NodeMCU v2 (ESP8266)
- 64×32 HUB75 RGB LED panel (1/16 scan) with its own 5V power supply
- Driven by the [PxMatrix](https://github.com/2dom/PxMatrix) library

| Panel signal | NodeMCU pin | GPIO |
|---|---|---|
| LAT / STB | D0 | 16 |
| A | D1 | 5 |
| B | D2 | 4 |
| C | D8 | 15 |
| D | D6 | 12 |
| E | D3 | 0 |
| OE | D4 | 2 |
| R1 (data) | D7 | 13 (MOSI) |
| CLK | D5 | 14 (SCK) |

Connect the panel's ground to the NodeMCU's ground. If an older panel shows scrambled rows, see the `PANEL_*` settings near the top of `src/main.cpp`. A per-line settling delay (`PANEL_MUX_DELAY 1`) fixed one such panel.

## Setup

1. Copy `include/secrets.h.example` to `include/secrets.h` and fill in:
   - your Wi-Fi name and password;
   - the web page login;
   - the MQTT broker address, username and password.

   `secrets.h` is ignored by git and is never committed.
2. Build and upload over USB with [PlatformIO](https://platformio.org/):
   ```sh
   pio run -t upload
   pio device monitor        # 115200 baud; prints the IP address
   ```
3. Open `http://<device-ip>/`, log in, and use **Config** to set each sensor's MQTT topic. MQTT messages must contain just the number, for example `23.5`.

The secrets file only supplies the MQTT details on first boot. After that, they're changed and saved from the web page.

## Updating firmware over Wi-Fi

Once the device is on your network, PlatformIO can upload over Wi-Fi with ArduinoOTA:

```sh
pio run -t upload --upload-port <device-ip>
```

The OTA hostname and password are set in `setup_ota()` in `src/main.cpp`. Change the password before relying on it.

## Files

| File | Contents |
|---|---|
| `src/main.cpp` | all the firmware: panel drawing, MQTT, web page, OTA, settings in EEPROM |
| `include/secrets.h.example` | template for your Wi-Fi, login and MQTT details |
| `platformio.ini` | build settings (NodeMCU v2, PxMatrix, PubSubClient, Adafruit GFX) |
| `data/index.html`, `src/web.h`, `platformio copy.ini` | drafts for a larger async web interface; not used by the current build |

## License

[MIT](LICENSE) © 2026 lagerbeer
