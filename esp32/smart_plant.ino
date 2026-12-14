/*
 ==============================================================================
 Proyek: Smart Plant Dashboard + ESP RainMaker (Google Home Hybrid)
 File  : smart_plant.ino
 Target: ESP32 Dev Module / NodeMCU-32S
 Sensor: Capacitive Soil Moisture Sensor v1.2 / v2.0 (GPIO 34)
 Aktor : Modul Relay 1-Channel Active-LOW (GPIO 25) + Mini Water Pump 5V
 Catatan Arduino IDE:
   Tools -> Board            : ESP32 Dev Module
   Tools -> Partition Scheme : RainMaker (atau Huge APP 3MB No OTA/1MB SPIFFS)
 ==============================================================================
*/

#include <Arduino.h>
#include "RMaker.h"
#include "WiFi.h"
#include "WiFiProv.h"
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

// ============================================================================
// 1. PENGATURAN SERVER BACKEND (dari secrets.h) & ESP RAINMAKER
// ============================================================================
#if defined(__has_include) && __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

// Timeout HTTP request (ms) agar loop ESP32 tidak blocking lama
const uint16_t HTTP_TIMEOUT_MS = 5000;

// URL Endpoint API Web Dashboard
String urlUpdateSensor = String(SERVER_BASE_URL) + "/update_sensor.php";
String urlGetStatus    = String(SERVER_BASE_URL) + "/get_status.php";

// Identitas Node & Provisioning ESP RainMaker (untuk Google Home)
char nodeName[]   = "ESP32_Plant";
char deviceName[] = "Garden Pump";
const char *service_name = "PROV_Plant";
const char *pop          = "PLANT123";

// ============================================================================
// 2. DEFINISI PIN HARDWARE ESP32
// ============================================================================
const int PIN_SOIL_SENSOR = 34; // Pin Analog AOUT Sensor ke GPIO 34 (ADC1)
const int PIN_RELAY       = 25; // Pin IN Modul Relay ke GPIO 25
const int PIN_LED_BUILDIN = 2;  // LED indikator Wi-Fi / status bawaan ESP32
const uint8_t PIN_RESET   = 0;  // Tombol BOOT (GPIO 0) untuk reset Wi-Fi / Factory

// ============================================================================
// 3. KALIBRASI SENSOR KELEMBAPAN TANAH KAPASITIF
// ============================================================================
const int ADC_DRY = 2383; // Nilai ADC saat tanah kering (0%)
const int ADC_WET = 410;  // Nilai ADC saat tanah basah penuh (100%)

const float MOISTURE_THRESHOLD_AUTO = 35.0; // Siram otomatis jika < 35%
const bool RELAY_ACTIVE_LOW = true;

// ============================================================================
// 4. VARIABEL SISTEM, STATE SYNC & RAINMAKER OBJECTS
// ============================================================================
String macAddress    = "";
String operatingMode = "AUTO"; // 'AUTO' atau 'MANUAL'
String pumpStatus    = "OFF";  // 'ON' atau 'OFF'

// Menyimpan nilai terakhir dari server agar perintah Google Home tidak tertimpa
String lastServerMode = "";
String lastServerPump = "";

float currentMoisture = 0.0;
bool actualRelayState = false;
bool lastAutoPumpOn   = false;
bool rMakerStarted    = false;

unsigned long lastSensorReadTime = 0;
const unsigned long INTERVAL_READ_SENSOR = 300;  // Baca sensor lokal tiap 0.3 detik

unsigned long lastSensorSendTime = 0;
const unsigned long INTERVAL_SEND_SENSOR = 5000; // Kirim ke web & RainMaker tiap 5 detik

unsigned long lastStatusPollTime = 0;
const unsigned long INTERVAL_POLL_STATUS = 3000; // Cek perintah web tiap 3 detik saat MANUAL

static Switch pump(deviceName);
static Param autoParam("AutoMode", "esp.param.bool",
                       value(true),
                       PROP_FLAG_READ | PROP_FLAG_WRITE);
static Param moistureParam("Moisture", "esp.param.int",
                           value(0),
                           PROP_FLAG_READ);
Node node;

// ============================================================================
// PROTOTYPES
// ============================================================================
float readMoisturePercentage();
void controlPump(bool turnOn, bool force = false);
void syncFromServerResponse(const String &response);
void sendSensorData(float moisture);
void checkServerStatus();
String extractJsonValue(String json, String key);

