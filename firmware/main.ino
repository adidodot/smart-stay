#include <Arduino.h>
#include <HTTPClient.h>
#include <Keypad.h>
#include <LiquidCrystal_I2C.h>
#include <MFRC522.h>
#include <Preferences.h>
#include <SPI.h>
#include <WiFi.h>
#include <Wire.h>

struct AppConfig {
  const char *ssid = "Adi";
  const char *pass = "12345678";
  const char *apiBaseUrl = "http://172.25.217.73:8000";

  static const uint8_t rfidSda = 5;
  static const uint8_t rfidRst = 4;
  static const uint8_t sck = 18;
  static const uint8_t miso = 19;
  static const uint8_t mosi = 23;
  static const uint8_t lcdAddr = 0x27;
  static const uint8_t lcdCols = 16;
  static const uint8_t lcdRows = 2;
  static const uint8_t rows = 4;
  static const uint8_t cols = 4;
  static const uint8_t buzzerPin = 2;
  static const uint8_t reedSwitchPin = 15;
  static const uint8_t relayPin = 17;
  static const uint8_t doorExitPin = 16;
  static const uint16_t doorOpenLimit = 10000;

  const char keys[rows][cols] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', 'C'},
    {'*', '0', '#', 'D'}
  };
  const uint8_t rowPins[rows] = {13, 12, 14, 27};
  const uint8_t colPins[cols] = {26, 25, 33, 32};

  String urlHealth() const { return String(apiBaseUrl) + "/health"; }
  String urlResidentsCache() const { return String(apiBaseUrl) + "/residents/device/cache"; }
  String urlFace() const { return String(apiBaseUrl) + "/verification/face"; }
  String urlRfidCapture() const { return String(apiBaseUrl) + "/verification/rfid/capture"; }
  String urlAccessLogSync() const { return String(apiBaseUrl) + "/access-logs/sync"; }
  String urlGateStatus() const { return String(apiBaseUrl) + "/gate/status"; }
};

struct ResidentCacheItem {
  String residentId;
  String rfidCode;
  String pin;
  String roomNumber;
};

struct OfflineLogItem {
  int sourceLogId = 0;
  String residentId;
  String method;
  bool granted = false;
  int similarity = 0;
};

AppConfig config;
LiquidCrystal_I2C lcd(config.lcdAddr, config.lcdCols, config.lcdRows);
MFRC522 mfrc522(config.rfidSda, config.rfidRst);
Keypad keypad = Keypad(makeKeymap(config.keys), (byte *)config.rowPins, (byte *)config.colPins, config.rows, config.cols);
Preferences prefs;

static const uint8_t maxResidentCache = 32;
static const uint8_t maxPendingLogs = 24;

ResidentCacheItem residentCache[maxResidentCache];
uint8_t residentCacheCount = 0;
OfflineLogItem pendingLogs[maxPendingLogs];
uint8_t pendingLogCount = 0;
int nextOfflineLogId = 1;

String currentInputPin;
String deviceId;
bool isAccessGranted = false;
bool isBuzzerAlarmActive = false;
bool serverOnline = false;
bool isRfidCaptureMode = false;
bool pendingGateUpdate = false;
bool pendingGateLocked = true;
bool lastKnownBackendGateLocked = true;
bool hasKnownBackendGateState = false;

unsigned long doorOpenedTime = 0;
unsigned long lastServerCheck = 0;
unsigned long lastSyncAttempt = 0;
unsigned long rfidCaptureStartedAt = 0;
unsigned long lastGateSyncCheck = 0;

static String padDisplay(String text, uint8_t width = 16) {
  text.trim();
  while (text.length() < width) text += ' ';
  if (text.length() > width) text = text.substring(0, width);
  return text;
}

static String normalizeValue(String value) {
  value.trim();
  value.toUpperCase();
  return value;
}

static bool splitRecord(const String &record, String parts[], uint8_t partCount) {
  int start = 0;
  for (uint8_t i = 0; i < partCount; i++) {
    int sep = record.indexOf('|', start);
    if (i == partCount - 1) {
      parts[i] = record.substring(start);
      return true;
    }
    if (sep < 0) return false;
    parts[i] = record.substring(start, sep);
    start = sep + 1;
  }
  return true;
}

