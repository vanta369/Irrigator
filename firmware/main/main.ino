/*
  Solar Smart Irrigation Controller — ESP32 DevKit V1

  Assumptions:
  - The PH-4502C output and battery divider are wired so the ESP32 ADC pins
    never exceed 3.3 V. The stated pH divider is 10 kOhm series / 20 kOhm
    to ground, so pH calibration values below are measured at GPIO35.
  - Moisture calibration values are also measured at GPIO34. Set the air
    and water readings for the actual probe and potting soil.
  - The pump supply is separate from the ESP32 supply. The MOSFET has a
    suitable gate resistor and flyback diode; HIGH at GPIO26 turns it on.
  - The camera's GPIO13 trigger input is active HIGH. The camera has its own
    power source and SD card; its SD_MMC card is not the main board's SD card.
  - DS3231, OLED, SD module, DHT21, and sensors share a common ground.
*/

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <RTClib.h>
#include <DHT.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>
#include <esp_sleep.h>
#include <driver/gpio.h>

#ifndef DEMO_MODE
#define DEMO_MODE false
#endif

#ifndef ENABLE_WIFI
#define ENABLE_WIFI false
#endif

#ifndef ENABLE_LOCAL_API
#define ENABLE_LOCAL_API false
#endif

#if ENABLE_WIFI || ENABLE_LOCAL_API
#include <WiFi.h>
#endif

#if ENABLE_WIFI
#include <HTTPClient.h>
#endif

#if ENABLE_LOCAL_API
#include <WebServer.h>
#endif

// --------------------------- User settings ---------------------------
const char GROUP_NAME[] = "Group A";
const uint8_t PHOTO_HOUR = 12;
const uint8_t DRY_PCT = 35;
const uint8_t WET_PCT = 60;
const uint16_t PULSE_SEC = 8;
const uint16_t DAILY_PUMP_LIMIT_SEC = 120;
const float MIN_PUMP_BATTERY_V = 11.2f;
const uint16_t SLEEP_MINUTES = 15;

// Replace these with readings from your own probe and reference solutions.
const float MOISTURE_AIR_MV = 2800.0f;   // Probe in dry air is 0% moisture.
const float MOISTURE_WATER_MV = 1300.0f; // Probe in water is 100% moisture.
const float PH7_MV = 1500.0f;            // ADC-pin voltage in pH 7 solution.
const float PH4_MV = 2000.0f;            // ADC-pin voltage in pH 4 solution.
const float BATTERY_DIVIDER_RATIO = 5.5455f; // (100k + 22k) / 22k.

// Wi-Fi is unused unless ENABLE_WIFI or ENABLE_LOCAL_API is true.
// Direct API mode keeps the controller awake to serve the dashboard.
const char WIFI_SSID[] = "";
const char WIFI_PASSWORD[] = "";
const char THINGSPEAK_WRITE_KEY[] = "";

// ------------------------------ Pins --------------------------------
const uint8_t MOISTURE_PIN = 34;
const uint8_t PH_PIN = 35;
const uint8_t BATTERY_PIN = 32;
const uint8_t DHT_PIN = 4;
const uint8_t PUMP_PIN = 26;
const uint8_t CAMERA_TRIGGER_PIN = 27;
const uint8_t BUTTON_PIN = 33;
const uint8_t SD_CS_PIN = 5;
const uint8_t SD_SCK_PIN = 18;
const uint8_t SD_MISO_PIN = 19;
const uint8_t SD_MOSI_PIN = 23;
const uint8_t I2C_SDA_PIN = 21;
const uint8_t I2C_SCL_PIN = 22;
const uint8_t OLED_ADDRESS = 0x3C;
const uint8_t OLED_WIDTH = 128;
const uint8_t OLED_HEIGHT = 64;

