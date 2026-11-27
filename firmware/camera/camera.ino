/*
  AI-Thinker ESP32-CAM single-photo camera

  Assumptions:
  - The main ESP32 drives camera GPIO13 HIGH for 300 ms to wake this board.
  - GPIO13 has an external/internal low bias while the main board sleeps.
  1-bit SD_MMC uses the standard AI-Thinker ESP32-CAM pin configuration.
  - The flash LED (GPIO4) remains off; photos use available ambient light.
  - The camera module has PSRAM when UXGA capture is desired.
*/

#include <Arduino.h>
#include "esp_camera.h"
#include "SD_MMC.h"
#include <Preferences.h>
#include "esp_sleep.h"
#include "driver/gpio.h"

// --------------------------- User settings ---------------------------
const uint8_t CAMERA_TRIGGER_PIN = 13;
const uint8_t CAMERA_PWDN_PIN = 32;
const uint8_t FLASH_LED_PIN = 4;
const char PREFERENCES_NAMESPACE[] = "irrigator";
const char PHOTO_COUNTER_KEY[] = "photo_count";
const char SD_MOUNT_POINT[] = "/sdcard";

// AI-Thinker ESP32-CAM camera pins.
camera_config_t cameraConfig;

void configureCameraPins() {
  cameraConfig.ledc_channel = LEDC_CHANNEL_0;
  cameraConfig.ledc_timer = LEDC_TIMER_0;
  cameraConfig.pin_d0 = 5;
  cameraConfig.pin_d1 = 18;
  cameraConfig.pin_d2 = 19;
  cameraConfig.pin_d3 = 21;
  cameraConfig.pin_d4 = 36;
  cameraConfig.pin_d5 = 39;
  cameraConfig.pin_d6 = 34;
  cameraConfig.pin_d7 = 35;
  cameraConfig.pin_xclk = 0;
  cameraConfig.pin_pclk = 22;
  cameraConfig.pin_vsync = 25;
  cameraConfig.pin_href = 23;
  cameraConfig.pin_sscb_sda = 26;
  cameraConfig.pin_sscb_scl = 27;
  cameraConfig.pin_pwdn = CAMERA_PWDN_PIN;
  cameraConfig.pin_reset = -1;
  cameraConfig.xclk_freq_hz = 20000000;
  cameraConfig.pixel_format = PIXFORMAT_JPEG;
  cameraConfig.frame_size = FRAMESIZE_SVGA;
  cameraConfig.jpeg_quality = 10;
  cameraConfig.fb_count = 2;
  cameraConfig.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  cameraConfig.fb_location = CAMERA_FB_IN_PSRAM;
}

void configureCameraResolution() {
  if (psramFound()) {
    cameraConfig.frame_size = FRAMESIZE_UXGA;
    cameraConfig.fb_location = CAMERA_FB_IN_PSRAM;
    Serial.println("PSRAM found: using UXGA camera resolution.");
  } else {
    cameraConfig.frame_size = FRAMESIZE_SVGA;
    cameraConfig.fb_location = CAMERA_FB_IN_DRAM;
    cameraConfig.fb_count = 1;
    Serial.println("No PSRAM: using SVGA camera resolution.");
  }
}

bool initializeCamera() {
  configureCameraPins();
  configureCameraResolution();
  const esp_err_t result = esp_camera_init(&cameraConfig);
  if (result != ESP_OK) {
    Serial.printf("ERROR: Camera initialization failed (0x%x).\n", result);
    return false;
  }
  sensor_t *sensor = esp_camera_sensor_get();
  if (sensor == nullptr) {
    Serial.println("ERROR: Camera sensor handle is unavailable.");
    return false;
  }
  sensor->set_framesize(sensor, cameraConfig.frame_size);
  return true;
}

