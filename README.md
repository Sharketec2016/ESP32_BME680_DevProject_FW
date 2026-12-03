# ESP32 BME680 Environmental Monitor

Firmware for an ESP32 (uPesy WROVER) that reads a Bosch **BME680** environmental sensor over I²C and serves the readings from its own Wi‑Fi access point. Connect a phone or laptop to the ESP32's network and open a live dashboard in the browser.

Built with **ESP-IDF** through **PlatformIO**, on **FreeRTOS**.

---

## Features

- **Environmental sensing**: temperature, barometric pressure, relative humidity and gas resistance from the BME680 (forced mode, Bosch BME68x Sensor API v4.4.8).
- **Indoor Air Quality (IAQ) estimate**: a simple 0–100 % score built from humidity (25 %) and gas resistance (75 %). See [Known limitations](#known-limitations).
- **Wi‑Fi soft access point**: WPA/WPA2‑PSK with PMF required, channel 1, up to 2 clients. If the passphrase is shorter than 8 characters the AP falls back to **open**.
- **Web dashboard** at `http://192.168.4.1/`, refreshed every second through a JSON endpoint.
- **Thread-safe data sharing**: the sampling task and the HTTP handler share the sensor data through a FreeRTOS mutex.
- **Task watchdog**: 3 s timeout with panic and reboot if a monitored task stalls.
- **Alive LED** on GPIO2: toggles every second while the scheduler is healthy.
- **I²C resilience**: each bus transaction is retried up to 5 times with a 10 ms backoff.

---

## Hardware

| Item | Notes |
|---|---|
| ESP32 dev board | Configured for **uPesy ESP32 WROVER** (`board = upesy_wrover`, 4 MB flash) |
| BME680 breakout | I²C, address **0x76** |
| LED | Onboard LED on **GPIO2** (most dev boards already have one) |
| USB cable | For flashing and the serial monitor (115200 baud) |

### Wiring / pinout (I²C mode)

| BME680 pin | ESP32 pin | Purpose |
|---|---|---|
| **VCC** | **3.3V** | Sensor power |
| **GND** | **GND** | Common ground |
| **SDA** | **GPIO21** | I²C data |
| **SCL** | **GPIO22** | I²C clock |
| **SDO** | **GND** | Selects I²C address **0x76** (tie to VCC for 0x77, then change `DEVICE_ADDR`) |
| **CS** | **3.3V** (or 5V) | Holds the sensor in **I²C mode, not SPI** |

```
   BME680                ESP32
  ┌───────┐            ┌────────┐
  │  VCC  ├────────────┤ 3.3V   │
  │  GND  ├────────┬───┤ GND    │
  │  SDO  ├────────┘   │        │
  │  SDA  ├────────────┤ GPIO21 │
  │  SCL  ├────────────┤ GPIO22 │
  │  CS   ├────────────┤ 3.3V   │
  └───────┘            │ GPIO2 ─┼─ LED (onboard)
                       └────────┘
```

**Notes**
- **CS:** use 5V only if your breakout has its own regulator or level shifting. The bare BME680 is a 3.6V‑max part, so 3.3V is the safe choice.
- **Pull-ups:** the ESP32's internal pull-ups are enabled on SDA/SCL. Most breakouts also have their own. For long wires, add external 4.7 kΩ pull-ups.
- **Bus speed:** 400 kHz (`I2C_FREQ_HZ`).
- **Changing pins or address:** edit `lib/I2C_Handling/esp_bme_i2c.c`.

---

## Getting started

### 1. Clone (with the Bosch driver submodule)

```bash
git clone --recurse-submodules <repo-url>
# already cloned without it?
git submodule update --init --recursive
```

### 2. Create your local secrets file

The AP credentials live in `include/secrets.h`. The file is **gitignored**, and `platformio.ini` force-includes it into every source file, so the build fails without it.

```bash
cp include/secrets.h.example include/secrets.h
# then edit ESP_WIFI_SSID / ESP_WIFI_PASS (passphrase must be 8–63 chars)
```

### 3. Build, flash, monitor

Requires [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html) or the PlatformIO IDE extension for VS Code.

```bash
pio run -e upesy_wrover                          # build
pio run -e upesy_wrover -t upload -t monitor     # flash + serial monitor (115200)
```

> `platformio.ini` sets `targets = upload, monitor`, so a plain `pio run` will also try to flash. Set `upload_port` in `platformio.ini` if auto-detection picks the wrong port.

### 4. Use it

1. Join the Wi‑Fi network named after your `ESP_WIFI_SSID`.
2. Browse to **http://192.168.4.1/**.

---

## HTTP API

| Method | Path | Response |
|---|---|---|
| GET | `/` | HTML dashboard with embedded JS that polls `/sensor_data` every 1 s |
| GET | `/sensor_data` | JSON with the latest reading (`500` if the data mutex can't be taken within 100 ms) |
| GET | `/hello` | `Hello World!`, a connectivity test |
| * | anything else | `404` |

Example `/sensor_data` response:

```json
{"temperature": 22.41, "pressure": 101325.00, "humidity": 41.72, "gas": 98213.00, "iaq": 61.40}
```

| Field | Unit |
|---|---|
| `temperature` | °C |
| `pressure` | **Pa** |
| `humidity` | % RH |
| `gas` | Ω |
| `iaq` | 0–100 (higher is better) |

All fields are `0` until the first valid measurement. The response includes `Access-Control-Allow-Origin: *`.

---

## Firmware architecture

```
app_main()
 └─ setup()
     ├─ init_nvs()           NVS flash (erase + re-init on version/space errors)
     ├─ setup_gpio()         GPIO2 as output (alive LED)
     ├─ initialize_i2c()     I²C master bus + BME680 device handle
     ├─ initializeBME680()   create sensor_data_mutex, init + configure sensor
     ├─ wifi_init_softap()   netif, event loop, soft AP
     ├─ timer_setup()        1 s periodic esp_timer (placeholder callback)
     └─ initWDOG()           task watchdog, 3 s, panic on timeout
 ├─ startup_webserver()      esp_http_server + URI handlers
 ├─ aliveTask       (prio idle+1, 2 KB stack)   toggle LED every 1 s, feed WDT
 └─ sampleDataTask  (prio idle+1, 4 KB stack)   take mutex → measure → give → feed WDT, every ~100 ms
```

**Data flow:** `sampleDataTask` writes the global `sensor` struct while it holds `sensor_data_mutex`. When the browser requests `/sensor_data`, the handler takes the same mutex, copies the data to the stack, releases the mutex, and formats the JSON from the copy.

### Sensor configuration (`lib/BME680_Sensor/esp_bme680.c`)

| Setting | Value | Macro |
|---|---|---|
| Mode | Forced | `BME_SAMPLE_MODE` |
| Temperature oversampling | 2× | `BME_TEMP_SR` |
| Pressure oversampling | 16× | `BME_PRES_SR` |
| Humidity oversampling | 1× | `BME_HUM_SR` |
| IIR filter | size 15 | `BME_FILTER` |
| Heater | 300 °C for 100 ms | `temp_prof`, `dur_prof` |
| IAQ gas baseline | 806 516 Ω | `GAS_BASELINE` in `calculate_iaq()` |

Sequential mode is also supported (10-step heater profile). Parallel mode is not.

### Other tunables

| What | Where |
|---|---|
| AP channel and max clients | `ESP_WIFI_CHANNEL`, `MAX_STA_CONN` in `lib/Esp_Ap_Webserver/esp32_home_ap.c` |
| Watchdog timeout | `TWDT_timeout_MS` in `lib/WDOG/esp_wdog.c` |
| LED pin and blink rate | `LED` in `lib/GPIO_Handling/esp_gpio_handling.c`, `BLINK_DELAY_MS` in `src/main.c` |
| I²C pins, address, speed, retries | `lib/I2C_Handling/esp_bme_i2c.c` |
| Flash layout | `custom_partitions.csv` (NVS, PHY, 1 MB factory app, SPIFFS) |
| ESP-IDF Kconfig | `sdkconfig.defaults` (only deliberate non-default options are committed) |

---

## Project structure

```
├── include/
│   ├── secrets.h.example     # template → copy to secrets.h (gitignored)
│   └── README
├── lib/                      # project modules (one folder = one PlatformIO library)
│   ├── BME68x_SensorAPI/     # Bosch driver (git submodule, BSD-3-Clause)
│   ├── BME680_Sensor/        # sensor config, measurement, IAQ
│   ├── I2C_Handling/         # ESP-IDF I²C transport for the Bosch driver
│   ├── Esp_Ap_Webserver/     # soft AP, HTTP server, dashboard, NVS init
│   ├── GPIO_Handling/        # alive LED
│   ├── Esp_Timers/           # periodic esp_timer scaffold
│   ├── WDOG/                 # task watchdog setup
│   ├── Errors/               # BME68x result-code logging
│   └── README
├── src/
│   ├── main.c                # setup + FreeRTOS tasks
│   ├── CMakeLists.txt
│   └── README
├── test/                     # PlatformIO unit tests (none yet)
├── CMakeLists.txt            # ESP-IDF project file
├── custom_partitions.csv
├── platformio.ini
├── sdkconfig.defaults        # minimal committed Kconfig
├── run_static_analysis.sh    # cppcheck wrapper
└── LICENSE
```

Every subfolder has its own README with more detail.

---

## Development

### Static analysis

```bash
./run_static_analysis.sh     # requires cppcheck; skips the Bosch driver, .pio/ and build/
```

### sdkconfig policy

PlatformIO generates `sdkconfig.upesy_wrover` on the first build. It is **not committed**, because its contents depend on the installed ESP-IDF version. If you change a setting in `pio run -t menuconfig` that the project depends on, add it to `sdkconfig.defaults`.

### What is never committed

`include/secrets.h`, `.env`, the generated `sdkconfig*` files, `.pio/` and `build/` output, and personal IDE settings. The one exception is `.vscode/extensions.json`, which is kept to recommend the PlatformIO extension. See `.gitignore`.

---

## Known limitations

- **IAQ is a heuristic**, not Bosch BSEC. `GAS_BASELINE` is a fixed value measured on one sensor. Calibrate it for yours, because gas resistance varies a lot between units and with burn-in time.
- The dashboard labels pressure as **hPa**, but the value is in **Pa**.
- The sampling task holds the data mutex for the whole measurement, about 100 ms of heater time plus the conversion. The web handler waits up to 100 ms and can return `500` under contention.
- `bme68x_check_rslt()` only logs errors and does not recover. `spin()` exists but isn't called.
- `timer_setup()` starts a 1 s periodic timer whose callback does nothing yet.
- `run_static_analysis.sh` passes `--std=c++17` to cppcheck even though the sources are C.
- No unit tests yet. See `test/README`.

## Roadmap ideas

- Station (STA) mode or provisioning so the device can join an existing network
- Bosch BSEC library for calibrated IAQ, eCO₂ and bVOC
- Historical charts and data logging (SPIFFS partition already reserved)
- Alert thresholds and OTA updates

---

## License

This project is licensed under the [MIT License](LICENSE).
`lib/BME68x_SensorAPI` is © Bosch Sensortec GmbH and licensed under BSD-3-Clause (see its `LICENSE`).

## References

- [Bosch BME680 product page and datasheet](https://www.bosch-sensortec.com/products/environmental-sensors/gas-sensors/bme680/)
- [Bosch BME68x Sensor API](https://github.com/boschsensortec/BME68x_SensorAPI)
- [ESP-IDF Programming Guide](https://docs.espressif.com/projects/esp-idf/)
- [PlatformIO: Espressif 32 platform](https://docs.platformio.org/en/latest/platforms/espressif32.html)
