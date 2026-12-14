/*
 ==============================================================================
 Proyek: Smart Plant Dashboard (RPL IoT Project)
 File  : smart_plant.ino
 Target: ESP32 Dev Module / NodeMCU-32S
 Sensor: Capacitive Soil Moisture Sensor v1.2 / v2.0 (GPIO 34)
 Aktor : Modul Relay 1-Channel Active-LOW (GPIO 25) + Mini Water Pump 5V
 Server: Hostinger / XAMPP (Native PHP 8 + MySQL)
 Library: WiFi.h, HTTPClient.h, WiFiClientSecure.h (Bawaan ESP32 Arduino IDE)
 ==============================================================================
*/

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

// ============================================================================
// 1. PENGATURAN KONEKSI WI-FI & SERVER BACKEND
// ============================================================================
#if defined(__has_include) && __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

// Timeout HTTP request (ms) agar loop ESP32 tidak blocking saat server lambat/down
const uint16_t HTTP_TIMEOUT_MS = 5000;

// URL Endpoint API
String urlUpdateSensor = String(SERVER_BASE_URL) + "/update_sensor.php";
String urlGetStatus    = String(SERVER_BASE_URL) + "/get_status.php";

// ============================================================================
// 2. DEFINISI PIN HARDWARE ESP32
// ============================================================================
// PIN SENSOR TANAH: Gunakan pin ADC1 (GPIO 32, 33, 34, 35, 36, 39)
const int PIN_SOIL_SENSOR = 34; // Pin Analog AOUT Sensor ke GPIO 34

// PIN RELAY: Mengendalikan saklar pompa air
const int PIN_RELAY = 25; // Pin IN Modul Relay ke GPIO 25

// PIN LED INDIKATOR ON-BOARD: Indikator pompa aktif
const int PIN_LED_BUILDIN = 2; // LED bawaan ESP32 (GPIO 2)

// ============================================================================
// 3. KALIBRASI SENSOR KELEMBAPAN TANAH KAPASITIF
// ============================================================================
const int ADC_DRY = 2383; // Nilai ADC saat tanah kering (0%)
const int ADC_WET = 410;  // Nilai ADC saat tanah basah penuh (100%)

const float MOISTURE_THRESHOLD_AUTO = 35.0; // Jika < 35%, siram otomatis
const bool RELAY_ACTIVE_LOW = true;

// ============================================================================
// 4. VARIABEL SISTEM & INTERVAL PENGIRIMAN
// ============================================================================
String macAddress    = "";
String operatingMode = "AUTO"; // 'AUTO' atau 'MANUAL'
String pumpStatus    = "OFF";  // 'ON' atau 'OFF'
float currentMoisture = 0.0;

unsigned long lastSensorReadTime = 0;
const unsigned long INTERVAL_READ_SENSOR = 300;  // Baca sensor lokal tiap 0.3 detik

unsigned long lastSensorSendTime = 0;
const unsigned long INTERVAL_SEND_SENSOR = 5000; // Kirim data sensor tiap 5 detik

unsigned long lastStatusPollTime = 0;
const unsigned long INTERVAL_POLL_STATUS = 3000; // Cek perintah manual tiap 3 detik

bool lastAutoPumpOn   = false;
bool actualRelayState = false;

// ============================================================================
// FUNCTION DECLARATIONS (PROTOTYPES)
// ============================================================================
void connectToWiFi();
float readMoisturePercentage();
void sendSensorData(float moisture);
void checkServerStatus();
void controlPump(bool turnOn, bool force = false);
String extractJsonValue(String json, String key);

// ============================================================================
// SETUP FUNCTION
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println("\n========================================================");
  Serial.println("   SMART PLANT IOT - ESP32 WATERING SYSTEM");
  Serial.println("   Proyek Rekayasa Perangkat Lunak (RPL)");
  Serial.println("========================================================");

  // Matikan pompa pertama kali (Kondisi aman sejak detik pertama)
  controlPump(false, true);

  pinMode(PIN_LED_BUILDIN, OUTPUT);
  pinMode(PIN_SOIL_SENSOR, INPUT);
  digitalWrite(PIN_LED_BUILDIN, LOW);

  connectToWiFi();

  macAddress = WiFi.macAddress();
  Serial.print("[INFO] MAC Address ESP32: ");
  Serial.println(macAddress);
  Serial.println("[INFO] Sistem siap. Memulai loop monitoring...\n");
}

