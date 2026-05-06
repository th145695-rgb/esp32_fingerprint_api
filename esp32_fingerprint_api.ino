/*
 * ═══════════════════════════════════════════════════════════════
 * SISTEM ABSENSI FINGERPRINT - ESP32 REST API VERSION
 * ═══════════════════════════════════════════════════════════════
 *
 * Versi ini menggunakan WiFi Station (bukan Hotspot) dan
 * berkomunikasi dengan web server XAMPP via HTTP API.
 *
 * KONEKSI HARDWARE:
 * AS608 VCC → ESP32 VIN (5V)
 * AS608 GND → ESP32 GND
 * AS608 TX  → ESP32 GPIO 16
 * AS608 RX  → ESP32 GPIO 17
 *
 * Buzzer (+) → ESP32 GPIO 25
 * Buzzer (-) → ESP32 GND
 *
 * LED Hijau (+) → ESP32 GPIO 26
 * LED Hijau (-) → Resistor 220Ω → GND
 *
 * LED Merah (+) → ESP32 GPIO 27
 * LED Merah (-) → Resistor 220Ω → GND

 * ═══════════════════════════════════════════════════════════════
 */

#include <Adafruit_Fingerprint.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <WiFi.h>
#include <time.h>

// ═══════════════════════════════════════
// KONFIGURASI WiFi - GANTI SESUAI JARINGAN ANDA
// ═══════════════════════════════════════
const char *WIFI_SSID = "Taqdim";         // Ganti dengan nama WiFi
const char *WIFI_PASSWORD = "Pondok19!*"; // Ganti dengan password WiFi

// ═══════════════════════════════════════
// KONFIGURASI SERVER XAMPP
// ═══════════════════════════════════════
const char *SERVER_URL =
    "http://172.16.2.114/absensi_fingerprint/api"; // Ganti dengan IP komputer
                                                   // XAMPP

// ═══════════════════════════════════════
// KONFIGURASI PIN
// ═══════════════════════════════════════
#define RX_PIN 16
#define TX_PIN 17
#define BUZZER_PIN 25
#define LED_GREEN 26
#define LED_RED 27

// ═══════════════════════════════════════
// KONFIGURASI JAM MASUK (default, bisa diupdate dari server)
// ═══════════════════════════════════════
int JAM_MASUK_HOUR = 8;
int JAM_MASUK_MINUTE = 0;

// NTP Server untuk sinkronisasi waktu
const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 7 * 3600; // GMT+7 (Indonesia WIB)
const int daylightOffset_sec = 0;

// ═══════════════════════════════════════
// OBJECTS
// ═══════════════════════════════════════
HardwareSerial mySerial(2);
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&mySerial);
WebServer server(80);

// ═══════════════════════════════════════
// ENROLL STATE
// ═══════════════════════════════════════
enum EnrollState {
  ENROLL_IDLE,
  ENROLL_WAITING_FINGER_1,
  ENROLL_WAITING_REMOVE,
  ENROLL_WAITING_FINGER_2,
  ENROLL_STORING,
  ENROLL_SUCCESS,
  ENROLL_FAILED
};

EnrollState enrollState = ENROLL_IDLE;
int enrollStep = 0;
int enrollFingerId = 0;
unsigned long enrollTimeout = 0;
unsigned long enrollStateTime = 0;
int fingerDetectionCounter = 0;
bool globalIsDetected = false;
bool hasSensorCleared = false;
int notFoundRetries = 0;
unsigned long enrollStartDelay = 0;
int enrollClearCounter = 0;
unsigned long enrollRemoveTimer = 0; // Timer auto-advance dari step2 ke step3

// Variabel Anti-Ghost Touch untuk Attendance
bool isSensorLocked = false;
unsigned long sensorUnlockTime = 0;
unsigned long lastNoFingerTime = 0; // Kapan terakhir kali sensor bersih
bool gatePassed = false;            // Apakah NOFINGER gate sudah terpenuhi
int consecutiveOkCount = 0;
int clearSensorCounter =
    0; // Penghitung untuk memastikan sensor benar-benar bersih