const char LOG_PATH[] = "/log.csv";
const char CSV_HEADER[] =
    "timestamp,group,moisture_pct,moisture_mv,ph,ph_mv,air_temp_c,"
    "humidity_pct,battery_v,pump_sec,note";

RTC_DATA_ATTR uint32_t rtcStateMagic = 0;
RTC_DATA_ATTR uint32_t rtcPumpDate = 0;
RTC_DATA_ATTR uint16_t rtcDailyPumpSeconds = 0;
RTC_DATA_ATTR uint8_t rtcNoRiseCount = 0;
RTC_DATA_ATTR bool rtcFaultLock = false;
RTC_DATA_ATTR bool rtcWaterDemand = false;
RTC_DATA_ATTR uint32_t rtcPhotoDate = 0;
RTC_DATA_ATTR uint32_t rtcPhotoCount = 0;

const uint32_t RTC_STATE_MAGIC = 0x49525247; // "IRRG"
const uint32_t DEMO_COOLDOWN_MS = 15000;
const uint32_t DEMO_CYCLE_MS = 5000;

DHT dht(DHT_PIN, DHT21);
RTC_DS3231 rtc;
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);

struct CycleReadings {
  bool moistureValid;
  bool phValid;
  bool batteryValid;
  bool climateValid;
  float moisturePct;
  float moistureMv;
  float ph;
  float phMv;
  float airTempC;
  float humidityPct;
  float batteryV;
};

bool rtcAvailable = false;
bool sdAvailable = false;
bool oledAvailable = false;
volatile bool demoPhotoRequested = false;
uint32_t lastDemoPumpMs = 0;
uint32_t lastButtonPhotoMs = 0;
String pendingDemoNote;

#if ENABLE_LOCAL_API
const uint32_t LOCAL_CYCLE_INTERVAL_MS =
    static_cast<uint32_t>(SLEEP_MINUTES) * 60UL * 1000UL;
WebServer localApiServer(80);
CycleReadings latestReadings = {};
DateTime latestReadingTime(2000, 1, 1, 0, 0, 0);
bool latestReadingHasTime = false;
uint16_t latestPumpSeconds = 0;
uint32_t latestEntryId = 0;
uint32_t lastLocalCycleMs = 0;
#endif

void IRAM_ATTR onDemoButtonPress() {
  demoPhotoRequested = true;
}

uint32_t dateKey(const DateTime &now) {
  return static_cast<uint32_t>(now.year()) * 10000UL +
         static_cast<uint32_t>(now.month()) * 100UL + now.day();
}

void initializeRtcState() {
  if (rtcStateMagic == RTC_STATE_MAGIC) {
    return;
  }
  rtcStateMagic = RTC_STATE_MAGIC;
  rtcPumpDate = 0;
  rtcDailyPumpSeconds = 0;
  rtcNoRiseCount = 0;
  rtcFaultLock = false;
  rtcWaterDemand = false;
  rtcPhotoDate = 0;
  rtcPhotoCount = 0;
}

bool readAverageMillivolts(uint8_t pin, float &millivolts) {
  uint32_t total = 0;
  for (uint8_t sample = 0; sample < 32; ++sample) {
    total += analogReadMilliVolts(pin);
    delay(2);
  }
  millivolts = static_cast<float>(total) / 32.0f;
  // A rail reading commonly means a disconnected or out-of-range sensor.
  return millivolts > 0.0f && millivolts < 3300.0f;
}

bool convertMoisture(float millivolts, float &percent) {
  const float span = MOISTURE_AIR_MV - MOISTURE_WATER_MV;
  if (fabsf(span) < 1.0f) {
    return false;
  }
  percent = (MOISTURE_AIR_MV - millivolts) * 100.0f / span;
  percent = constrain(percent, 0.0f, 100.0f);
  return true;
}

bool convertPh(float millivolts, float &phValue) {
  const float span = PH4_MV - PH7_MV;
  if (fabsf(span) < 1.0f) {
    return false;
  }
  phValue = 7.0f + (millivolts - PH7_MV) * (4.0f - 7.0f) / span;
  return isfinite(phValue);
}

