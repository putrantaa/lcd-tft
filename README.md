# ESP32 SPI TFT

An ESP-IDF (v6.1) FreeRTOS application for **ESP32** driving a **3.5" ILI9488 (320x480)** SPI TFT LCD (also supports **ILI9341** and **ST7789** via `Kconfig.projbuild`).

## Features

- **Page 1 - Digital Clock & Weather Dashboard**
  - Real-time clock (day, date, `HH:MM:SS`) with optional Wi-Fi + **SNTP** time sync (falls back to firmware build time when offline).
  - Live **Today's Weather** (temperature, condition, humidity, wind speed) and **7-Day Forecast** (condition code, max/min °C, rain probability `%`) fetched over HTTPS from **[Open-Meteo](https://open-meteo.com/)** (no API key required).
  - Automatically adapts to **Portrait (`320x480`)** and **Landscape (`480x320`)**.
- **Page 2 - Offline World Map**
  - Embedded `300x150` equirectangular world map with a crosshair/pin marking the configured device coordinates (default: **Yogyakarta**, `-7.7661, 110.3356`), live clock, and current weather summary.
- **Page 3 - Flappy Bird Mini-Game**
  - Smooth dirty-rectangle SPI rendering with gravity/flap physics, scrolling pipes, collision detection, and live `SCORE` / `BEST` tracking.

---

## Hardware Wiring (ESP32)

### 3.5" ILI9488 SPI TFT Display (`SPI3_HOST` / VSPI)

| TFT Pin | ESP32 GPIO | Notes |
| :--- | :---: | :--- |
| `VCC` | `3.3V` / `5V` | Check your module's regulator |
| `GND` | `GND` | Common ground |
| `SCK` (`SCLK`) | `18` | SPI Clock |
| `SDI` (`MOSI`) | `23` | SPI Data In |
| `SDO` (`MISO`) | `19` (or NC) | Optional for LCD |
| `CS` | `5` | LCD Chip Select |
| `DC` (`RS`) | `2` | Data / Command |
| `RESET` (`RST`) | `4` | Hardware Reset |
| `LED` (`BL`) | `32` | Backlight (active HIGH) |

### External Push Button

| Button Leg | ESP32 Connection | Notes |
| :--- | :---: | :--- |
| Leg 1 | `GPIO 13` | Configurable (`CLOCK_BTN_PAGE_GPIO`), internal pull-up enabled |
| Leg 2 | `GND` | Active LOW (no external resistor needed) |

*(Optional: XPT2046 resistive touch support is included in `components/lcd_tft` and deactivated by default; enable it under `LCD TFT Configuration → Touch Configuration` if your module has a working XPT2046.)*

---

## Controls

| Page | Short Press (`GPIO 13`) | Hold ≥ 700 ms (`GPIO 13`) |
| :--- | :--- | :--- |
| **Page 1 (Clock & Weather)** | Switch to **Page 2 (World Map)** | - |
| **Page 2 (World Map)** | Switch to **Page 3 (Flappy Bird)** | - |
| **Page 3 (Flappy Bird)** | **Start / Flap / Retry** | Exit back to **Page 1** |

*(An optional second button `CLOCK_BTN_ACTION_GPIO` can also be configured in `menuconfig` for dedicated Flap control.)*

---

## Project Structure

```text
├── CMakeLists.txt
├── partitions.csv                  # Custom 1.75 MB factory app partition
├── sdkconfig.defaults              # Default ILI9488, button, TLS bundle & partition settings
├── components/
│   ├── lcd_tft/                    # SPI TFT driver (ILI9488 18-bit RGB666 / ILI9341 / ST7789), 5x7 font, optional XPT2046
│   ├── weather_service/            # Open-Meteo HTTPS client + cJSON parser + FreeRTOS refresh task
│   ├── world_map/                  # Offline 300x150 equirectangular world map & coordinate marker
│   └── flappy_bird/                # Flappy Bird game engine with dirty-rectangle SPI rendering
└── main/
    ├── CMakeLists.txt
    ├── Kconfig.projbuild           # Timezone, Wi-Fi, SNTP, and button configuration
    └── main.c                      # FreeRTOS tasks, Wi-Fi/SNTP setup, and 3-page UI loop
```

---

## Configuration & Build (ESP-IDF v6.1)

1. **Configure project settings** (Wi-Fi SSID/password, timezone, location coordinates, LCD/button GPIOs):
   ```powershell
   idf.py menuconfig
   ```
   - **Clock Application Configuration**: Set Wi-Fi SSID/Password, `CLOCK_USE_SNTP`, `CLOCK_TIMEZONE` (default `WIB-7`), and `CLOCK_BTN_PAGE_GPIO` (default `13`).
   - **Weather Service Configuration**: Set location name, latitude, longitude, and refresh interval (default 30 min).
   - **LCD TFT Configuration**: Select controller (`ILI9488` / `ILI9341` / `ST7789`), SPI host (`SPI3_HOST`), pixel clock (24–40 MHz), pins, and resolution/orientation.
   - **Partition Table**: Select **Custom partition table CSV** (`partitions.csv`).

2. **Build, flash, and monitor**:
   ```powershell
   idf.py build
   idf.py -p COMx flash monitor
   ```
