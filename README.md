# ESP32 SPI TFT

An ESP-IDF (v6.1) FreeRTOS application for **ESP32** driving a **3.5" ILI9488 (320x480)** SPI TFT LCD (also supports **ILI9341** and **ST7789** via `Kconfig.projbuild`), featuring a unified dark-mode UI powered by **LVGL 9 (`espressif/esp_lvgl_port^2.9.2`)** and a fast direct-SPI mini-game.

## Features

- **Page 1 - Digital Clock & Weather Dashboard (LVGL 9)**
  - Dark-mode card UI (`#0D0F12` background, `#171A1F` rounded cards, `#242830` pill badges, anti-aliased **Montserrat** fonts).
  - Top bar with full date and live status pill (green dot `WIB • NTP` when synced via Wi-Fi SNTP, gray `WIB • LOC` on build time).
  - Large `HH:MM` (Montserrat 48) + muted `:SS` (Montserrat 32) clock where only seconds redraw every 1s.
  - **Today's Weather** card with dynamic layered weather icons (sun, cloud, rain, storm, fog), temperature, condition, humidity pill, and wind pill fetched over HTTPS from **[Open-Meteo](https://open-meteo.com/)** (no API key required).
  - **7-Day Forecast** card with proportional **blue-to-amber gradient temperature bars**, a **white current-temperature dot** on today's row, and blue rain probability (`%`).
- **Page 2 - Offline World Map (LVGL 9)**
  - Same dark-mode theme & Montserrat fonts with instant Page 1 ↔ Page 2 switching.
  - Embedded `300x150` equirectangular world map (`LV_COLOR_FORMAT_I1`) with a red/gold pin marking the configured device coordinates (default: **Yogyakarta**, `-7.7661, 110.3356`).
  - Live `HH:MM:SS` pill, `Lat` / `Lon` pills, and current weather summary pill.
- **Page 3 - Flappy Bird Mini-Game (Direct SPI)**
  - Matching dark-mode palette (`#0D0F12` HUD, `#111827` night sky, `#171A1F` Game Over card, `#2EA043` emerald pipes, `#FFD54F` gold bird).
  - Zero-blink atomic sprite blitting (`lcd_tft_draw_rgb565_rect`), incremental pipe scrolling, in-place HUD score updates, and steady `vTaskDelayUntil` (~35 FPS) pacing.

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
├── sdkconfig.defaults              # Default ILI9488, button, TLS bundle, LVGL fonts & partition settings
├── components/
│   ├── lcd_tft/                    # SPI TFT driver (ILI9488 18-bit RGB666 / ILI9341 / ST7789), 5x7 font, sprite blit, optional XPT2046
│   ├── ui_weather/                 # LVGL 9 dark-mode UI for Page 1 (Clock & Weather) and Page 2 (World Map)
│   ├── weather_service/            # Open-Meteo HTTPS client + cJSON parser + FreeRTOS refresh task
│   ├── world_map/                  # Offline 300x150 equirectangular world map generator & coordinate marker
│   └── flappy_bird/                # Dark-theme Flappy Bird game engine with atomic sprite rendering
└── main/
    ├── CMakeLists.txt
    ├── idf_component.yml           # Managed dependency: espressif/esp_lvgl_port^2.9.2
    ├── Kconfig.projbuild           # Timezone, Wi-Fi, SNTP, and button configuration
    └── main.c                      # FreeRTOS tasks, Wi-Fi/SNTP setup, and 3-page navigation loop
```

---

## Configuration & Build (ESP-IDF v6.1)

1. **Configure project settings** (Wi-Fi SSID/password, timezone, location coordinates, LCD/button GPIOs, LVGL fonts):
   ```powershell
   idf.py reconfigure
   idf.py menuconfig
   ```
   - **Clock Application Configuration**: Set Wi-Fi SSID/Password, `CLOCK_USE_SNTP`, `CLOCK_TIMEZONE` (default `WIB-7`), and `CLOCK_BTN_PAGE_GPIO` (default `13`).
   - **Weather Service Configuration**: Set location name (`Yogyakarta`), latitude, longitude, and refresh interval (default 30 min).
   - **LCD TFT Configuration**: Select controller (`ILI9488` / `ILI9341` / `ST7789`), SPI host (`SPI3_HOST`), pixel clock (`24`–`40` MHz), pins, and resolution/orientation.
   - **Component config → LVGL configuration → Font usage**: Enable **Montserrat 14, 16, 20, 32, and 48**.
   - **Partition Table**: Select **Custom partition table CSV** (`partitions.csv`).

2. **Build, flash, and monitor**:
   ```powershell
   idf.py build
   idf.py -p COMx flash monitor
   ```