bool readClimate(float &temperatureC, float &humidityPct) {
  for (uint8_t attempt = 0; attempt < 3; ++attempt) {
    temperatureC = dht.readTemperature();
    humidityPct = dht.readHumidity();
    if (isfinite(temperatureC) && isfinite(humidityPct) &&
        humidityPct >= 0.0f && humidityPct <= 100.0f) {
      return true;
    }
    // DHT21 sensors need about two seconds between fresh measurements.
    delay(2000);
  }
  return false;
}

CycleReadings readAllSensors() {
  CycleReadings readings = {};
  readings.moistureValid =
      readAverageMillivolts(MOISTURE_PIN, readings.moistureMv) &&
      convertMoisture(readings.moistureMv, readings.moisturePct);
  readings.phValid =
      readAverageMillivolts(PH_PIN, readings.phMv) &&
      convertPh(readings.phMv, readings.ph);

  float batteryPinMv = 0.0f;
  readings.batteryValid = readAverageMillivolts(BATTERY_PIN, batteryPinMv);
  if (readings.batteryValid) {
    readings.batteryV = batteryPinMv * BATTERY_DIVIDER_RATIO / 1000.0f;
  }

  readings.climateValid =
      readClimate(readings.airTempC, readings.humidityPct);
  return readings;
}

bool getRtcTime(DateTime &now) {
  if (!rtcAvailable) {
    return false;
  }
  now = rtc.now();
  return true;
}

String timestampFor(const DateTime &now, bool valid) {
  if (!valid) {
    return "";
  }
  char value[24];
  snprintf(value, sizeof(value), "%04d-%02d-%02d %02d:%02d:%02d",
           now.year(), now.month(), now.day(), now.hour(), now.minute(),
           now.second());
  return String(value);
}

String csvNumber(bool valid, float value, uint8_t decimals) {
  return valid && isfinite(value) ? String(value, decimals) : String("");
}

void addNote(String &notes, const String &note) {
  if (note.length() == 0) {
    return;
  }
  if (notes.length() > 0) {
    notes += ';';
  }
  notes += note;
}

bool openLogFile(File &file) {
  if (!sdAvailable) {
    return false;
  }
  bool needsHeader = !SD.exists(LOG_PATH);
  if (!needsHeader) {
    File existingFile = SD.open(LOG_PATH, FILE_READ);
    if (!existingFile) {
      Serial.println("ERROR: Could not inspect /log.csv.");
      return false;
    }
    needsHeader = existingFile.size() == 0;
    existingFile.close();
  }
  file = SD.open(LOG_PATH, FILE_APPEND);
  if (!file) {
    Serial.println("ERROR: Could not open /log.csv for append.");
    return false;
  }
  if (needsHeader) {
    file.println(CSV_HEADER);
  }
  return true;
}

void logCycle(const CycleReadings &readings, const DateTime &now,
              bool haveTime, uint16_t pumpSeconds, const String &notes) {
  File file;
  if (!openLogFile(file)) {
    return;
  }

  file.print(timestampFor(now, haveTime));
  file.print(',');
  file.print(GROUP_NAME);
  file.print(',');
  file.print(csvNumber(readings.moistureValid, readings.moisturePct, 1));
  file.print(',');
  file.print(csvNumber(readings.moistureValid, readings.moistureMv, 0));
  file.print(',');
  file.print(csvNumber(readings.phValid, readings.ph, 2));
  file.print(',');
  file.print(csvNumber(readings.phValid, readings.phMv, 0));
  file.print(',');
  file.print(csvNumber(readings.climateValid, readings.airTempC, 1));
  file.print(',');
  file.print(csvNumber(readings.climateValid, readings.humidityPct, 1));
  file.print(',');
  file.print(csvNumber(readings.batteryValid, readings.batteryV, 2));
  file.print(',');
  file.print(pumpSeconds);
  file.print(',');
  file.println(notes);
  file.close();
}