bool discardExposureFrames() {
  for (uint8_t frameNumber = 0; frameNumber < 4; ++frameNumber) {
    camera_fb_t *frame = esp_camera_fb_get();
    if (frame == nullptr) {
      Serial.printf("ERROR: Failed to discard exposure frame %u.\n",
                    frameNumber + 1);
      return false;
    }
    esp_camera_fb_return(frame);
    delay(100);
  }
  return true;
}

uint32_t nextPhotoNumber() {
  Preferences preferences;
  if (!preferences.begin(PREFERENCES_NAMESPACE, false)) {
    Serial.println("ERROR: Could not open Preferences for photo counter.");
    return 0;
  }
  const uint32_t count =
      preferences.getUInt(PHOTO_COUNTER_KEY, 0) + 1;
  const size_t written = preferences.putUInt(PHOTO_COUNTER_KEY, count);
  preferences.end();
  if (written != sizeof(uint32_t)) {
    Serial.println("ERROR: Could not save photo counter.");
    return 0;
  }
  return count;
}

bool savePhoto() {
  camera_fb_t *frame = esp_camera_fb_get();
  if (frame == nullptr) {
    Serial.println("ERROR: Could not capture JPEG frame.");
    return false;
  }

  const uint32_t photoNumber = nextPhotoNumber();
  if (photoNumber == 0) {
    esp_camera_fb_return(frame);
    return false;
  }

  char filename[32];
  snprintf(filename, sizeof(filename), "%s/photo_%04lu.jpg",
           SD_MOUNT_POINT, static_cast<unsigned long>(photoNumber));
  File photo = SD_MMC.open(filename, FILE_WRITE);
  if (!photo) {
    Serial.printf("ERROR: Could not open %s for writing.\n", filename);
    esp_camera_fb_return(frame);
    return false;
  }

  const size_t expectedBytes = frame->len;
  const size_t bytesWritten = photo.write(frame->buf, expectedBytes);
  photo.close();
  esp_camera_fb_return(frame);
  if (bytesWritten != expectedBytes) {
    Serial.printf("ERROR: Incomplete write for %s.\n", filename);
    return false;
  }
  Serial.printf("Saved %s (%u bytes).\n", filename,
                static_cast<unsigned>(bytesWritten));
  return true;
}

void powerDownCamera() {
  digitalWrite(FLASH_LED_PIN, LOW);
  esp_camera_deinit();
  pinMode(CAMERA_PWDN_PIN, OUTPUT);
  digitalWrite(CAMERA_PWDN_PIN, HIGH);
  gpio_hold_en(static_cast<gpio_num_t>(CAMERA_PWDN_PIN));
  gpio_deep_sleep_hold_en();
}

void enterCameraSleep() {
  pinMode(CAMERA_TRIGGER_PIN, INPUT);
  gpio_pulldown_en(static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN));
  gpio_pullup_dis(static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN));
  esp_sleep_enable_ext0_wakeup(
      static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN), 1);
  Serial.println("Camera sleeping until GPIO13 goes HIGH.");
  Serial.flush();
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  delay(100);
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis(static_cast<gpio_num_t>(CAMERA_PWDN_PIN));
  pinMode(FLASH_LED_PIN, OUTPUT);
  digitalWrite(FLASH_LED_PIN, LOW);
  pinMode(CAMERA_TRIGGER_PIN, INPUT);
  gpio_pulldown_en(static_cast<gpio_num_t>(CAMERA_TRIGGER_PIN));

  const bool cameraReady = initializeCamera();
  if (cameraReady && discardExposureFrames()) {
    if (!SD_MMC.begin(SD_MOUNT_POINT, true)) {
      Serial.println("ERROR: SD_MMC initialization failed in 1-bit mode.");
    } else if (!savePhoto()) {
      Serial.println("ERROR: Photo capture/save did not complete.");
    }
    SD_MMC.end();
  }

  powerDownCamera();
  enterCameraSleep();
}

void loop() {
  // Deep sleep is entered from setup; this function is not normally reached.
}
