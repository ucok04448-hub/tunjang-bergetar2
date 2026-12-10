/*
 * ============================================================================
 * PROYEK PENELITIAN:
 * "Development of a Railway Obstacle Detection System Powered by an
 *  Integrated Vibration Energy Harvester for Enhanced Railway Safety"
 * ============================================================================
 * NODE TRACKSIDE ULTRA-HEMAT DAYA (ESP32 + MPU6050 + LoRa SX1278)
 *
 * URUTAN ALIRAN KOMPONEN:
 * 1. Vibration Energy Harvester (Piezoelectric / Electromagnetic + PMIC/Rectifier)
 * 2. Superkapasitor (Penyimpan Daya + Pembacaan Tegangan ADC)
 * 3. Mikrokontroler (ESP32 - Deep Sleep & RTC Memory)
 * 4. Accelerometer (MPU6050 - Pembacaan Kemiringan Pitch/Roll + Interrupt INT)
 * 5. Transmitter Module (LoRa SX1278 - Dikontrol Load Switch MOSFET)
 *
 * PRINSIP HEMAT DAYA MAKSIMAL:
 * - Modul Transmitter (LoRa) dimatikan total (0 mA) menggunakan MOSFET
 *   load switch saat tidak ada pengiriman data.
 * - Transmisi data HANYA dilakukan apabila:
 *   1. Terjadi perubahan kemiringan melebihi deadband (|ΔPitch| atau |ΔRoll| >= TILT_DELTA_THRESHOLD)
 *   2. Terjadi perubahan level peringatan (NORMAL <-> WASPADA <-> BAHAYA)
 *   3. Booting pertama kali (inisialisasi baseline & lapor status awal)
 * - Jika tidak ada perubahan kemiringan yang signifikan, ESP32 langsung
 *   kembali ke Deep Sleep tanpa menyalakan modul Transmitter sama sekali.
 * ============================================================================
 */

#include <Wire.h>
#include <SPI.h>
#include <LoRa.h>
#include <math.h>
#include "esp_sleep.h"

// ---------------------- KONFIGURASI IDENTITAS NODE --------------------------
#define NODE_ID             "RAIL-NODE-01"
#define TRACK_LOCATION      "KM 12+400 Sektor A"

// ---------------------- KONFIGURASI PIN HARDWARE ----------------------------
// I2C Accelerometer (MPU6050)
#define PIN_I2C_SDA         21
#define PIN_I2C_SCL         22
#define PIN_ACCEL_INT       33  // Pin INT MPU6050 -> RTC GPIO (EXT0 Wakeup)

// Sensor Tegangan Superkapasitor (via Voltage Divider R1=100k, R2=100k -> faktor 2.0)
#define PIN_SUPERCAP_ADC    34
#define ADC_DIVIDER_RATIO   2.0f
#define ADC_REF_VOLTAGE     3.3f

// Load Switch (P-MOSFET / Logic Switch) untuk memutus daya ke Transmitter
#define PIN_TX_POWER_EN     25  // HIGH = Transmitter ON, LOW = Transmitter OFF (atau sesuaikan MOSFET)
#define TX_POWER_ACTIVE     HIGH
#define TX_POWER_OFF        LOW

// Pin SPI LoRa SX1278
#define PIN_LORA_SS         5
#define PIN_LORA_RST        14
#define PIN_LORA_DIO0       26
#define LORA_FREQ           433E6  // 433 MHz (sesuaikan modul: 433E6 / 868E6 / 915E6)

// ---------------------- PARAMETER AMBANG BATAS (DERAJAT) --------------------
// 3 Tingkatan Peringatan berdasarkan deviasi kemiringan dari baseline
#define THRESHOLD_WASPADA   2.0f   // >= 2.0 deg -> WASPADA
#define THRESHOLD_BAHAYA    5.0f   // >= 5.0 deg -> BAHAYA

// Deadband perubahan kemiringan untuk memicu transmisi (Hemat Daya Maksimal)
// Jika selisih sudut terhadap transmisi terakhir < nilai ini DAN status sama -> TIDAK TRANSMIT
#define TILT_CHANGE_DEADBAND 0.75f // derajat

