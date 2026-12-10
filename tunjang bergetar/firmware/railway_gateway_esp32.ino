/*
 * ============================================================================
 * GATEWAY PENERIMA LORA -> WEBSITE PEMANTAUAN PINTAR (ESP32 + LoRa SX1278)
 * ============================================================================
 * Gateway ini dipasang di stasiun / pos jaga (catu daya listrik tetap),
 * bertugas menerima paket LoRa dari node rel yang hemat daya, lalu meneruskan
 * datanya ke server Website Pemantauan Pintar melalui HTTP POST JSON.
 * ============================================================================
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <LoRa.h>

// ---------------------- KONFIGURASI WI-FI & SERVER --------------------------
const char* WIFI_SSID     = "NAMA_WIFI_STASIUN";
const char* WIFI_PASSWORD = "PASSWORD_WIFI_STASIUN";
const char* SERVER_URL    = "http://192.168.1.100:8080/api/telemetry";

// ---------------------- KONFIGURASI PIN LORA --------------------------------
#define PIN_LORA_SS       5
#define PIN_LORA_RST      14
#define PIN_LORA_DIO0     26
#define LORA_FREQ         433E6

void ensureWiFiConnected() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("[GW] Menghubungkan Wi-Fi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < 10000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? " Terhubung!" : " Gagal!");
}

void forwardToWebServer(const String& jsonPayload, int rssi) {
  ensureWiFiConnected();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[GW] Wi-Fi terputus, gagal forward ke server.");
    return;
  }

  // Sisipkan nilai RSSI sinyal LoRa ke JSON sebelum dikirim ke website
  String enriched = jsonPayload;
  int lastBrace = enriched.lastIndexOf('}');
  if (lastBrace > 0) {
    enriched = enriched.substring(0, lastBrace) + ",\"rssi\":" + String(rssi) + "}";
  }

  HTTPClient http;
  http.begin(SERVER_URL);
  http.addHeader("Content-Type", "application/json");
  int httpCode = http.POST(enriched);
  Serial.printf("[GW -> WEB] HTTP %d | Payload: %s\n", httpCode, enriched.c_str());
  http.end();
}

void setup() {
  Serial.begin(115200);
  ensureWiFiConnected();

  SPI.begin(18, 19, 23, PIN_LORA_SS);
  LoRa.setPins(PIN_LORA_SS, PIN_LORA_RST, PIN_LORA_DIO0);
  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("[GW] Gagal memulai modul LoRa SX1278!");
    while (true) delay(1000);
  }
  LoRa.setSpreadingFactor(7);
  Serial.println("[GW] Gateway Siap Menerima Paket Node Rel...");
}

void loop() {
  int packetSize = LoRa.parsePacket();
  if (packetSize) {
    String incoming = "";
    while (LoRa.available()) {
      incoming += (char)LoRa.read();
    }
    int rssi = LoRa.packetRssi();
    Serial.printf("[GW RX] RSSI=%d dBm | Data=%s\n", rssi, incoming.c_str());

    if (incoming.startsWith("{") && incoming.endsWith("}")) {
      forwardToWebServer(incoming, rssi);
    }
  }
}