// ============================================================================
// PROVISIONING & WIFI EVENTS (ESP RainMaker)
// ============================================================================
void sysProvEvent(arduino_event_t *sys_event) {
  switch (sys_event->event_id) {
    case ARDUINO_EVENT_PROV_START:
#if CONFIG_IDF_TARGET_ESP32
      Serial.printf("\n[RAINMAKER] Provisioning BLE: %s | POP: %s\n", service_name, pop);
      printQR(service_name, pop, "ble");
#endif
      break;

    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      digitalWrite(PIN_LED_BUILDIN, HIGH);
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      macAddress = WiFi.macAddress();
      Serial.print("[WIFI] Terhubung! IP: ");
      Serial.print(WiFi.localIP());
      Serial.print(" | MAC: ");
      Serial.println(macAddress);
      break;
  }
}

// ============================================================================
// CALLBACK PERINTAH DARI GOOGLE HOME / APLIKASI ESP RAINMAKER
// ============================================================================
void write_callback(Device *device, Param *param,
                    const param_val_t val,
                    void *priv_data,
                    write_ctx_t *ctx) {
  const char *name = param->getParamName();

  if (strcmp(name, ESP_RMAKER_DEF_POWER_NAME) == 0) {
    bool turnOn = val.val.b;
    operatingMode = "MANUAL";
    pumpStatus = turnOn ? "ON" : "OFF";
    autoParam.updateAndReport(value(false));
    controlPump(turnOn, true);
    Serial.println(turnOn
                       ? "[GOOGLE HOME / RAINMAKER] Mode MANUAL -> Pompa NYALA!"
                       : "[GOOGLE HOME / RAINMAKER] Mode MANUAL -> Pompa MATI!");
  }

  if (strcmp(name, "AutoMode") == 0) {
    bool isAuto = val.val.b;
    operatingMode = isAuto ? "AUTO" : "MANUAL";
    param->updateAndReport(val);
    Serial.print("[GOOGLE HOME / RAINMAKER] Mode diubah ke: ");
    Serial.println(operatingMode);
  }
}

// ============================================================================
// SETUP FUNCTION
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(500);

  // Matikan pompa sejak detik pertama menyala
  controlPump(false, true);

  pinMode(PIN_LED_BUILDIN, OUTPUT);
  pinMode(PIN_SOIL_SENSOR, INPUT);
  pinMode(PIN_RESET, INPUT);
  digitalWrite(PIN_LED_BUILDIN, LOW);

  Serial.println("\n========================================================");
  Serial.println("   SMART PLANT IOT - HYBRID (WEB DASHBOARD + RAINMAKER)");
  Serial.println("========================================================");

  node = RMaker.initNode(nodeName);
  pump.addParam(autoParam);
  pump.addParam(moistureParam);
  pump.addCb(write_callback);
  node.addDevice(pump);

  RMaker.enableOTA(OTA_USING_PARAMS);
  RMaker.enableSchedule();
  RMaker.enableTZService();
  RMaker.start();
  rMakerStarted = true;

  WiFi.onEvent(sysProvEvent);

#if CONFIG_IDF_TARGET_ESP32
  WiFiProv.beginProvision(NETWORK_PROV_SCHEME_BLE,
                          NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM,
                          NETWORK_PROV_SECURITY_1,
                          pop, service_name);
#endif
}