static String makeDeviceId() {
  uint64_t mac = ESP.getEfuseMac();
  char buf[24];
  snprintf(buf, sizeof(buf), "esp32-%04X%08X", (uint16_t)(mac >> 32), (uint32_t)mac);
  return String(buf);
}

static String sanitizeForJson(String value) {
  value.replace("\\", "\\\\");
  value.replace("\"", "\\\"");
  value.replace("\n", "");
  value.replace("\r", "");
  return value;
}

static void display(const char *line1, const char *line2 = nullptr) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(padDisplay(String(line1)));
  if (line2 != nullptr) {
    lcd.setCursor(0, 1);
    lcd.print(padDisplay(String(line2)));
  }
}

static void showReadyState();

static void showTemporaryMessage(const char *line1, const char *line2 = nullptr, uint16_t holdMs = 800) {
  display(line1, line2);
  delay(holdMs);
  showReadyState();
}

static void triggerBuzzer(uint16_t durationMs, uint8_t repeat, uint16_t gap = 100) {
  for (uint8_t i = 0; i < repeat; i++) {
    digitalWrite(config.buzzerPin, HIGH);
    delay(durationMs);
    digitalWrite(config.buzzerPin, LOW);
    if (i + 1 < repeat) delay(gap);
  }
}

static void setRelay(bool isLocked) {
  digitalWrite(config.relayPin, isLocked ? HIGH : LOW);
}

static int httpPostJson(const String &url, const String &body, String *response = nullptr, int timeoutMs = 5000) {
  HTTPClient http;
  http.setTimeout(timeoutMs);
  if (!http.begin(url)) return -1;
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  if (response != nullptr) *response = (code > 0) ? http.getString() : "";
  http.end();
  return code;
}

static int httpPatchJson(const String &url, const String &body, int timeoutMs = 3000) {
  HTTPClient http;
  http.setTimeout(timeoutMs);
  if (!http.begin(url)) return -1;
  http.addHeader("Content-Type", "application/json");
  int code = http.sendRequest("PATCH", body);
  http.end();
  return code;
}

static int httpGetJson(const String &url, String *response = nullptr, int timeoutMs = 3000) {
  HTTPClient http;
  http.setTimeout(timeoutMs);
  if (!http.begin(url)) return -1;
  int code = http.GET();
  if (response != nullptr) *response = (code > 0) ? http.getString() : "";
  http.end();
  return code;
}

static bool isNetworkReady() {
  if (WiFi.status() != WL_CONNECTED) {
    display("WiFi terputus");
    triggerBuzzer(600, 1);
    return false;
  }
  return true;
}

static void loadResidentCacheFromText(String payload) {
  residentCacheCount = 0;
  payload.replace("\r", "");
  payload.trim();

  int start = 0;
  while (start < (int)payload.length() && residentCacheCount < maxResidentCache) {
    int end = payload.indexOf('\n', start);
    String line = (end >= 0) ? payload.substring(start, end) : payload.substring(start);
    line.trim();
    if (line.length() > 0) {
      String parts[4];
      if (splitRecord(line, parts, 4)) {
        residentCache[residentCacheCount].residentId = parts[0];
        residentCache[residentCacheCount].rfidCode = normalizeValue(parts[1]);
        residentCache[residentCacheCount].pin = parts[2];
        residentCache[residentCacheCount].roomNumber = parts[3];
        residentCacheCount++;
      }
    }
    if (end < 0) break;
    start = end + 1;
  }
}

static void saveResidentCache() {
  String raw;
  for (uint8_t i = 0; i < residentCacheCount; i++) {
    if (i > 0) raw += '\n';
    raw += residentCache[i].residentId + "|" + residentCache[i].rfidCode + "|" + residentCache[i].pin + "|" + residentCache[i].roomNumber;
  }
  prefs.putString("resident_cache", raw);
}

static void savePendingLogs() {
  String raw;
  for (uint8_t i = 0; i < pendingLogCount; i++) {
    if (i > 0) raw += '\n';
    raw += String(pendingLogs[i].sourceLogId) + "|" + pendingLogs[i].residentId + "|" + pendingLogs[i].method + "|" + (pendingLogs[i].granted ? "1" : "0") + "|" + String(pendingLogs[i].similarity);
  }
  prefs.putString("pending_logs", raw);
  prefs.putInt("next_log_id", nextOfflineLogId);
}