// Proteksi Superkapasitor (Brownout & Energy-Aware Guard)
#define VCAP_MIN_TX         2.60f  // Minimum volt untuk menyalakan RF TX normal
#define VCAP_EMERGENCY_TX   2.20f  // Minimum volt khusus status BAHAYA darurat

// Interval sleep pengecekan berkala (jika tidak dibangunkan oleh interrupt accelerometer)
#define SLEEP_CHECK_SEC     10     // 10 detik (ultra-low power ~10 uA saat deep sleep)

// ---------------------- ALAMAT REGISTER MPU6050 -----------------------------
#define MPU6050_ADDR        0x68
#define MPU_REG_PWR_MGMT_1  0x6B
#define MPU_REG_ACCEL_CFG   0x1C
#define MPU_REG_MOT_THR     0x1F
#define MPU_REG_MOT_DUR     0x20
#define MPU_REG_INT_PIN_CFG 0x37
#define MPU_REG_INT_ENABLE  0x38
#define MPU_REG_ACCEL_XOUT  0x3B

// ---------------------- STATUS PERINGATAN -----------------------------------
enum AlertStatus : uint8_t {
  STATUS_NORMAL  = 0,
  STATUS_WASPADA = 1,
  STATUS_BAHAYA  = 2
};

// ---------------------- VARIABEL RTC MEMORY (BERTAHAN SAAT DEEP SLEEP) ------
RTC_DATA_ATTR bool        rtcInitialized       = false;
RTC_DATA_ATTR float       baselinePitch        = 0.0f;
RTC_DATA_ATTR float       baselineRoll         = 0.0f;
RTC_DATA_ATTR float       lastTxPitch          = 0.0f;
RTC_DATA_ATTR float       lastTxRoll           = 0.0f;
RTC_DATA_ATTR uint8_t     lastTxStatus         = STATUS_NORMAL;
RTC_DATA_ATTR uint32_t    txSentCount          = 0;
RTC_DATA_ATTR uint32_t    txSkippedCount       = 0;

// ---------------------- FUNGSI BANTU ----------------------------------------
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
  if (Wire.endTransmission() != 0) {
    return false;
  }

  // Bangunkan MPU6050, gunakan internal 8MHz oscillator
  writeMPU(MPU_REG_PWR_MGMT_1, 0x00);
  delay(10);
  // Range +/- 2g untuk resolusi kemiringan maksimal (16384 LSB/g)
  writeMPU(MPU_REG_ACCEL_CFG, 0x00);

  if (configureWakeOnMotion) {
    // Konfigurasi Wake-On-Motion Interrupt agar ESP32 langsung bangun saat ada getaran/miring
    writeMPU(MPU_REG_MOT_THR, 4);      // Threshold gerakan (~8 mg)
    writeMPU(MPU_REG_MOT_DUR, 2);      // Durasi minimal (2 ms)
    writeMPU(MPU_REG_INT_PIN_CFG, 0x80); // Active LOW interrupt
    writeMPU(MPU_REG_INT_ENABLE, 0x40);  // Enable Motion Detection Interrupt
  }
  return true;
}

bool readAccelerometerAngles(float &pitchDeg, float &rollDeg, float &totalG) {
  const int SAMPLES = 5;
  float sumAx = 0, sumAy = 0, sumAz = 0;

  for (int i = 0; i < SAMPLES; i++) {
    Wire.beginTransmission(MPU6050_ADDR);
    Wire.write(MPU_REG_ACCEL_XOUT);
    if (Wire.endTransmission(false) != 0) return false;

    Wire.requestFrom((uint8_t)MPU6050_ADDR, (uint8_t)6, (uint8_t)true);
    if (Wire.available() < 6) return false;

    int16_t rawX = (Wire.read() << 8) | Wire.read();
    int16_t rawY = (Wire.read() << 8) | Wire.read();
    int16_t rawZ = (Wire.read() << 8) | Wire.read();

    sumAx += rawX / 16384.0f;
    sumAy += rawY / 16384.0f;
    sumAz += rawZ / 16384.0f;
    delay(4);
  }

  float ax = sumAx / SAMPLES;
  float ay = sumAy / SAMPLES;
  float az = sumAz / SAMPLES;

  totalG   = sqrtf(ax * ax + ay * ay + az * az);
  pitchDeg = atan2f(ax, sqrtf(ay * ay + az * az)) * 180.0f / PI;
  rollDeg  = atan2f(ay, sqrtf(ax * ax + az * az)) * 180.0f / PI;
  return true;
}