void showReadings(const CycleReadings &readings) {
  if (!oledAvailable) {
    return;
  }
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Solar Irrigation");
  display.print("Soil: ");
  if (readings.moistureValid) {
    display.print(readings.moisturePct, 1);
    display.println("%");
  } else {
    display.println("--");
  }
  display.print("pH: ");
  if (readings.phValid) {
    display.println(readings.ph, 2);
  } else {
    display.println("--");
  }
  display.print("Air: ");
  if (readings.climateValid) {
    display.print(readings.airTempC, 1);
    display.print(" C ");
    display.print(readings.humidityPct, 0);
    display.println("%");
  } else {
    display.println("--");
  }
  display.print("Battery: ");
  if (readings.batteryValid) {
    display.print(readings.batteryV, 2);
    display.println(" V");
  } else {
    display.println("--");
  }
  display.print("Pump today: ");
  display.print(rtcDailyPumpSeconds);
  display.println(" s");
  display.display();
}

uint32_t pulseCamera() {
  digitalWrite(CAMERA_TRIGGER_PIN, HIGH);
  delay(300);
  digitalWrite(CAMERA_TRIGGER_PIN, LOW);
  ++rtcPhotoCount;
  return rtcPhotoCount;
}

uint16_t runPumpPulse(uint16_t seconds) {
  if (seconds == 0) {
    return 0;
  }
  digitalWrite(PUMP_PIN, HIGH);
  delay(static_cast<uint32_t>(seconds) * 1000UL);
  digitalWrite(PUMP_PIN, LOW);
  rtcDailyPumpSeconds = static_cast<uint16_t>(rtcDailyPumpSeconds + seconds);
  return seconds;
}

void updateWaterDemand(const CycleReadings &readings) {
  if (!readings.moistureValid) {
    return;
  }
  if (readings.moisturePct < DRY_PCT) {
    rtcWaterDemand = true;
  } else if (readings.moisturePct >= WET_PCT) {
    rtcWaterDemand = false;
  }
}

uint16_t decideAndWater(const CycleReadings &readings, String &notes,
                        bool demoPulseAllowed) {
  updateWaterDemand(readings);
  if (!rtcWaterDemand || !readings.moistureValid) {
    return 0;
  }
  if (rtcFaultLock) {
    addNote(notes, "FAULT_LOCK");
    return 0;
  }
  if (!rtcAvailable) {
    Serial.println("Pump inhibited: RTC unavailable; daily limit cannot be tracked.");
    return 0;
  }
  if (!readings.batteryValid || readings.batteryV < MIN_PUMP_BATTERY_V) {
    addNote(notes, "LOW_BATT");
    return 0;
  }
  if (rtcDailyPumpSeconds >= DAILY_PUMP_LIMIT_SEC) {
    addNote(notes, "DAILY_CAP");
    return 0;
  }
  if (DEMO_MODE && !demoPulseAllowed) {
    return 0;
  }

  const uint16_t remaining =
      DAILY_PUMP_LIMIT_SEC - rtcDailyPumpSeconds;
  const uint16_t requested = DEMO_MODE ? 3 : PULSE_SEC;
  const uint16_t pulseSeconds = min(requested, remaining);
  const float moistureBefore = readings.moisturePct;
  const uint16_t actualSeconds = runPumpPulse(pulseSeconds);
  addNote(notes, "WATERED");
  if (DEMO_MODE) {
    lastDemoPumpMs = millis();
  }

  delay(1000);
  float afterMv = 0.0f;
  float moistureAfter = 0.0f;
  if (readAverageMillivolts(MOISTURE_PIN, afterMv) &&
      convertMoisture(afterMv, moistureAfter)) {
    if (moistureAfter - moistureBefore >= 2.0f) {
      rtcNoRiseCount = 0;
    } else if (rtcNoRiseCount < 255) {
      ++rtcNoRiseCount;
      if (rtcNoRiseCount >= 3) {
        rtcFaultLock = true;
        addNote(notes, "FAULT_LOCK");
      }
    }
  } else {
    Serial.println("WARNING: Could not verify moisture response after pumping.");
  }

  if (rtcDailyPumpSeconds >= DAILY_PUMP_LIMIT_SEC) {
    addNote(notes, "DAILY_CAP");
  }
  return actualSeconds;
}