// ═══════════════════════════════════════
// FUNCTION DECLARATIONS
// ═══════════════════════════════════════
void connectWiFi();
void setupRoutes();
void handleRoot();
void handleStatus();
void handleScan();
void handleEnroll();
void handleEnrollStatus();
void handleDelete();
void handleFingers();
void scanForAttendance();
void processEnrollment();
void sendAttendanceToServer(int fingerId, String status);
bool isTepatWaktu();
String getTimestamp();
void beepSuccess();
void beepFail();
void beepShort();
void ledGreen();
void ledRed();
void ledOff();
void sendJsonResponse(int code, String message);

// ═══════════════════════════════════════
// SETUP
// ═══════════════════════════════════════
void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println("\n");
  Serial.println("═══════════════════════════════════════════════════");
  Serial.println("   SISTEM ABSENSI FINGERPRINT - ESP32 REST API");
  Serial.println("═══════════════════════════════════════════════════\n");

  // Setup Pin
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  ledOff();

  // Beep startup
  beepShort();

  // Setup Sensor Fingerprint
  Serial.println("→ Inisialisasi Sensor Fingerprint...");

  bool sensorOK = false;
  uint32_t baudRates[] = {57600, 115200}; // Coba 2 baudrate yang sering dipakai

  for (int i = 0; i < 2; i++) {
    uint32_t baud = baudRates[i];
    Serial.printf("  Mencoba koneksi pada baudrate %d...\n", baud);

    // Restart serial ke baudrate saat ini
    mySerial.end();
    delay(100);
    mySerial.begin(baud, SERIAL_8N1, RX_PIN, TX_PIN);

    // Beri waktu tunggu & coba 3 kali (sensor kadang lambat hidup)
    for (int retry = 1; retry <= 3; retry++) {
      delay(1000);
      Serial.printf("    - Trial %d/3... ", retry);
      if (finger.verifyPassword()) {
        Serial.println("Berhasil!");
        sensorOK = true;
        break;
      }
      Serial.println("Gagal");
    }

    if (sensorOK)
      break; // Berhenti mencari baudrate jika sudah sukses
  }

  if (sensorOK) {
    Serial.println("  ✓ Sensor OK & Password Valid!");
    ledGreen();
    delay(500);
    ledOff();
  } else {
    Serial.println("  ✗ Sensor GAGAL! Periksa koneksi.");
    Serial.println(
        "  -------------------------------------------------------------");
    Serial.println("  TIPS PERBAIKAN WAKTU SENSOR TIDAK TERBACA:");
    Serial.println(
        "  1. Kabel TX (Hijau/Putih) Sensor HARUS colok ke RX (GPIO 16) ESP32");
    Serial.println(
        "  2. Kabel RX (Kuning/Biru) Sensor HARUS colok ke TX (GPIO 17) ESP32");
    Serial.println(
        "     [!] Coba TUKAR posisi kabel RX dan TX jika masih gagal [!]");
    Serial.println("  3. Kekurangan Daya: Pindah kabel VCC Sensor (Merah) ke "
                   "Pin VIN (5V)");
    Serial.println(
        "  4. Kabel Longgar: Tekan ujung konektor Dupont agar kokoh.");
    Serial.println(
        "  -------------------------------------------------------------");
    ledRed();
    delay(2000);
    ledOff();
  }

  // Connect to WiFi
  connectWiFi();

  // Setup NTP
  Serial.println("\n→ Sinkronisasi waktu NTP...");
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
  delay(1000);

  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    Serial.printf("  ✓ Waktu: %02d:%02d:%02d\n", timeinfo.tm_hour,
                  timeinfo.tm_min, timeinfo.tm_sec);
  } else {
    Serial.println("  ✗ Gagal sinkronisasi waktu");
  }

  // Setup Web Server Routes
  setupRoutes();
  server.begin();

  Serial.println("\n═══════════════════════════════════════════════════");
  Serial.println("   SISTEM SIAP - MENUNGGU SIDIK JARI...");
  Serial.println("═══════════════════════════════════════════════════\n");

  beepSuccess();
  ledGreen();
  delay(500);
  ledOff();
}