// ============================================================================
// MAIN LOOP FUNCTION
// ============================================================================
void loop() {
  // Tombol BOOT (GPIO 0): Tahan > 3 detik reset Wi-Fi, > 10 detik Factory Reset
  if (digitalRead(PIN_RESET) == LOW) {
    delay(100);
    unsigned long startHold = millis();
    while (digitalRead(PIN_RESET) == LOW) {
      delay(50);
    }
    unsigned long holdDuration = millis() - startHold;
    if (holdDuration > 10000) {
      RMakerFactoryReset(2);
    } else if (holdDuration > 3000) {
      RMakerWiFiReset(2);
    }
  }

  if (WiFi.status() == WL_CONNECTED && macAddress.length() == 0) {
    macAddress = WiFi.macAddress();
  }

  unsigned long currentMillis = millis();

  // 1. TUGAS A: BACA SENSOR SECARA REAL-TIME (Setiap 0.3 detik)
  if (currentMillis - lastSensorReadTime >= INTERVAL_READ_SENSOR) {
    lastSensorReadTime = currentMillis;
    currentMoisture = readMoisturePercentage();
  }

  // 2. TUGAS B: KONTROL RELAY POMPA AIR (AUTO vs MANUAL)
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

  // 3. TUGAS C: KIRIM KE WEB DASHBOARD & UPDATE RAINMAKER (Setiap 5 detik)
  if (WiFi.status() == WL_CONNECTED &&
      (currentMillis - lastSensorSendTime >= INTERVAL_SEND_SENSOR)) {
    lastSensorSendTime = currentMillis;
    lastStatusPollTime = currentMillis;

    moistureParam.updateAndReport(value((int)round(currentMoisture)));

    Serial.println("\n--------------------------------------------------------");
    Serial.print("[SENSOR] Kelembapan: ");
    Serial.print(currentMoisture, 1);
    Serial.print("% | Mode: ");
    Serial.print(operatingMode);
    Serial.print(" | Pompa: ");
    Serial.println(actualRelayState ? "ON" : "OFF");

    sendSensorData(currentMoisture);
  }

  // 4. TUGAS D: CEK PERINTAH WEB DASHBOARD SAAT MODE MANUAL (Setiap 3 detik)
  if (WiFi.status() == WL_CONNECTED && operatingMode == "MANUAL" &&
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
// FUNGSI MENGONTROL RELAY POMPA AIR (+ SINKRON KE RAINMAKER / GOOGLE HOME)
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

  if (rMakerStarted && WiFi.status() == WL_CONNECTED) {
    pump.updateAndReportParam(ESP_RMAKER_DEF_POWER_NAME, actualRelayState);
  }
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
// SINKRONISASI PERUBAHAN DARI WEB DASHBOARD TANPA MENIMPA GOOGLE HOME
// ============================================================================
void syncFromServerResponse(const String &response) {
  String mode = extractJsonValue(response, "operating_mode");
  String pumpState = extractJsonValue(response, "pump_status");

  if (mode.length() > 0 && (mode == "AUTO" || mode == "MANUAL")) {
    if (mode != lastServerMode) {
      lastServerMode = mode;
      operatingMode = mode;
      if (rMakerStarted) {
        autoParam.updateAndReport(value(mode == "AUTO"));
      }
    }
  }

  if (pumpState.length() > 0 && (pumpState == "ON" || pumpState == "OFF")) {
    if (pumpState != lastServerPump) {
      lastServerPump = pumpState;
      if (operatingMode == "MANUAL") {
        pumpStatus = pumpState;
      }
    }
  }
}

// ============================================================================
// FUNGSI MENGIRIM DATA SENSOR KE BACKEND (HTTP/HTTPS POST)
// ============================================================================
void sendSensorData(float moisture) {
  if (WiFi.status() != WL_CONNECTED || macAddress.length() == 0) return;

  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  HTTPClient http;
  if (!beginHttpRequest(http, plainClient, secureClient, urlUpdateSensor)) {
    Serial.println("[HTTP ERROR] Gagal inisialisasi koneksi ke urlUpdateSensor.");
    return;
  }

  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-API-Key", DEVICE_API_KEY);

  String jsonPayload = "{\"mac_address\":\"" + macAddress +
                       "\",\"moisture_level\":" + String(moisture, 2) + "}";

  int httpResponseCode = http.POST(jsonPayload);
  if (httpResponseCode > 0) {
    String response = http.getString();
    Serial.print("[WEB POST ");
    Serial.print(httpResponseCode);
    Serial.print("]: ");
    Serial.println(response);
    syncFromServerResponse(response);
  } else {
    Serial.print("[WEB POST ERROR] Kode: ");
    Serial.println(httpResponseCode);
  }

  http.end();
}

// ============================================================================
// FUNGSI CEK STATUS DAN MODE DARI SERVER (HTTP/HTTPS GET)
// ============================================================================
void checkServerStatus() {
  if (WiFi.status() != WL_CONNECTED || macAddress.length() == 0) return;

  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  HTTPClient http;
  String requestUrl = urlGetStatus + "?mac_address=" + macAddress;

  if (!beginHttpRequest(http, plainClient, secureClient, requestUrl)) {
    Serial.println("[HTTP ERROR] Gagal inisialisasi koneksi ke urlGetStatus.");
    return;
  }

  http.addHeader("X-API-Key", DEVICE_API_KEY);
  int httpResponseCode = http.GET();

  if (httpResponseCode == 200) {
    String response = http.getString();
    syncFromServerResponse(response);
  } else {
    Serial.print("[WEB GET ERROR] Kode: ");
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