static void savePendingGateStatus() {
  String v = pendingGateUpdate ? "1|" + String(pendingGateLocked ? "1" : "0") : "0|0";
  prefs.putString("pending_gate", v);
}

static void loadPendingGateStatus() {
  String v = prefs.getString("pending_gate", "0|0");
  int sep = v.indexOf('|');
  if (sep < 0) {
    pendingGateUpdate = false;
    pendingGateLocked = true;
    return;
  }
  pendingGateUpdate = (v.substring(0, sep) == "1");
  pendingGateLocked = (v.substring(sep + 1) == "1");
}

static void enqueueOfflineLog(const String &residentId, const String &method, bool granted, int similarity) {
  if (pendingLogCount >= maxPendingLogs) {
    for (uint8_t i = 1; i < pendingLogCount; i++) pendingLogs[i - 1] = pendingLogs[i];
    pendingLogCount--;
  }
  pendingLogs[pendingLogCount] = {nextOfflineLogId++, residentId, method, granted, similarity};
  pendingLogCount++;
  savePendingLogs();
}

static void showReadyState() {
  if (isRfidCaptureMode) {
    display("Mode RFID", "Tempel kartu");
    return;
  }

  bool doorIsOpen = isAccessGranted || digitalRead(config.reedSwitchPin) == HIGH;
  if (doorIsOpen) {
    display("Kunci: Terbuka");
  } else {
    display("Kunci: Terkunci", serverOnline ? "A: Wajah" : "B: PIN RFID");
  }
}

static void fetchResidentCacheFromServer() {
  if (WiFi.status() != WL_CONNECTED) return;

  String payload;
  int code = -1;
  {
    HTTPClient http;
    http.setTimeout(5000);
    if (!http.begin(config.urlResidentsCache())) return;
    code = http.GET();
    payload = (code == 200) ? http.getString() : "";
    http.end();
  }

  if (code == 200 && payload.length() > 0) {
    loadResidentCacheFromText(payload);
    saveResidentCache();
  }
}

static bool syncPendingLogsToServer() {
  if (!serverOnline || pendingLogCount == 0 || WiFi.status() != WL_CONNECTED) return false;

  String payload = "{\"items\":[";
  for (uint8_t i = 0; i < pendingLogCount; i++) {
    if (i > 0) payload += ',';
    String safeResidentId = sanitizeForJson(pendingLogs[i].residentId);
    String safeMethod = sanitizeForJson(pendingLogs[i].method);

    payload += "{\"source_device_id\":\"" + sanitizeForJson(deviceId) + "\",";
    payload += "\"source_log_id\":" + String(pendingLogs[i].sourceLogId) + ",";
    payload += "\"resident_id\":" + (safeResidentId.length() > 0 ? "\"" + safeResidentId + "\"" : "null") + ",";
    payload += "\"method\":\"" + safeMethod + "\",";
    payload += "\"granted\":" + String(pendingLogs[i].granted ? "true" : "false") + ",";
    payload += "\"similarity\":" + String(pendingLogs[i].similarity) + ",";
    payload += "\"image_path\":null}";
  }
  payload += "]}";

  String response;
  int code = httpPostJson(config.urlAccessLogSync(), payload, &response, 5000);
  if (code == 200) {
    pendingLogCount = 0;
    savePendingLogs();
    return true;
  }

  return false;
}

static bool updateGateStatus(bool isLocked) {
  if (!isNetworkReady()) {
    pendingGateUpdate = true;
    pendingGateLocked = isLocked;
    savePendingGateStatus();
    return false;
  }

  String body = String("{\"is_locked\":") + (isLocked ? "true" : "false") + "}";
  int code = httpPatchJson(config.urlGateStatus(), body, 3000);
  if (code == 200) {
    pendingGateUpdate = false;
    savePendingGateStatus();
    return true;
  }

  // queue for retry
  pendingGateUpdate = true;
  pendingGateLocked = isLocked;
  savePendingGateStatus();
  return false;
}

static void syncGateStatusFromServer() {
  if (!serverOnline || WiFi.status() != WL_CONNECTED) return;

  String payload;
  int code = httpGetJson(config.urlGateStatus(), &payload, 3000);
  if (code != 200) return;

  bool locked = payload.indexOf("\"locked\":true") >= 0;
  bool changed = !hasKnownBackendGateState || locked != lastKnownBackendGateLocked;

  hasKnownBackendGateState = true;
  lastKnownBackendGateLocked = locked;

  if (!changed) return;

  setRelay(locked);
  isAccessGranted = !locked;
  showReadyState();
}

