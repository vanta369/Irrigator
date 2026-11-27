# Irrigator

Solar-powered smart irrigation science-fair project for an ESP32 DevKit V1
controller and a separate AI-Thinker ESP32-CAM.

## Project files

- [Main controller sketch](firmware/main/main.ino) — sensor sampling, RTC,
  OLED, SD logging, pump safety, camera trigger, optional ThingSpeak or local
  Wi-Fi API, and sleep.
- [Camera sketch](firmware/camera/camera.ino) — wake on GPIO13, capture one
  image, save it to the camera board's SD card, then sleep.
- [Calibration sketch](firmware/calibration/calibration.ino) — prints averaged
  ADC millivolts and DHT21 readings for calibrating the probes.
- [Graphing script](analysis/plot_log.py) — creates plots and a daily summary
  from the main board's `log.csv`.
- [React dashboard](web/) — reads live channel data from ThingSpeak.

The sketches target the **ESP32 Dev Module** in Arduino IDE with ESP32 Arduino
core 2.0.x. Flash the main and camera sketches to their respective boards;
the calibration sketch is an alternative to the main firmware while taking
sensor measurements.

## Arduino libraries

Install these through Arduino Library Manager:

- **RTClib** by Adafruit
- **DHT sensor library** by Adafruit
- **Adafruit Unified Sensor** (dependency of the DHT library)
- **Adafruit GFX Library**
- **Adafruit SSD1306**

`Wire`, `SPI`, `SD`, `WiFi`, `HTTPClient`, `WebServer`, `esp_camera`,
`SD_MMC`, and `Preferences` are provided by the ESP32 Arduino core.

## Wiring and calibration notes

- Never connect a 5 V signal directly to an ESP32 GPIO. The pH board output
  and battery voltage must pass through the specified dividers; use a shared
  ground.
- The pH calibration points are **millivolts at GPIO35**, after the 10k/20k
  divider. Put the probe in pH 7 and pH 4 buffers and update `PH7_MV` and
  `PH4_MV` in the main sketch. For correct results, calibrate with the same
  divider and ADC setup used in the finished system.
- Put the moisture probe in dry air and in water, note the GPIO34 millivolts,
  and update `MOISTURE_AIR_MV` and `MOISTURE_WATER_MV`.
- Verify the actual battery-divider ratio with a multimeter before connecting
  the battery. The configured 100k/22k ratio is nominal.
- Use a logic-level MOSFET, suitable gate resistor, flyback diode, and pump
  supply wiring. The ESP32 GPIO must drive only the MOSFET gate, not the pump.
- Camera photos are stored on the camera board's microSD card; cycle data is
  stored on the main board's microSD card.
- Change `GROUP_NAME` and calibration constants near the top of
  `main.ino`. `DEMO_MODE`, `ENABLE_WIFI`, and `ENABLE_LOCAL_API` default to
  `false`.

## Plotting the data

Install Python dependencies with:

```sh
python3 -m pip install pandas matplotlib
```

Run from the folder containing `log.csv`, replacing `25` with the measured
pump flow in millilitres per second:

```sh
python3 analysis/plot_log.py --input log.csv --flow 25 --dry 35 --wet 60
```

The script writes `moisture.png`, `daily_water_used.png`, `ph.png`,
`temperature_humidity.png`, `battery_voltage.png`, and `daily_summary.csv`
to the current directory by default. Use `--output-dir results` to choose
another output folder.

## React dashboard and Wi-Fi connection

The React app can read either a ThingSpeak channel or the ESP32 directly over
your local Wi-Fi network. Both sources provide soil moisture, pH, temperature,
humidity, battery voltage, and pump seconds.

### Direct local Wi-Fi

In `firmware/main/main.ino`, set `ENABLE_LOCAL_API` to `true`, fill in
`WIFI_SSID` and `WIFI_PASSWORD`, and flash the main controller. The controller
connects to that router and prints its IP address and API URL in the serial
monitor. The read-only JSON endpoint is `http://<device-ip>/api/feeds.json`.
The dashboard fetches it every 30 seconds; the endpoint returns the latest
sensor cycle.

With `ENABLE_LOCAL_API` enabled, the controller stays awake and connected to
Wi-Fi, taking a new sensor reading every `SLEEP_MINUTES` interval. This uses
substantially more power than the normal deep-sleep schedule, so use it only
when the power supply can support continuous Wi-Fi operation. The local API
does not provide pump controls.

Choose **Data source → Direct Wi-Fi** in the dashboard and enter the device
address, such as `http://192.168.1.50`. The browser and ESP32 must be on the
same network. When using the Vite development server, serve it over HTTP on
the local network (for example, `npm run dev -- --host 0.0.0.0`) and open that
HTTP address from the browser. Browsers block an HTTP device API when the
dashboard itself is loaded over HTTPS; use a local HTTP dashboard or configure
an HTTPS reverse proxy for the device.

### ThingSpeak cloud

To keep the low-power deep-sleep schedule and view readings remotely, use
ThingSpeak. Set `ENABLE_WIFI` to `true`, fill in `WIFI_SSID`,
`WIFI_PASSWORD`, and the channel's **Write API Key**. The ESP32 uploads once
per sensor cycle and returns to sleep. In the dashboard choose **ThingSpeak
cloud**, enter the channel ID, and optionally its read API key. The key is
saved in that browser only. Do not enter a write key in the dashboard.

The dashboard reports when the latest sensor sample is stale or incomplete,
highlights low battery and moisture thresholds, and shows the age of the latest
upload. The controller also checks ThingSpeak's returned entry ID so an HTTP
success response with a rejected update is reported as an error in the serial
log.

### Recommendations

- For the solar-powered setup, prefer ThingSpeak and deep sleep. Enable the
  local API only when the power system can support the ESP32 staying awake and
  connected to Wi-Fi.
- Reserve a DHCP address for the ESP32 in your router so the dashboard's
  device address does not change.
- Keep the unauthenticated, read-only local API on a trusted network. Do not
  forward its port to the internet; use a secured HTTPS reverse proxy if
  remote access is needed.
- Keep Wi-Fi passwords and ThingSpeak write keys out of Git. Add credentials
  only to your local firmware copy before flashing.

```sh
cd web
npm install
npm run dev
```

Open the URL printed by Vite. The dashboard keeps the selected source and
settings in that browser. ThingSpeak is polled every 30 seconds; new cloud
data appears after the next firmware upload.

Build the static site for deployment with `npm run build`; the output is in
`web/dist`.

## Local CSV dashboard

For offline inspection, the Python dashboard reads a copy of `/log.csv` from
the main controller's SD card. It has no third-party Python or browser
dependencies:

```sh
python3 analysis/dashboard.py --input log.csv --flow 25 --port 8000
```

Open <http://127.0.0.1:8000>. To read a CSV elsewhere, change `--input`. This
server is read-only and listens on `127.0.0.1` by default.