void handleDemoButton() {
  noInterrupts();
  const bool requested = demoPhotoRequested;
  demoPhotoRequested = false;
  interrupts();
  if (!requested) {
    return;
  }
  if (lastButtonPhotoMs != 0 &&
      millis() - lastButtonPhotoMs < 300UL) {
    return;
  }
  lastButtonPhotoMs = millis();
  pendingDemoNote = "PHOTO" + String(pulseCamera());
}

void maybeTakeScheduledPhoto(const DateTime &now, bool haveTime,
                             String &notes) {
  if (!haveTime || now.hour() != PHOTO_HOUR) {
    return;
  }
  const uint32_t today = dateKey(now);
  if (rtcPhotoDate == today) {
    return;
  }
  const uint32_t photoNumber = pulseCamera();
  rtcPhotoDate = today;
  addNote(notes, "PHOTO" + String(photoNumber));
}

#if ENABLE_LOCAL_API
void appendJsonString(String &json, const String &value) {
  json += '"';
  for (size_t index = 0; index < value.length(); ++index) {
    const char character = value[index];
    if (character == '"' || character == '\\') {
      json += '\\';
      json += character;
    } else if (static_cast<uint8_t>(character) < 0x20) {
      char escaped[7];
      snprintf(escaped, sizeof(escaped), "\\u%04x",
               static_cast<unsigned>(static_cast<uint8_t>(character)));
      json += escaped;
    } else {
      json += character;
    }
  }
  json += '"';
}

void appendJsonField(String &json, bool valid, float value,
                     uint8_t decimals) {
  if (valid && isfinite(value)) {
    appendJsonString(json, String(value, decimals));
  } else {
    json += "null";
  }
}

void addCorsHeaders() {
  localApiServer.sendHeader("Access-Control-Allow-Origin", "*");
  localApiServer.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  localApiServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  localApiServer.sendHeader("Cache-Control", "no-store");
}

void handleLocalFeeds() {
  String json;
  json.reserve(512);
  json = "{\"channel\":{\"name\":";
  appendJsonString(json, String(GROUP_NAME));
  json += ",\"description\":\"Direct Wi-Fi connection to ESP32\"},\"feeds\":[{";
  json += "\"entry_id\":";
  json += String(latestEntryId);
  json += ",\"created_at\":";
  String timestamp = timestampFor(latestReadingTime, latestReadingHasTime);
  timestamp.replace(' ', 'T');
  appendJsonString(json, timestamp);
  json += ",\"field1\":";
  appendJsonField(json, latestReadings.moistureValid,
                  latestReadings.moisturePct, 1);
  json += ",\"field2\":";
  appendJsonField(json, latestReadings.phValid, latestReadings.ph, 2);
  json += ",\"field3\":";
  appendJsonField(json, latestReadings.climateValid,
                  latestReadings.airTempC, 1);
  json += ",\"field4\":";
  appendJsonField(json, latestReadings.climateValid,
                  latestReadings.humidityPct, 1);
  json += ",\"field5\":";
  appendJsonField(json, latestReadings.batteryValid,
                  latestReadings.batteryV, 2);
  json += ",\"field6\":";
  json += String(latestPumpSeconds);
  json += "}]}";

  addCorsHeaders();
  localApiServer.send(200, "application/json", json);
}

