/*
 * ============================================================================
 * PROYEK PENELITIAN:
 * "Development of a Railway Obstacle Detection System Powered by an
 *  Integrated Vibration Energy Harvester for Enhanced Railway Safety"
 * ============================================================================
 * ALTERNATIF NODE LANGSUNG KE WEBSITE VIA WI-FI (ESP32 + MPU6050 + HTTP POST)
 * Gunakan file ini jika ingin ESP32 mengirim langsung ke Website Pemantauan
 * tanpa melalui Gateway LoRa terpisah (misal saat pengujian lab / hotspot).
 *
 * URUTAN KOMPONEN:
 * Energy Harvester -> Superkapasitor -> Mikrokontroler (ESP32)
 * -> Accelerometer (MPU6050) -> Transmitter Module (Wi-Fi Radio Internal)
 *
 * PRINSIP HEMAT DAYA MAKSIMAL:
 * - Wi-Fi Radio (Transmitter) dalam keadaan MATI TOTAL (WIFI_OFF) saat boot.
 * - Wi-Fi HANYA dinyalakan dan melakukan HTTP POST jika terdapat perubahan
 *   kemiringan (>= TILT_CHANGE_DEADBAND) atau perubahan status (Normal/Waspada/Bahaya).
 * ============================================================================
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <math.h>
#include "esp_sleep.h"
#include "esp_wifi.h"

// ---------------------- KONFIGURASI WI-FI & SERVER --------------------------
const char* WIFI_SSID       = "NAMA_WIFI_ANDA";
const char* WIFI_PASSWORD   = "PASSWORD_WIFI_ANDA";
// Ganti IP di bawah dengan IP komputer yang menjalankan Website/Server
const char* SERVER_URL      = "http://192.168.1.100:8080/api/telemetry";

#define NODE_ID             "RAIL-NODE-01"
#define TRACK_LOCATION      "KM 12+400 Sektor A"

// ---------------------- KONFIGURASI PIN HARDWARE ----------------------------
#define PIN_I2C_SDA         21
#define PIN_I2C_SCL         22
#define PIN_ACCEL_INT       33
#define PIN_SUPERCAP_ADC    34
#define ADC_DIVIDER_RATIO   2.0f
#define ADC_REF_VOLTAGE     3.3f

// ---------------------- PARAMETER KEMIRINGAN & DAYA -------------------------
#define THRESHOLD_WASPADA   2.0f   // >= 2.0 deg -> WASPADA
#define THRESHOLD_BAHAYA    5.0f   // >= 5.0 deg -> BAHAYA
#define TILT_CHANGE_DEADBAND 0.75f // Perubahan minimal (deg) agar TX aktif
#define VCAP_MIN_TX         2.75f  // Wi-Fi butuh arus puncak lebih tinggi dari LoRa
#define SLEEP_CHECK_SEC     10

#define MPU6050_ADDR        0x68
#define MPU_REG_PWR_MGMT_1  0x6B
#define MPU_REG_ACCEL_CFG   0x1C
#define MPU_REG_MOT_THR     0x1F
#define MPU_REG_MOT_DUR     0x20
#define MPU_REG_INT_PIN_CFG 0x37
#define MPU_REG_INT_ENABLE  0x38
#define MPU_REG_ACCEL_XOUT  0x3B

enum AlertStatus : uint8_t {
  STATUS_NORMAL  = 0,
  STATUS_WASPADA = 1,
  STATUS_BAHAYA  = 2
};

RTC_DATA_ATTR bool     rtcInitialized = false;
RTC_DATA_ATTR float    baselinePitch  = 0.0f;
RTC_DATA_ATTR float    baselineRoll   = 0.0f;
RTC_DATA_ATTR float    lastTxPitch    = 0.0f;
RTC_DATA_ATTR float    lastTxRoll     = 0.0f;
RTC_DATA_ATTR uint8_t  lastTxStatus   = STATUS_NORMAL;
RTC_DATA_ATTR uint32_t txSentCount    = 0;
RTC_DATA_ATTR uint32_t txSkippedCount = 0;

const char* statusToString(uint8_t s) {
  switch (s) {
    case STATUS_WASPADA: return "WASPADA";
    case STATUS_BAHAYA:  return "BAHAYA";
    default:             return "NORMAL";
  }
}

void writeMPU(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission(true);
}

bool initMPU6050(bool configureWakeOnMotion) {
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.beginTransmission(MPU6050_ADDR);
  if (Wire.endTransmission() != 0) return false;

  writeMPU(MPU_REG_PWR_MGMT_1, 0x00);
  delay(10);
  writeMPU(MPU_REG_ACCEL_CFG, 0x00);

  if (configureWakeOnMotion) {
    writeMPU(MPU_REG_MOT_THR, 4);
    writeMPU(MPU_REG_MOT_DUR, 2);
    writeMPU(MPU_REG_INT_PIN_CFG, 0x80);
    writeMPU(MPU_REG_INT_ENABLE, 0x40);
  }
  return true;
}

bool readAccelerometerAngles(float &pitchDeg, float &rollDeg) {
  float sumAx = 0, sumAy = 0, sumAz = 0;
  for (int i = 0; i < 5; i++) {
    Wire.beginTransmission(MPU6050_ADDR);
    Wire.write(MPU_REG_ACCEL_XOUT);
    if (Wire.endTransmission(false) != 0) return false;

    Wire.requestFrom((uint8_t)MPU6050_ADDR, (uint8_t)6, (uint8_t)true);
    if (Wire.available() < 6) return false;

    int16_t rx = (Wire.read() << 8) | Wire.read();
    int16_t ry = (Wire.read() << 8) | Wire.read();
    int16_t rz = (Wire.read() << 8) | Wire.read();

    sumAx += rx / 16384.0f;
    sumAy += ry / 16384.0f;
    sumAz += rz / 16384.0f;
    delay(4);
  }
  float ax = sumAx / 5.0f;
  float ay = sumAy / 5.0f;
  float az = sumAz / 5.0f;

  pitchDeg = atan2f(ax, sqrtf(ay * ay + az * az)) * 180.0f / PI;
  rollDeg  = atan2f(ay, sqrtf(ax * ax + az * az)) * 180.0f / PI;
  return true;
}

float readSupercapVoltage() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) {
    sum += analogRead(PIN_SUPERCAP_ADC);
    delay(2);
  }
  return ((sum / 8.0f) / 4095.0f) * ADC_REF_VOLTAGE * ADC_DIVIDER_RATIO;
}

bool transmitViaWiFi(float pitch, float roll, float deltaTilt, float vCap,
                     uint8_t status, const char* reason) {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long tStart = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - tStart) < 7000) {
    delay(100);
  }

  bool success = false;
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(SERVER_URL);
    http.addHeader("Content-Type", "application/json");

    String json = "{";
    json += "\"id\":\"" + String(NODE_ID) + "\",";
    json += "\"loc\":\"" + String(TRACK_LOCATION) + "\",";
    json += "\"pitch\":" + String(pitch, 2) + ",";
    json += "\"roll\":" + String(roll, 2) + ",";
    json += "\"delta\":" + String(deltaTilt, 2) + ",";
    json += "\"vcap\":" + String(vCap, 2) + ",";
    json += "\"status\":\"" + String(statusToString(status)) + "\",";
    json += "\"reason\":\"" + String(reason) + "\",";
    json += "\"tx_count\":" + String(txSentCount + 1) + ",";
    json += "\"saved_count\":" + String(txSkippedCount);
    json += "}";

    int code = http.POST(json);
    success = (code >= 200 && code < 300);
    Serial.printf("[TX-WiFi] HTTP %d | %s\n", code, json.c_str());
    http.end();
  } else {
    Serial.println("[TX-WiFi] Timeout koneksi Wi-Fi!");
  }

  // Matikan radio Wi-Fi total untuk menghemat energi superkapasitor
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  esp_wifi_stop();
  return success;
}

void goToDeepSleep() {
  WiFi.mode(WIFI_OFF);
  esp_sleep_enable_timer_wakeup((uint64_t)SLEEP_CHECK_SEC * 1000000ULL);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_ACCEL_INT, 0);
  Serial.flush();
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_OFF); // Pastikan transmitter mati saat awal bangun
  pinMode(PIN_ACCEL_INT, INPUT_PULLUP);
  analogReadResolution(12);

  float vCap = readSupercapVoltage();
  bool firstBoot = !rtcInitialized;

  if (!initMPU6050(firstBoot)) {
    goToDeepSleep();
  }

  float pitch = 0, roll = 0;
  if (!readAccelerometerAngles(pitch, roll)) {
    goToDeepSleep();
  }

  if (firstBoot) {
    baselinePitch  = pitch;
    baselineRoll   = roll;
    lastTxPitch    = pitch;
    lastTxRoll     = roll;
    lastTxStatus   = STATUS_NORMAL;
    rtcInitialized = true;
  }

  float dPitchBase = fabsf(pitch - baselinePitch);
  float dRollBase  = fabsf(roll - baselineRoll);
  float deltaBase  = sqrtf(dPitchBase * dPitchBase + dRollBase * dRollBase);

  float dPitchLast = fabsf(pitch - lastTxPitch);
  float dRollLast  = fabsf(roll - lastTxRoll);
  float deltaLast  = fmaxf(dPitchLast, dRollLast);

  uint8_t currentStatus = STATUS_NORMAL;
  if (deltaBase >= THRESHOLD_BAHAYA)       currentStatus = STATUS_BAHAYA;
  else if (deltaBase >= THRESHOLD_WASPADA) currentStatus = STATUS_WASPADA;

  bool shouldTx = firstBoot || (currentStatus != lastTxStatus) || (deltaLast >= TILT_CHANGE_DEADBAND);
  const char* reason = firstBoot ? "BOOT_INIT" :
                       (currentStatus != lastTxStatus ? "STATUS_CHANGE" : "TILT_CHANGE");

  if (shouldTx) {
    if (vCap >= VCAP_MIN_TX) {
      if (transmitViaWiFi(pitch, roll, deltaBase, vCap, currentStatus, reason)) {
        lastTxPitch  = pitch;
        lastTxRoll   = roll;
        lastTxStatus = currentStatus;
        txSentCount++;
      }
    } else {
      Serial.printf("[PWR] Daya superkapasitor rendah (%.2fV), tunda TX.\n", vCap);
    }
  } else {
    txSkippedCount++;
    Serial.printf("[SAVE] Kemiringan stabil (delta %.2f deg). TX dilewati (%lu hemat).\n",
                  deltaLast, (unsigned long)txSkippedCount);
  }

  goToDeepSleep();
}

void loop() {}