static void refreshServerState() {
  if (WiFi.status() != WL_CONNECTED) return;

  String payload;
  int code = -1;
  {
    HTTPClient http;
    http.setTimeout(3000);
    if (!http.begin(config.urlHealth())) return;
    code = http.GET();
    payload = (code > 0) ? http.getString() : "";
    http.end();
  }

  if (code == 200 && payload.indexOf("\"status\":\"ok\"") >= 0) {
    serverOnline = true;
    fetchResidentCacheFromServer();
    syncGateStatusFromServer();
  } else {
    serverOnline = false;
  }
}

static void stopRfidCaptureMode(const char *line1 = nullptr, const char *line2 = nullptr) {
  isRfidCaptureMode = false;
  rfidCaptureStartedAt = 0;
  if (line1 != nullptr) {
    showTemporaryMessage(line1, line2, 1200);
    return;
  }
  showReadyState();
}

static void verifyFaceOnline() {
  display("Verifikasi wajah", "Mohon tunggu");
  if (!isNetworkReady()) {
    showReadyState();
    return;
  }

  String payload;
  int code = httpPostJson(config.urlFace(), "{}", &payload, 5000);
  if (code <= 0) {
    display("Koneksi gagal", "Coba lagi");
    triggerBuzzer(250, 2, 80);
    delay(1800);
    showReadyState();
    return;
  }

  if (code >= 500) {
    display("Masalah server", "Coba lagi");
    triggerBuzzer(250, 2, 80);
    delay(1800);
    showReadyState();
    return;
  }

  if (code != 200) {
    display("Verifikasi gagal", "Coba lagi");
    triggerBuzzer(250, 2, 80);
    delay(1800);
    showReadyState();
    return;
  }

  String compact = payload;
  compact.replace(" ", "");
  if (compact.indexOf("\"granted\":true") >= 0) {
    isAccessGranted = true;
    setRelay(false);
    display("Kunci: Terbuka", "Silahkan masuk");
    triggerBuzzer(180, 3, 80);
    updateGateStatus(false);
  } else {
    display("Akses ditolak", "Wajah tidak cocok");
    triggerBuzzer(700, 2, 120);
  }

  delay(1800);
  showReadyState();
}

static void monitorGate() {
  static int lastState = -1;
  static unsigned long alarmStartTime = 0;
  bool doorIsOpen = digitalRead(config.reedSwitchPin) == HIGH;

  if ((int)doorIsOpen != lastState) {
    lastState = (int)doorIsOpen;
    if (doorIsOpen) {
      display("Pintu terbuka");
      doorOpenedTime = millis();
      isAccessGranted = false;
      alarmStartTime = 0;
      digitalWrite(config.buzzerPin, LOW);
    } else {
      doorOpenedTime = 0;
      isBuzzerAlarmActive = false;
      alarmStartTime = 0;
      digitalWrite(config.buzzerPin, LOW);
      setRelay(true);
      if (!isAccessGranted) {
        display("Kunci: Terkunci");
        updateGateStatus(true);
        delay(500);
        showReadyState();
      }
    }
  }

  if (doorIsOpen && doorOpenedTime > 0 && !isBuzzerAlarmActive && millis() - doorOpenedTime > config.doorOpenLimit) {
    isBuzzerAlarmActive = true;
    alarmStartTime = millis();
    display("Alarm!", "Tutup pintu");
  }

  if (isBuzzerAlarmActive && alarmStartTime > 0) {
    static unsigned long lastBlink = 0;
    if (millis() - lastBlink > 400) {
      lastBlink = millis();
      digitalWrite(config.buzzerPin, !digitalRead(config.buzzerPin));
    }
  }
}