void startLocalApi() {
  if (strlen(WIFI_SSID) == 0) {
    Serial.println("ERROR: Local Wi-Fi API is enabled but WIFI_SSID is empty.");
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED &&
           millis() - start < 15000UL) {
      delay(250);
    }
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("Local Wi-Fi connected. Device address: http://");
      Serial.println(WiFi.localIP());
      Serial.printf("Read-only API: http://%s/api/feeds.json\n",
                    WiFi.localIP().toString().c_str());
    } else {
      Serial.println("ERROR: Local Wi-Fi connection timed out.");
    }
  }

  localApiServer.on("/api/feeds.json", HTTP_GET, handleLocalFeeds);
  localApiServer.on("/api/feeds.json", HTTP_OPTIONS, []() {
    addCorsHeaders();
    localApiServer.send(204, "text/plain", "");
  });
  localApiServer.onNotFound([]() {
    addCorsHeaders();
    localApiServer.send(404, "application/json", "{\"error\":\"Not found\"}");
  });
  localApiServer.begin();
  Serial.println("Local read-only HTTP API started on port 80.");
}
#endif

void sendThingSpeak(const CycleReadings &readings, uint16_t pumpSeconds) {
#if ENABLE_WIFI
  if (strlen(THINGSPEAK_WRITE_KEY) == 0 ||
      strlen(WIFI_SSID) == 0) {
    Serial.println("ERROR: Wi-Fi is enabled but credentials/API key are empty.");
    return;
  }
  const bool disconnectAfterUpload =
      !ENABLE_LOCAL_API && WiFi.status() != WL_CONNECTED;
  if (disconnectAfterUpload) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 10000UL) {
      delay(250);
    }
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("ERROR: Wi-Fi connection timed out.");
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      return;
    }
  }

  String url = "http://api.thingspeak.com/update?api_key=";
  url += THINGSPEAK_WRITE_KEY;
  if (readings.moistureValid) url += "&field1=" + String(readings.moisturePct, 1);
  if (readings.phValid) url += "&field2=" + String(readings.ph, 2);
  if (readings.climateValid) {
    url += "&field3=" + String(readings.airTempC, 1);
    url += "&field4=" + String(readings.humidityPct, 1);
  }
  if (readings.batteryValid) url += "&field5=" + String(readings.batteryV, 2);
  url += "&field6=" + String(pumpSeconds);

  WiFiClient client;
  HTTPClient http;
  if (http.begin(client, url)) {
    const int response = http.GET();
    if (response <= 0) {
      Serial.printf("ERROR: ThingSpeak request failed: %s\n",
                    http.errorToString(response).c_str());
    } else if (response == 200) {
      const String entryId = http.getString();
      if (entryId.toInt() > 0) {
        Serial.printf("ThingSpeak update accepted as entry %s.\n",
                      entryId.c_str());
      } else {
        Serial.println(
            "ERROR: ThingSpeak did not accept the update (entry ID was 0).");
      }
    } else {
      Serial.printf("ERROR: ThingSpeak returned HTTP %d.\n", response);
    }
    http.end();
  } else {
    Serial.println("ERROR: Could not start ThingSpeak HTTP request.");
  }
  if (disconnectAfterUpload) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
#else
  (void)readings;
  (void)pumpSeconds;
#endif
}

void runCycle(bool demoPulseAllowed) {
  DateTime now(2000, 1, 1, 0, 0, 0);
  const bool haveTime = getRtcTime(now);
  if (haveTime) {
    const uint32_t today = dateKey(now);
    if (rtcPumpDate != today) {
      rtcPumpDate = today;
      rtcDailyPumpSeconds = 0;
    }
  }

  CycleReadings readings = readAllSensors();
  String notes = pendingDemoNote;
  pendingDemoNote = "";

  const uint16_t pumpSeconds =
      decideAndWater(readings, notes, demoPulseAllowed);
#if ENABLE_LOCAL_API
  latestReadings = readings;
  latestReadingTime = now;
  latestReadingHasTime = haveTime;
  latestPumpSeconds = pumpSeconds;
  ++latestEntryId;
#endif
  if (!DEMO_MODE) {
    maybeTakeScheduledPhoto(now, haveTime, notes);
  }
  logCycle(readings, now, haveTime, pumpSeconds, notes);
  showReadings(readings);
  delay(3000);
  sendThingSpeak(readings, pumpSeconds);

  Serial.printf("Cycle complete. Pump=%u s, notes=%s\n",
                pumpSeconds, notes.c_str());
}