// ============================================================================
// MAIN LOOP FUNCTION
// ============================================================================
void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WARNING] Koneksi Wi-Fi terputus! Mencoba menghubungkan kembali...");
    connectToWiFi();
  }

  unsigned long currentMillis = millis();

  // 1. TUGAS A: BACA SENSOR SECARA REAL-TIME (Setiap 0.3 detik)
  if (currentMillis - lastSensorReadTime >= INTERVAL_READ_SENSOR) {
    lastSensorReadTime = currentMillis;
    currentMoisture = readMoisturePercentage();
  }

  // 2. TUGAS B: LOGIKA PENGENDALIAN AKTOR (RELAY POMPA AIR)
  if (operatingMode == "MANUAL") {
    controlPump(pumpStatus == "ON");
  } else {
    bool shouldPumpOn = (currentMoisture < MOISTURE_THRESHOLD_AUTO);
    controlPump(shouldPumpOn);

    if (shouldPumpOn != lastAutoPumpOn) {
      lastAutoPumpOn = shouldPumpOn;
      Serial.println(
          shouldPumpOn
              ? "[LOGIKA AUTO] Tanah kering (< 35%) -> Pompa NYALA!"
              : "[LOGIKA AUTO] Tanah cukup lembab (>= 35%) -> Pompa MATI!");
    }
  }

  // 3. TUGAS C: KIRIM DATA SENSOR KE SERVER (Setiap 5 detik)
  if (currentMillis - lastSensorSendTime >= INTERVAL_SEND_SENSOR) {
    lastSensorSendTime = currentMillis;
    lastStatusPollTime = currentMillis;

    Serial.println("\n--------------------------------------------------------");
    Serial.print("[SENSOR] Kelembapan Tanah Terbaca: ");
    Serial.print(currentMoisture, 1);
    Serial.println("%");

    sendSensorData(currentMoisture);
  }

  // 4. TUGAS D: CEK STATUS MANUAL DARI WEB DASHBOARD (Hanya saat mode MANUAL)
  if (operatingMode == "MANUAL" &&
      (currentMillis - lastStatusPollTime >= INTERVAL_POLL_STATUS)) {
    lastStatusPollTime = currentMillis;
    checkServerStatus();
  }

  delay(50);
}

// ============================================================================
// FUNGSI MEMBACA KELEMBAPAN TANAH (ADC Sampling & Konversi %)
// ============================================================================
float readMoisturePercentage() {
  long totalRaw = 0;
  const int sampleCount = 5;

  for (int i = 0; i < sampleCount; i++) {
    totalRaw += analogRead(PIN_SOIL_SENSOR);
    delay(10);
  }

  int avgRaw = totalRaw / sampleCount;
  if (avgRaw > ADC_DRY) avgRaw = ADC_DRY;
  if (avgRaw < ADC_WET) avgRaw = ADC_WET;

  float percentage =
      (float)(ADC_DRY - avgRaw) * 100.0 / (float)(ADC_DRY - ADC_WET);
  if (percentage < 0.0) percentage = 0.0;
  if (percentage > 100.0) percentage = 100.0;

  return percentage;
}

// ============================================================================
// FUNGSI MENGONTROL RELAY POMPA AIR (Open-Drain Cut-Off)
// ============================================================================
void controlPump(bool turnOn, bool force) {
  if (!force && actualRelayState == turnOn) {
    return;
  }
  actualRelayState = turnOn;

  if (RELAY_ACTIVE_LOW) {
    pinMode(PIN_RELAY, OUTPUT_OPEN_DRAIN);
    digitalWrite(PIN_RELAY, turnOn ? LOW : HIGH);
  } else {
    pinMode(PIN_RELAY, OUTPUT);
    digitalWrite(PIN_RELAY, turnOn ? HIGH : LOW);
  }
  digitalWrite(PIN_LED_BUILDIN, turnOn ? HIGH : LOW);
}