// ═══════════════════════════════════════
// LOOP
// ═══════════════════════════════════════
void loop() {
  server.handleClient();

  // SENSOR HEALTH CHECK - Periksa setiap 10 detik (hanya jika sedang IDLE)
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 10000) {
    lastCheck = millis();
    if (enrollState == ENROLL_IDLE) {
      if (!finger.verifyPassword()) {
        Serial.println("\n⚠ WARNING: Sensor terputus! Periksa kabel.");
        ledRed();
        beepNetworkFail();
      }
    }
  }

  // ════════════════════════
  // MODE ENROLL: Hanya aktif saat web admin meminta daftar sidik jari baru
  // MODE ATTEND: Pasif menunggu jari terdaftar
  // Kedua mode TIDAK bisa aktif bersamaan.
  // ════════════════════════
  if (enrollState != ENROLL_IDLE) {
    processEnrollment();
    delay(20); // Enroll butuh respon cepat untuk state machine
  } else {
    // Mode ATTEND: polling cepat untuk mendeteksi jari
    scanForAttendance();
    delay(50); // Dikurangi dari 200ms agar gate timeout tidak terlewat
  }
}

// ═══════════════════════════════════════
// WiFi CONNECTION
// ═══════════════════════════════════════
void connectWiFi() {
  Serial.println("\n→ Menghubungkan ke WiFi...");
  Serial.print("  SSID: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // Mencegah ESP32 masuk mode sleep yang bisa membuat
                        // ping Device Offline
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print(".");
    attempts++;

    // Blink LED saat connecting
    if (attempts % 2 == 0) {
      ledGreen();
    } else {
      ledOff();
    }
  }

  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("  ✓ WiFi Terhubung!");
    Serial.print("  IP Address: ");
    Serial.println(WiFi.localIP());

    ledGreen();
    beepSuccess();
    delay(500);
    ledOff();
  } else {
    Serial.println("  ✗ Gagal terhubung ke WiFi!");
    Serial.println("  Periksa SSID dan Password.");

    ledRed();
    beepFail();
    delay(2000);
    ledOff();
  }
}

// ═══════════════════════════════════════
// WEB SERVER ROUTES
// ═══════════════════════════════════════
// Handler untuk CORS OPTIONS preflight
void handleCorsOptions() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods",
                    "GET, POST, DELETE, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers",
                    "Content-Type, Authorization");
  server.sendHeader("Access-Control-Max-Age", "600");
  server.send(204);
}

void setupRoutes() {
  // Root - Info
  server.on("/", HTTP_GET, handleRoot);

  // Status endpoint
  server.on("/status", HTTP_GET, handleStatus);

  // Scan trigger
  server.on("/scan", HTTP_GET, handleScan);

  // Enroll endpoints
  server.on("/enroll", HTTP_POST, handleEnroll);
  server.on("/enroll", HTTP_GET, handleEnroll);
  server.on("/enroll_status", HTTP_GET, handleEnrollStatus);

  // Delete fingerprint
  server.on("/delete", HTTP_DELETE, handleDelete);
  server.on("/delete", HTTP_GET, handleDelete);

  // List stored fingerprints
  server.on("/fingers", HTTP_GET, handleFingers);

  // CORS preflight untuk SEMUA route
  server.on("/", HTTP_OPTIONS, handleCorsOptions);
  server.on("/status", HTTP_OPTIONS, handleCorsOptions);
  server.on("/scan", HTTP_OPTIONS, handleCorsOptions);
  server.on("/enroll", HTTP_OPTIONS, handleCorsOptions);
  server.on("/enroll_status", HTTP_OPTIONS, handleCorsOptions);
  server.on("/delete", HTTP_OPTIONS, handleCorsOptions);
  server.on("/fingers", HTTP_OPTIONS, handleCorsOptions);

  // Handler untuk route tidak dikenal
  server.onNotFound([]() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(404, "application/json",
                "{\"error\":\"Route tidak ditemukan\"}");
  });
}