void initializeHardware() {
  Serial.begin(115200);
  delay(100);

  initializeRtcState();
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis(static_cast<gpio_num_t>(PUMP_PIN));
  gpio_hold_dis(static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN));

  pinMode(PUMP_PIN, OUTPUT);
  pinMode(CAMERA_TRIGGER_PIN, OUTPUT);
  digitalWrite(PUMP_PIN, LOW);
  digitalWrite(CAMERA_TRIGGER_PIN, LOW);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  if (DEMO_MODE) {
    attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), onDemoButtonPress,
                    FALLING);
  }

  analogReadResolution(12);
  analogSetPinAttenuation(MOISTURE_PIN, ADC_11db);
  analogSetPinAttenuation(PH_PIN, ADC_11db);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  oledAvailable = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS);
  if (oledAvailable) {
    display.clearDisplay();
    display.display();
  } else {
    Serial.println("ERROR: SSD1306 OLED initialization failed.");
  }

  dht.begin();
  rtcAvailable = rtc.begin();
  if (!rtcAvailable) {
    Serial.println("ERROR: DS3231 not found; pump will be inhibited.");
  } else if (rtc.lostPower()) {
    Serial.println("WARNING: RTC lost power; setting compile-time clock.");
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }

  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  sdAvailable = SD.begin(SD_CS_PIN, SPI);
  if (!sdAvailable) {
    Serial.println("ERROR: Main-board SD card initialization failed.");
  }

}

void enterDeepSleep() {
  digitalWrite(PUMP_PIN, LOW);
  digitalWrite(CAMERA_TRIGGER_PIN, LOW);
  if (oledAvailable) {
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  }
  gpio_hold_en(static_cast<gpio_num_t>(PUMP_PIN));
  gpio_hold_en(static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN));
  gpio_deep_sleep_hold_en();
  esp_sleep_enable_timer_wakeup(
      static_cast<uint64_t>(SLEEP_MINUTES) * 60ULL * 1000000ULL);
  Serial.println("Sleeping for 15 minutes.");
  Serial.flush();
  esp_deep_sleep_start();
}

void setup() {
  initializeHardware();
#if ENABLE_LOCAL_API
  startLocalApi();
#endif
  if (!DEMO_MODE) {
    runCycle(true);
#if ENABLE_LOCAL_API
    lastLocalCycleMs = millis();
#else
    enterDeepSleep();
#endif
  }
}

void loop() {
#if ENABLE_LOCAL_API
  localApiServer.handleClient();
  if (!DEMO_MODE) {
    if (millis() - lastLocalCycleMs >= LOCAL_CYCLE_INTERVAL_MS) {
      runCycle(true);
      lastLocalCycleMs = millis();
    }
    delay(2);
    return;
  }
#endif
  if (!DEMO_MODE) {
    return;
  }
  const uint32_t cycleStart = millis();
  handleDemoButton();
  const bool cooldownElapsed =
      lastDemoPumpMs == 0 || millis() - lastDemoPumpMs >= DEMO_COOLDOWN_MS;
  runCycle(cooldownElapsed);

  while (millis() - cycleStart < DEMO_CYCLE_MS) {
#if ENABLE_LOCAL_API
    localApiServer.handleClient();
#endif
    handleDemoButton();
    delay(20);
  }
}