static void handleKeypad() {
  if (isAccessGranted || digitalRead(config.reedSwitchPin) == HIGH) return;

  char key = keypad.getKey();
  if (!key) return;

  triggerBuzzer(40, 1);

  if (key == 'D' && !isRfidCaptureMode) {
    if (serverOnline) {
      isRfidCaptureMode = true;
      rfidCaptureStartedAt = millis();
      currentInputPin = "";
      display("Mode RFID", "Tempel kartu");
    } else {
      showTemporaryMessage("Mode offline", "D hanya online");
    }
    return;
  }

    if (isRfidCaptureMode) {
    if (key == 'C') {
      display("Batal", "Pembacaan batal");
      delay(400);
      stopRfidCaptureMode();
    } else {
      display("Mode RFID", "Tekan C batal");
    }
    return;
  }

  if (serverOnline) {
    if (key == 'A') {
      currentInputPin = "";
      verifyFaceOnline();
    } else {
      showTemporaryMessage("Server online", "A: Wajah");
    }
    return;
  }

  if (key == 'A') {
    currentInputPin = "";
    showTemporaryMessage("Mode offline", "B: PIN RFID");
  } else if (key == 'B') {
    if (currentInputPin.length() >= 4) {
      String pinToVerify = currentInputPin;
      currentInputPin = "";
      ResidentCacheItem resident;
      bool found = false;
      for (uint8_t i = 0; i < residentCacheCount; i++) {
        if (residentCache[i].pin == pinToVerify) {
          resident = residentCache[i];
          found = true;
          break;
        }
      }

      if (found) {
        enqueueOfflineLog(resident.residentId, "PIN", true, 100);
        isAccessGranted = true;
        setRelay(false);
        display("Kunci: Terbuka", "PIN diterima");
        triggerBuzzer(180, 3, 80);
      } else {
        enqueueOfflineLog("", "PIN", false, 0);
        display("Akses ditolak", "PIN salah");
        triggerBuzzer(700, 2, 120);
      }
      delay(1200);
      showReadyState();
    } else {
      display("PIN 4 digit");
      triggerBuzzer(250, 1);
      delay(500);
      showReadyState();
    }
  } else if (key == 'C') {
    currentInputPin = "";
    showTemporaryMessage("PIN dihapus");
  } else if (isdigit(key) && currentInputPin.length() < 8) {
    currentInputPin += key;
    String masked;
    for (uint8_t i = 0; i < currentInputPin.length(); i++) masked += '*';
    display("Masukkan PIN:", masked.c_str());
  }
}

static void handleRFID() {
  if (isAccessGranted || digitalRead(config.reedSwitchPin) == HIGH) return;

  if (isRfidCaptureMode && rfidCaptureStartedAt > 0 && millis() - rfidCaptureStartedAt > 30000) {
    display("Waktu habis", "Coba lagi");
    delay(400);
    stopRfidCaptureMode();
    return;
  }

  if (isRfidCaptureMode && !serverOnline) {
    stopRfidCaptureMode("Mode offline", "Capture batal");
    return;
  }

  if (!mfrc522.PICC_IsNewCardPresent() || !mfrc522.PICC_ReadCardSerial()) return;

  String uid;
  for (uint8_t i = 0; i < mfrc522.uid.size; i++) {
    if (mfrc522.uid.uidByte[i] < 0x10) uid += '0';
    uid += String(mfrc522.uid.uidByte[i], HEX);
  }
  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();
  uid = normalizeValue(uid);

  if (isRfidCaptureMode) {
    display("UID diterima", uid.c_str());
    triggerBuzzer(100, 2);
    delay(500);
    if (WiFi.status() == WL_CONNECTED) {
      String response;
      int code = httpPostJson(config.urlRfidCapture(), String("{\"rfid_code\":\"") + sanitizeForJson(uid) + "\"}", &response, 5000);
      if (code == 200) stopRfidCaptureMode("Kirim berhasil", "Ke server");
      else stopRfidCaptureMode("Kirim gagal", "Periksa koneksi");
    } else {
      stopRfidCaptureMode("Kirim gagal", "Periksa koneksi");
    }
  } else if (serverOnline) {
    showTemporaryMessage("Server online", "RFID nonaktif");
  } else {
    ResidentCacheItem resident;
    bool found = false;
    for (uint8_t i = 0; i < residentCacheCount; i++) {
      if (residentCache[i].rfidCode == uid) {
        resident = residentCache[i];
        found = true;
        break;
      }
    }

    if (found) {
      enqueueOfflineLog(resident.residentId, "RFID", true, 100);
      isAccessGranted = true;
      setRelay(false);
      display("Kunci: Terbuka", "RFID diterima");
      triggerBuzzer(180, 3, 80);
    } else {
      enqueueOfflineLog("", "RFID", false, 0);
      display("Akses ditolak", "Kartu tidak dikenal");
      triggerBuzzer(700, 2, 120);
    }
    delay(1200);
    showReadyState();
  }
}