// ═══════════════════════════════════════
// API HANDLERS
// ═══════════════════════════════════════
void handleRoot() {
  StaticJsonDocument<256> doc;
  doc["device"] = "ESP32 Fingerprint Attendance";
  doc["version"] = "2.1 (Max Fix)";
  doc["status"] = "online";
  doc["ip"] = WiFi.localIP().toString();
  doc["uptime"] = millis() / 1000;

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void handleStatus() {
  StaticJsonDocument<512> doc;

  doc["online"] = true;
  doc["ip"] = WiFi.localIP().toString();
  doc["wifi_rssi"] = WiFi.RSSI();

  // HANYA cek sensor jika sedang IDLE agar tidak mengganggu proses enroll
  if (enrollState == ENROLL_IDLE) {
    doc["sensor_ok"] = finger.verifyPassword();
    finger.getTemplateCount();
  } else {
    // Anggap OK jika sedang proses enroll
    doc["sensor_ok"] = true;
  }

  doc["uptime"] = millis() / 1000;

  // Get template count
  doc["templates_stored"] = finger.templateCount;

  // Get current time
  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    char timeStr[20];
    strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &timeinfo);
    doc["time"] = timeStr;
  }

  doc["jam_masuk"] = String(JAM_MASUK_HOUR) + ":" +
                     (JAM_MASUK_MINUTE < 10 ? "0" : "") +
                     String(JAM_MASUK_MINUTE);

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void handleScan() {
  StaticJsonDocument<256> doc;

  // ════════════════════════════════════
  // ANTI GHOST TOUCH CHECK
  // ════════════════════════════════════

  // 1. Ambil sampel pertama
  uint8_t p = finger.getImage();

  if (p != FINGERPRINT_OK) {
    doc["found"] = false;
    doc["message"] = "Tidak ada jari terdeteksi";
  } else {
    // 2. Ada sesuatu! Cek validitas (Noise Filter)
    // Tunggu 50ms dan cek lagi. Ghost touch biasanya hilang cepat.
    delay(50);
    p = finger.getImage();

    if (p != FINGERPRINT_OK) {
      // Ternyata hilang = Ghost Touch
      doc["found"] = false;
      doc["message"] = "Noise deteksi (Ghost Touch)";
    } else {
      // 3. Masih ada = Valid! Lanjut proses.
      p = finger.image2Tz();
      if (p != FINGERPRINT_OK) {
        doc["found"] = false;
        doc["message"] = "Error memproses gambar";
      } else {
        p = finger.fingerSearch();
        if (p == FINGERPRINT_OK) {
          doc["found"] = true;
          doc["finger_id"] = finger.fingerID;
          doc["confidence"] = finger.confidence;

          // Optional: Record attendance via API?
          // Usually web scan is just for testing verification.
        } else {
          doc["found"] = false;
          doc["message"] = "Sidik jari tidak terdaftar";
        }
      }
    }
  }

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void handleEnroll() {
  if (!server.hasArg("id")) {
    sendJsonResponse(400, "Parameter 'id' wajib diisi");
    return;
  }

  int id = server.arg("id").toInt();

  if (id < 1 || id > 127) {
    sendJsonResponse(400, "ID harus antara 1-127");
    return;
  }

  // Strictly reset all flags for a clean start
  enrollFingerId = id;
  enrollState = ENROLL_WAITING_FINGER_1;
  enrollStep = 1;
  enrollTimeout = millis() + 60000;
  hasSensorCleared = false;
  fingerDetectionCounter = 0;
  enrollStartDelay = millis() + 2000;
  enrollClearCounter = 0; // Reset counter pembersih sensor

  Serial.printf("\n[REFACTOR] Starting enrollment for ID #%d\n", id);
  Serial.println("  Menyiapkan sensor... (Tunggu 2 detik)");

  StaticJsonDocument<128> doc;
  doc["success"] = true;
  doc["message"] = "Enroll dimulai, letakkan jari pada sensor";
  doc["step"] = 1;

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void handleEnrollStatus() {
  StaticJsonDocument<256> doc;

  // Override enrollStep to 3 strictly if it's currently saving, success, or
  // failed
  if (enrollState == ENROLL_STORING || enrollState == ENROLL_SUCCESS ||
      enrollState == ENROLL_FAILED) {
    enrollStep = 3;
  }

  doc["step"] = enrollStep;

  // Gunakan variable global agar tidak bentrok dengan proses scanning/enroll
  doc["is_detected"] = globalIsDetected;

  switch (enrollState) {
  case ENROLL_IDLE:
    doc["status"] = "idle";
    doc["message"] = "Tidak ada proses enroll";
    break;
  case ENROLL_WAITING_FINGER_1:
    doc["status"] = "waiting";
    doc["message"] = "Menunggu jari pertama";
    break;
  case ENROLL_WAITING_REMOVE:
    doc["status"] = "waiting";
    doc["message"] = "Angkat jari dari sensor";
    break;
  case ENROLL_WAITING_FINGER_2:
    doc["status"] = "waiting";
    doc["message"] = "Letakkan jari lagi untuk konfirmasi";
    break;
  case ENROLL_STORING:
    doc["status"] = "processing";
    doc["message"] = "Menyimpan sidik jari...";
    break;
  case ENROLL_SUCCESS:
    doc["status"] = "success";
    doc["message"] = "Pendaftaran berhasil!";
    // Biarkan state SUCCESS terbuka selama 5 detik
    break;
  case ENROLL_FAILED:
    doc["status"] = "failed";
    doc["message"] = "Pendaftaran gagal";
    // Biarkan state FAILED terbuka selama 5 detik
    break;
  }

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void handleDelete() {
  if (!server.hasArg("id")) {
    sendJsonResponse(400, "Parameter 'id' wajib diisi");
    return;
  }

  int id = server.arg("id").toInt();

  if (id < 1 || id > 127) {
    sendJsonResponse(400, "ID harus antara 1-127");
    return;
  }

  uint8_t p = finger.deleteModel(id);

  if (p == FINGERPRINT_OK) {
    Serial.printf("→ Sidik jari ID #%d dihapus\n", id);

    StaticJsonDocument<128> doc;
    doc["success"] = true;
    doc["message"] = "Sidik jari berhasil dihapus";
    doc["id"] = id;

    String response;
    serializeJson(doc, response);

    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "application/json", response);
  } else {
    sendJsonResponse(404, "Sidik jari tidak ditemukan");
  }
}

void handleFingers() {
  StaticJsonDocument<1024> doc;
  JsonArray fingers = doc.createNestedArray("fingers");

  int count = 0;
  for (int i = 1; i <= 127; i++) {
    if (finger.loadModel(i) == FINGERPRINT_OK) {
      fingers.add(i);
      count++;
    }
  }

  doc["count"] = count;

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void sendJsonResponse(int code, String message) {
  StaticJsonDocument<128> doc;
  doc["success"] = (code >= 200 && code < 300);
  doc["error"] = message;

  String response;
  serializeJson(doc, response);

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(code, "application/json", response);
}

// ═══════════════════════════════════════
// ENROLLMENT PROCESS - REFACTORED
// ═══════════════════════════════════════
void processEnrollment() {
  // Check timeout
  if (millis() > enrollTimeout) {
    Serial.println("\n[REFACTOR] ✗ Timeout! Enrollment aborted.");
    beepFail();
    ledRed();
    delay(1000);
    ledOff();
    enrollState = ENROLL_FAILED; // Harus diset FAILED agar UI menangkap
    enrollStep = 3;
    fingerDetectionCounter = 0;
    enrollStateTime = millis();
    return;
  }

  uint8_t p = finger.getImage();
  globalIsDetected = (p == FINGERPRINT_OK);

  switch (enrollState) {

  case ENROLL_WAITING_FINGER_1: {
    enrollStep = 1;

    // Fase 1: Grace period 2 detik setelah tombol Daftar ditekan
    if (millis() < enrollStartDelay) {
      return;
    }

    if (!hasSensorCleared) {
      hasSensorCleared = true;
      Serial.println("\n[ENROLL] >>> SILAKAN LETAKKAN JARI ANDA DI SENSOR "
                     "TERUS MENERUS <<<");
      beepShort();
    }

    // LED blink while waiting
    static unsigned long lastBlink = 0;
    if (millis() - lastBlink > 400) {
      static bool ledOn = false;
      ledOn = !ledOn;
      if (ledOn)
        ledGreen();
      else
        ledOff();
      lastBlink = millis();
    }

    // Fase 2: Sustained Detection
    if (p == FINGERPRINT_OK) {
      uint8_t tz_p = finger.image2Tz(1);
      if (tz_p == FINGERPRINT_OK) {
        enrollClearCounter++;
        if (enrollClearCounter == 1) {
          Serial.println("[ENROLL] Jari terdeteksi, tahan sebentar...");
        }
        Serial.printf("[ENROLL] Stabil %d/5...\n", enrollClearCounter);

        if (enrollClearCounter >= 5) { // 5 frame stabil mencegah noise cahaya
          enrollClearCounter = 0;
          enrollRemoveTimer = millis() + 1500; // Timer auto-advance 1.5 detik
          Serial.println("[ENROLL] ✓ Jari pertama diterima!");
          beepShort();
          enrollState = ENROLL_WAITING_REMOVE;
          enrollStep = 2;
          enrollTimeout = millis() + 45000;
          ledGreen();
          delay(300);
          ledOff();
          Serial.println("[ENROLL] >>> ANGKAT JARI SEKARANG <<<");
        }
      } else {
        // Reset counter jika terjadi error fitur gambar
        enrollClearCounter = 0;
      }
    } else {
      // Sensor kosong: reset counter
      enrollClearCounter = 0;
    }
    break;
  }

  case ENROLL_WAITING_REMOVE: {
    enrollStep = 2;
    // Auto advance setelah 1.5 detik dari jari 1 tanpa menunggu NOFINGER
    if (millis() > enrollRemoveTimer && enrollRemoveTimer > 0) {
      Serial.println("[ENROLL] Siap scan kedua...");
      beepShort();
      enrollState = ENROLL_WAITING_FINGER_2;
      enrollStep = 3;
      enrollClearCounter = 0;
      enrollTimeout = millis() + 45000;
      Serial.println("[ENROLL] Letakkan jari yang SAMA untuk konfirmasi.");
    }
    break;
  }

  case ENROLL_WAITING_FINGER_2: {
    enrollStep = 3;
    // Sama seperti jari 1: sustained detection
    if (p == FINGERPRINT_OK) {
      uint8_t tz_p = finger.image2Tz(2);
      if (tz_p == FINGERPRINT_OK) {
        enrollClearCounter++;
        if (enrollClearCounter == 1) {
          Serial.println("[ENROLL] Jari kedua terdeteksi, tahan sebentar...");
        }
        Serial.printf("[ENROLL] Stabil %d/5...\n", enrollClearCounter);
        if (enrollClearCounter >= 5) { // 5 frame stabil
          enrollClearCounter = 0;
          Serial.println("[ENROLL] ✓ Jari kedua diterima!");
          beepShort();
          enrollState = ENROLL_STORING;
        }
      } else {
        enrollClearCounter = 0;
      }
    } else {
      enrollClearCounter = 0;
    }
    break;
  }

  case ENROLL_STORING: {
    enrollStep = 3;
    Serial.println("\n[REFACTOR] Creating model and storing...");
    p = finger.createModel();
    if (p == FINGERPRINT_OK) {
      p = finger.storeModel(enrollFingerId);
      if (p == FINGERPRINT_OK) {
        Serial.printf("\n[REFACTOR] 🌟 SUCCESS! ID #%d stored.\n",
                      enrollFingerId);
        enrollState = ENROLL_SUCCESS;
      } else {
        Serial.printf("[REFACTOR] ✗ FAILED: Storage error (%d).\n", p);
        enrollState = ENROLL_FAILED;
      }
    } else if (p == FINGERPRINT_ENROLLMISMATCH) {
      Serial.println(
          "[REFACTOR] ✗ FAILED: Mismatch (Jari pertama dan kedua berbeda).");
      enrollState = ENROLL_FAILED;
    } else {
      Serial.printf("[REFACTOR] ✗ FAILED: Error Creating Model (%d)\n", p);
      enrollState = ENROLL_FAILED;
    }

    enrollStateTime = millis();
    if (enrollState == ENROLL_SUCCESS) {
      beepSuccess();
      ledGreen();
    } else {
      beepFail();
      ledRed();
    }
    delay(2000);
    ledOff();
    break;
  }

  case ENROLL_SUCCESS:
  case ENROLL_FAILED: {
    enrollStep = 3;
    if (millis() - enrollStateTime > 4000) {
      enrollState = ENROLL_IDLE;
      enrollStep = 1;

      // RESET VARIABEL ANTI-GHOST TOUCH KETIKA KEMBALI KE STANDBY
      clearSensorCounter = 0;
      consecutiveOkCount = 0;
      gatePassed = false;
      isSensorLocked = true;
      sensorUnlockTime = millis() + 2000;

      Serial.println("\n[REFACTOR] Done, returning standby.");
    }
    break;
  }

  default:
    break;
  }
}

// ═══════════════════════════════════════
// SCAN FOR ATTENDANCE
// Anti-Ghost Touch Strategy: NOFINGER GATE
//
// Syarat agar sentuhan dianggap VALID:
//   1. Sensor HARUS mendeteksi NOFINGER dalam 800ms terakhir
//   2. Setelah terdeteksi, gambar harus lolos image2Tz(1)
//   3. fingerSearch() harus menemukan kecocokan dengan confidence >= batas
//
// Ini IMMUNE terhadap ghost touch karena:
//   - Cahaya/debu tidak bisa mematikan sensor (tidak menghasilkan NOFINGER)
//   - Jika tidak ada NOFINGER baru-baru ini = kondisi tidak valid, abaikan
// ═══════════════════════════════════════

#define MIN_CONFIDENCE_THRESHOLD 20
#define NOFINGER_GATE_MS                                                       \
  800 // Pintu validasi hanya terbuka 800ms setelah sensor bersih (Mencegah
      // Ghost Touch)

void scanForAttendance() {
  // Belum waktunya scan lagi?
  if (isSensorLocked && millis() < sensorUnlockTime) {
    return;
  }

  uint8_t p = finger.getImage();
  globalIsDetected = (p == FINGERPRINT_OK);

  // Jika terbaca selain FINGERPRINT_NOFINGER (cahaya/kotoran/jari), reset
  // counter bersih
  if (p != FINGERPRINT_NOFINGER) {
    clearSensorCounter = 0;
  }

  // ════════════ TIDAK ADA JARI ════════════
  if (p == FINGERPRINT_NOFINGER) {
    clearSensorCounter++;
    consecutiveOkCount = 0;

    // Pastikan sensor benar-benar bebas dari kedipan cahaya (butuh 10 frame
    // konsisten)
    if (clearSensorCounter > 10) {
      lastNoFingerTime = millis(); // Catat waktu sensor bersih
      gatePassed = true;           // Gate terbuka: sensor baru saja bersih

      if (isSensorLocked) {
        isSensorLocked = false;
        Serial.println("[SCAN] Sensor benar-benar bebas, siap scan.");
      }
    }
    return;
  }

  if (isSensorLocked)
    return;

  // ════════════ ADA SESUATU ════════════
  if (p == FINGERPRINT_OK) {

    // NOFINGER GATE: Tolak jika sensor belum pernah bersih baru-baru ini
    if (!gatePassed || (millis() - lastNoFingerTime) > NOFINGER_GATE_MS) {
      // Ghost touch atau sensor sudah terlalu lama tertekan
      consecutiveOkCount = 0;
      return; // Abaikan total
    }

    // Hitung frame berturut-turut
    consecutiveOkCount++;
    if (consecutiveOkCount < 3) {
      return; // Butuh minimal 3 frame berturut-turut
    }

    // ════════════ JARI TERVERIFIKASI — Lakukan pencarian ════════════
    Serial.println("\n[SCAN] Jari valid! Mencari di database...");
    consecutiveOkCount = 0;
    gatePassed = false; // Reset gate: butuh NOFINGER lagi setelah scan ini

    bool found = false;
    int foundID = -1;
    int confidence = 0;

    for (int i = 1; i <= 4; i++) {
      uint8_t img = finger.getImage();
      if (img != FINGERPRINT_OK) {
        delay(80);
        continue;
      }

      uint8_t tz = finger.image2Tz(1);
      if (tz != FINGERPRINT_OK) {
        delay(80);
        continue;
      }

      uint8_t result = finger.fingerSearch();
      if (result == FINGERPRINT_OK) {
        foundID = finger.fingerID;
        confidence = finger.confidence;
        if (confidence >= MIN_CONFIDENCE_THRESHOLD) {
          found = true;
          Serial.printf("  ✓ Cocok! ID #%d (Confidence: %d)\n", foundID,
                        confidence);
          break;
        }
      } else if (result == FINGERPRINT_NOTFOUND) {
        Serial.println("  Tidak cocok.");
      }
      delay(80);
    }

    // ════════════ HASIL AKHIR ════════════
    if (found) {
      beepSuccess();
      String status = isTepatWaktu() ? "Tepat Waktu" : "Terlambat";
      if (status == "Tepat Waktu")
        ledGreen();
      else
        ledRed();
      sendAttendanceToServer(foundID, status);
      Serial.printf("\n✓ ABSEN DITERIMA! ID #%d — %s\n", foundID,
                    status.c_str());
      delay(1500);
      ledOff();
    } else {
      Serial.println("\n✗ Sidik jari tidak dikenali.");
      ledRed();
      beepFail();
      delay(1000);
      ledOff();
    }

    isSensorLocked = true;
    sensorUnlockTime = millis() + 2000;
  }
}

// ═══════════════════════════════════════
// SEND ATTENDANCE TO SERVER
// ═══════════════════════════════════════
void sendAttendanceToServer(int fingerId, String status) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("  ✗ WiFi tidak terhubung!");
    beepNetworkFail(); // Feedback visual/audio error network
    return;
  }

  HTTPClient http;
  String url = String(SERVER_URL) + "/attendance.php";

  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  StaticJsonDocument<128> doc;
  doc["finger_id"] = fingerId;
  doc["status"] = status;

  String requestBody;
  serializeJson(doc, requestBody);

  Serial.print("  → Mengirim ke server... ");

  int httpCode = http.POST(requestBody);

  if (httpCode > 0) {
    if (httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_CREATED) {
      Serial.println("OK!");
      String response = http.getString();
      Serial.println("  Server: " + response);
    } else if (httpCode == 409) {
      Serial.println("Sudah absen hari ini!");
      // Kita anggap OK, karena data sudah ada
    } else {
      Serial.printf("Error: %d\n", httpCode);
      beepNetworkFail(); // Alert user that data NOT saved
    }
  } else {
    Serial.printf("Gagal: %s\n", http.errorToString(httpCode).c_str());
    beepNetworkFail(); // Alert user that connection failed
  }

  http.end();
}

// ═══════════════════════════════════════
// TIME FUNCTIONS
// ═══════════════════════════════════════
bool isTepatWaktu() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    return true; // Default tepat waktu jika gagal dapat waktu
  }

  int currentHour = timeinfo.tm_hour;
  int currentMinute = timeinfo.tm_min;

  if (currentHour < JAM_MASUK_HOUR) {
    return true;
  } else if (currentHour == JAM_MASUK_HOUR &&
             currentMinute < JAM_MASUK_MINUTE) {
    return true;
  } else {
    return false;
  }
}