// ============================================================================
// HELPER INISIALISASI HTTP / HTTPS CLIENT DENGAN TIMEOUT
// ============================================================================
bool beginHttpRequest(HTTPClient &http, WiFiClient &plainClient,
                      WiFiClientSecure &secureClient, const String &url) {
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);

  if (url.startsWith("https://")) {
    if (ALLOW_INSECURE_TLS || strlen(ROOT_CA_CERT) == 0) {
      secureClient.setInsecure();
    } else {
      secureClient.setCACert(ROOT_CA_CERT);
    }
    return http.begin(secureClient, url);
  }

  return http.begin(plainClient, url);
}

// ============================================================================
// FUNGSI MENGIRIM DATA SENSOR KE BACKEND (HTTP/HTTPS POST)
// ============================================================================
void sendSensorData(float moisture) {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  HTTPClient http;
  if (!beginHttpRequest(http, plainClient, secureClient, urlUpdateSensor)) {
    Serial.println("[HTTP ERROR] Gagal menginisialisasi koneksi ke urlUpdateSensor.");
    return;
  }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-API-Key", DEVICE_API_KEY);

  String jsonPayload = "{\"mac_address\":\"" + macAddress +
                       "\",\"moisture_level\":" + String(moisture, 2) + "}";

  Serial.print("[HTTP POST] Mengirim ke: ");
  Serial.println(urlUpdateSensor);
  Serial.print("[PAYLOAD] ");
  Serial.println(jsonPayload);

  int httpResponseCode = http.POST(jsonPayload);

  if (httpResponseCode > 0) {
    String response = http.getString();
    Serial.print("[HTTP RESPONSE ");
    Serial.print(httpResponseCode);
    Serial.print("]: ");
    Serial.println(response);

    String mode = extractJsonValue(response, "operating_mode");
    String pump = extractJsonValue(response, "pump_status");
    if (mode.length() > 0) operatingMode = mode;
    if (pump.length() > 0) pumpStatus = pump;
  } else {
    Serial.print("[HTTP ERROR] Gagal mengirim POST. Kode error: ");
    Serial.println(httpResponseCode);
  }

  http.end();
}

// ============================================================================
// FUNGSI CEK STATUS DAN MODE DARI SERVER (HTTP/HTTPS GET)
// ============================================================================
void checkServerStatus() {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  HTTPClient http;
  String requestUrl = urlGetStatus + "?mac_address=" + macAddress;

  if (!beginHttpRequest(http, plainClient, secureClient, requestUrl)) {
    Serial.println("[HTTP ERROR] Gagal menginisialisasi koneksi ke urlGetStatus.");
    return;
  }
  http.addHeader("X-API-Key", DEVICE_API_KEY);
  int httpResponseCode = http.GET();

  if (httpResponseCode == 200) {
    String response = http.getString();
    String mode = extractJsonValue(response, "operating_mode");
    String pump = extractJsonValue(response, "pump_status");

    if (mode.length() > 0 && (mode == "AUTO" || mode == "MANUAL")) {
      operatingMode = mode;
    }
    if (pump.length() > 0 && (pump == "ON" || pump == "OFF")) {
      pumpStatus = pump;
    }

    Serial.print("[STATUS SERVER] Mode: ");
    Serial.print(operatingMode);
    Serial.print(" | Pompa: ");
    Serial.println(pumpStatus);
  } else {
    Serial.print("[HTTP GET ERROR] Gagal mengambil status. Kode: ");
    Serial.println(httpResponseCode);
  }

  http.end();
}

// ============================================================================
// FUNGSI PARSING JSON SEDERHANA (Zero Dependency)
// ============================================================================
String extractJsonValue(String json, String key) {
  String searchKey = "\"" + key + "\":\"";
  int startIndex = json.indexOf(searchKey);
  if (startIndex != -1) {
    startIndex += searchKey.length();
    int endIndex = json.indexOf("\"", startIndex);
    if (endIndex != -1) {
      return json.substring(startIndex, endIndex);
    }
  }
  return "";
}

// ============================================================================
// FUNGSI KONEKSI KE JARINGAN WI-FI
// ============================================================================
void connectToWiFi() {
  Serial.print("[WIFI] Menghubungkan ke: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 25) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WIFI] Berhasil terhubung!");
    Serial.print("[WIFI] Alamat IP ESP32: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\n[WIFI] Gagal terhubung dalam waktu tunggu. Cek SSID/Password.");
  }
}