float readSupercapacitorVoltage() {
  uint32_t sumAdc = 0;
  for (int i = 0; i < 8; i++) {
    sumAdc += analogRead(PIN_SUPERCAP_ADC);
    delay(2);
  }
  float avgAdc = sumAdc / 8.0f;
  float vPin   = (avgAdc / 4095.0f) * ADC_REF_VOLTAGE;
  return vPin * ADC_DIVIDER_RATIO;
}

uint8_t evaluateAlertStatus(float deltaTilt) {
  if (deltaTilt >= THRESHOLD_BAHAYA)  return STATUS_BAHAYA;
  if (deltaTilt >= THRESHOLD_WASPADA) return STATUS_WASPADA;
  return STATUS_NORMAL;
}

bool transmitLoRaPacket(float pitch, float roll, float deltaTilt, float vCap,
                        uint8_t status, const char* reason) {
  // 1. Nyalakan modul Transmitter via Load Switch MOSFET
  digitalWrite(PIN_TX_POWER_EN, TX_POWER_ACTIVE);
  delay(20); // Stabilisasi daya superkapasitor ke modul LoRa

  SPI.begin(18, 19, 23, PIN_LORA_SS);
  LoRa.setPins(PIN_LORA_SS, PIN_LORA_RST, PIN_LORA_DIO0);

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("[TX] Gagal inisialisasi LoRa!");
    digitalWrite(PIN_TX_POWER_EN, TX_POWER_OFF);
    return false;
  }

  // Optimasi daya LoRa (TX Power 14 dBm cukup untuk jarak ratusan meter - km, hemat arus)
  LoRa.setTxPower(14);
  LoRa.setSpreadingFactor(7);

  // Format payload JSON ringkas agar mudah diparsing Gateway -> Website
  String payload = "{";
  payload += "\"id\":\"" + String(NODE_ID) + "\",";
  payload += "\"loc\":\"" + String(TRACK_LOCATION) + "\",";
  payload += "\"pitch\":" + String(pitch, 2) + ",";
  payload += "\"roll\":" + String(roll, 2) + ",";
  payload += "\"delta\":" + String(deltaTilt, 2) + ",";
  payload += "\"vcap\":" + String(vCap, 2) + ",";
  payload += "\"status\":\"" + String(statusToString(status)) + "\",";
  payload += "\"reason\":\"" + String(reason) + "\",";
  payload += "\"tx_count\":" + String(txSentCount + 1) + ",";
  payload += "\"saved_count\":" + String(txSkippedCount);
  payload += "}";

  LoRa.beginPacket();
  LoRa.print(payload);
  LoRa.endPacket(); // Blocking sampai TX selesai

  // 2. Segera tidurkan & matikan total modul Transmitter
  LoRa.sleep();
  LoRa.end();
  digitalWrite(PIN_TX_POWER_EN, TX_POWER_OFF);

  Serial.print("[TX] Terkirim: ");
  Serial.println(payload);
  return true;
}

void goToDeepSleep() {
  // Pastikan Transmitter benar-benar OFF sebelum tidur
  digitalWrite(PIN_TX_POWER_EN, TX_POWER_OFF);

  // Wakeup Source 1: Timer berkala
  esp_sleep_enable_timer_wakeup((uint64_t)SLEEP_CHECK_SEC * 1000000ULL);

  // Wakeup Source 2: Interrupt Accelerometer saat ada gerakan/kemiringan mendadak
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_ACCEL_INT, 0); // Active LOW

  Serial.println("[PWR] Masuk mode Deep Sleep (Transmitter OFF)...");
  Serial.flush();
  esp_deep_sleep_start();
}