String getTimestamp() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    return "00:00:00";
  }

  char buf[20];
  strftime(buf, sizeof(buf), "%H:%M:%S", &timeinfo);
  return String(buf);
}

// ═══════════════════════════════════════
// BUZZER & LED FUNCTIONS
// ═══════════════════════════════════════
void beepSuccess() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(100);
  digitalWrite(BUZZER_PIN, LOW);
  delay(100);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(100);
  digitalWrite(BUZZER_PIN, LOW);
}

void beepFail() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(1000); // Longer fail beep
  digitalWrite(BUZZER_PIN, LOW);
}

void beepShort() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(30); // Very short beep for "Touch Detected"
  digitalWrite(BUZZER_PIN, LOW);
}

void beepNetworkFail() {
  // 3 short rapid beeps
  for (int i = 0; i < 3; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(50);
    digitalWrite(BUZZER_PIN, LOW);
    delay(50);
  }
}

void ledGreen() {
  digitalWrite(LED_GREEN, HIGH);
  digitalWrite(LED_RED, LOW);
}

void ledRed() {
  digitalWrite(LED_GREEN, LOW);
  digitalWrite(LED_RED, HIGH);
}

void ledOff() {
  digitalWrite(LED_GREEN, LOW);
  digitalWrite(LED_RED, LOW);
}
