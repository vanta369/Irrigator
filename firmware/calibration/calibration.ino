/*
  Sensor calibration helper — ESP32 DevKit V1

  Assumptions:
  - GPIO34, GPIO35, and GPIO32 are connected to the same conditioned ADC
    outputs described by the main firmware. Never connect a 5 V sensor
    output directly to an ESP32 pin.
  - This prints ADC-pin millivolts; pH readings include the effect of the
    pH board's 10k/20k divider.
*/

#include <Arduino.h>
#include <DHT.h>

// --------------------------- User settings ---------------------------
const uint8_t MOISTURE_PIN = 34;
const uint8_t PH_PIN = 35;
const uint8_t BATTERY_PIN = 32;
const uint8_t DHT_PIN = 4;
const float BATTERY_DIVIDER_RATIO = 5.5455f; // (100k + 22k) / 22k.

DHT dht(DHT_PIN, DHT21);

bool averageMillivolts(uint8_t pin, float &millivolts) {
  uint32_t total = 0;
  for (uint8_t sample = 0; sample < 32; ++sample) {
    total += analogReadMilliVolts(pin);
    delay(2);
  }
  millivolts = static_cast<float>(total) / 32.0f;
  return millivolts > 0.0f && millivolts < 3300.0f;
}

void printReading(const char *label, bool valid, float value,
                  uint8_t decimals) {
  Serial.print(label);
  if (valid) {
    Serial.print(value, decimals);
  } else {
    Serial.print("FAIL");
  }
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetPinAttenuation(MOISTURE_PIN, ADC_11db);
  analogSetPinAttenuation(PH_PIN, ADC_11db);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);
  dht.begin();

  Serial.println();
  Serial.println("Calibration steps:");
  Serial.println("1. Put the moisture probe in dry air; record Moisture mV as the 0% point.");
  Serial.println("2. Put the probe in water; record Moisture mV as the 100% point.");
  Serial.println("3. Put the pH probe in pH 7 buffer; record pH mV at GPIO35.");
  Serial.println("4. Rinse, then put the probe in pH 4 buffer; record pH mV at GPIO35.");
  Serial.println("Use these values in MOISTURE_AIR_MV, MOISTURE_WATER_MV, PH7_MV, and PH4_MV.");
}

void loop() {
  float moistureMv = 0.0f;
  float phMv = 0.0f;
  float batteryPinMv = 0.0f;
  const bool moistureValid = averageMillivolts(MOISTURE_PIN, moistureMv);
  const bool phValid = averageMillivolts(PH_PIN, phMv);
  const bool batteryValid = averageMillivolts(BATTERY_PIN, batteryPinMv);
  const float temperatureC = dht.readTemperature();
  const float humidityPct = dht.readHumidity();

  printReading("Moisture mV: ", moistureValid, moistureMv, 0);
  Serial.print(" | ");
  printReading("pH mV: ", phValid, phMv, 0);
  Serial.print(" | ");
  printReading("Battery pin mV: ", batteryValid, batteryPinMv, 0);
  Serial.print(" | ");
  printReading("Battery V: ", batteryValid,
                batteryPinMv * BATTERY_DIVIDER_RATIO / 1000.0f, 2);
  Serial.print(" | ");
  printReading("Temperature C: ", isfinite(temperatureC), temperatureC, 1);
  Serial.print(" | ");
  printReading("Humidity %: ", isfinite(humidityPct), humidityPct, 1);
  Serial.println();

  delay(1000);
}