// ---------------------- SETUP (DIJALANKAN TIAP BANGUN) ----------------------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_TX_POWER_EN, OUTPUT);
  digitalWrite(PIN_TX_POWER_EN, TX_POWER_OFF); // Default MATI demi hemat daya!
  pinMode(PIN_ACCEL_INT, INPUT_PULLUP);
  analogReadResolution(12);

  // Step 1 & 2: Baca tegangan Superkapasitor (hasil Energy Harvester)
  float vCap = readSupercapacitorVoltage();
  Serial.printf("\n[BOOT] V_supercap = %.2f V\n", vCap);

  // Step 4: Inisialisasi & baca Accelerometer
  bool firstBoot = !rtcInitialized;
  if (!initMPU6050(firstBoot)) {
    Serial.println("[ERR] Accelerometer MPU6050 tidak terdeteksi!");
    goToDeepSleep();
  }

  float pitch = 0, roll = 0, totalG = 1.0f;
  if (!readAccelerometerAngles(pitch, roll, totalG)) {
    Serial.println("[ERR] Gagal membaca data accelerometer!");
    goToDeepSleep();
  }

  // Kalibrasi baseline posisi rel saat pertama kali dinyalakan
  if (firstBoot) {
    baselinePitch = pitch;
    baselineRoll  = roll;
    lastTxPitch   = pitch;
    lastTxRoll    = roll;
    lastTxStatus  = STATUS_NORMAL;
    rtcInitialized = true;
    Serial.printf("[CAL] Baseline dikalibrasi: Pitch=%.2f, Roll=%.2f\n", baselinePitch, baselineRoll);
  }

  // Hitung deviasi kemiringan terhadap baseline rel
  float dPitchBase = fabsf(pitch - baselinePitch);
  float dRollBase  = fabsf(roll - baselineRoll);
  float deltaFromBaseline = sqrtf(dPitchBase * dPitchBase + dRollBase * dRollBase);

  // Hitung perubahan kemiringan terhadap data yang TERAKHIR dikirim
  float dPitchLast = fabsf(pitch - lastTxPitch);
  float dRollLast  = fabsf(roll - lastTxRoll);
  float deltaFromLastTx = fmaxf(dPitchLast, dRollLast);

  uint8_t currentStatus = evaluateAlertStatus(deltaFromBaseline);

  Serial.printf("[SENS] Pitch=%.2f Roll=%.2f | DeltaBase=%.2f deg | DeltaLastTX=%.2f deg | Status=%s\n",
                pitch, roll, deltaFromBaseline, deltaFromLastTx, statusToString(currentStatus));

  // ---------------------- LOGIKA TRANSMISI HEMAT DAYA -----------------------
  // Transmisi HANYA dilakukan jika ada perubahan kemiringan atau status berubah
  bool shouldTransmit = false;
  const char* txReason = "";

  if (firstBoot) {
    shouldTransmit = true;
    txReason = "BOOT_INIT";
  } else if (currentStatus != lastTxStatus) {
    shouldTransmit = true;
    txReason = "STATUS_CHANGE";
  } else if (deltaFromLastTx >= TILT_CHANGE_DEADBAND) {
    shouldTransmit = true;
    txReason = "TILT_CHANGE";
  }

  if (shouldTransmit) {
    // Cek kecukupan daya superkapasitor sebelum menyalakan RF Transmitter
    float minReqV = (currentStatus == STATUS_BAHAYA) ? VCAP_EMERGENCY_TX : VCAP_MIN_TX;
    if (vCap >= minReqV) {
      if (transmitLoRaPacket(pitch, roll, deltaFromBaseline, vCap, currentStatus, txReason)) {
        lastTxPitch  = pitch;
        lastTxRoll   = roll;
        lastTxStatus = currentStatus;
        txSentCount++;
      }
    } else {
      Serial.printf("[PWR] V_supercap (%.2fV) di bawah batas aman (%.2fV). Menunggu panen getaran!\n",
                    vCap, minReqV);
    }
  } else {
    // Tidak ada perubahan kemiringan -> HEMAT DAYA MAKSIMAL!
    txSkippedCount++;
    Serial.printf("[SAVE] Tidak ada perubahan kemiringan (< %.2f deg). TX dilewati! (Dihemat: %lu kali)\n",
                  TILT_CHANGE_DEADBAND, (unsigned long)txSkippedCount);
  }

  // Kembali ke Deep Sleep segera
  goToDeepSleep();
}

void loop() {
  // Tidak digunakan karena seluruh siklus berjalan berbasis Wake-up -> Evaluasi -> Deep Sleep
}