static void handleDoorExit() {
  if (isAccessGranted || digitalRead(config.doorExitPin) == HIGH) return;

  enqueueOfflineLog("", "EXIT_BUTTON", true, 100);
  isAccessGranted = true;
  setRelay(false);
  display("Pintu keluar", "Kunci: Terbuka");
  triggerBuzzer(180, 2, 80);
  updateGateStatus(false);
  delay(500);
  showReadyState();
}

void setup() {
  Serial.begin(115200);
  prefs.begin("smartstay", false);
  deviceId = makeDeviceId();

  String residentRaw = prefs.getString("resident_cache", "");
  if (residentRaw.length() > 0) loadResidentCacheFromText(residentRaw);

  pendingLogCount = 0;
  String pendingRaw = prefs.getString("pending_logs", "");
  pendingRaw.replace("\r", "");
  pendingRaw.trim();

  int start = 0;
  while (start < (int)pendingRaw.length() && pendingLogCount < maxPendingLogs) {
    int end = pendingRaw.indexOf('\n', start);
    String line = (end >= 0) ? pendingRaw.substring(start, end) : pendingRaw.substring(start);
    line.trim();
    if (line.length() > 0) {
      String parts[5];
      if (splitRecord(line, parts, 5)) {
        pendingLogs[pendingLogCount].sourceLogId = parts[0].toInt();
        pendingLogs[pendingLogCount].residentId = parts[1];
        pendingLogs[pendingLogCount].method = parts[2];
        pendingLogs[pendingLogCount].granted = (parts[3] == "1");
        pendingLogs[pendingLogCount].similarity = parts[4].toInt();
        pendingLogCount++;
      }
    }
    if (end < 0) break;
    start = end + 1;
  }

  nextOfflineLogId = prefs.getInt("next_log_id", 1);
  if (nextOfflineLogId < 1) nextOfflineLogId = 1;
  loadPendingGateStatus();

  lcd.init();
  lcd.backlight();
  display("Sistem siap");

  SPI.begin(config.sck, config.miso, config.mosi, config.rfidSda);
  mfrc522.PCD_Init();
  pinMode(config.buzzerPin, OUTPUT);
  pinMode(config.relayPin, OUTPUT);
  pinMode(config.doorExitPin, INPUT_PULLUP);

  digitalWrite(config.buzzerPin, LOW);
  setRelay(true);

  display("Hubungkan WiFi");
  WiFi.begin(config.ssid, config.pass);
  unsigned long wifiStart = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
    delay(250);
    triggerBuzzer(40, 1);
  }

  if (WiFi.status() == WL_CONNECTED) {
    refreshServerState();
    display("Kunci: Terkunci", serverOnline ? "A: Wajah" : "B: PIN RFID");
    delay(1000);
  }

  showReadyState();
  triggerBuzzer(80, 2, 80);
}

void loop() {
  if (millis() - lastServerCheck > 30000) {
    lastServerCheck = millis();
    bool prevOnline = serverOnline;
    refreshServerState();
    if (serverOnline != prevOnline) {
      showReadyState();
      if (serverOnline) {
        if (pendingLogCount > 0) {
          lastSyncAttempt = millis();
          syncPendingLogsToServer();
        }
        if (pendingGateUpdate) {
          updateGateStatus(pendingGateLocked);
        }
      }
    }
  }

  if (serverOnline && millis() - lastGateSyncCheck > 5000) {
    lastGateSyncCheck = millis();
    syncGateStatusFromServer();
  }

  if (serverOnline && pendingLogCount > 0 && millis() - lastSyncAttempt > 10000) {
    lastSyncAttempt = millis();
    syncPendingLogsToServer();
  }

  if (serverOnline && pendingGateUpdate && millis() - lastSyncAttempt > 10000) {
    // retry pending gate update (rate-limited together with log sync)
    updateGateStatus(pendingGateLocked);
  }

  monitorGate();
  handleDoorExit();
  handleKeypad();
  handleRFID();
}