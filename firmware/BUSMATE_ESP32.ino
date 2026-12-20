/*
 * BUSMATE — Smart Bus Stop Reminder (ESP32 Firmware)
 * Board  : ESP32-D0WD-V3 (rev v3.0), COM10
 * Audio  : DFPlayer Mini MP3 module over UART2 (/MP3/XXXX.mp3)
 * Voice  : en-IN-NeerjaNeural (reusable phrase + number + destination clips)
 * Cloud  : Firebase Auth (Email/Password REST) + Realtime Database REST
 * Time   : NTP synchronized to Asia/Kolkata (IST, UTC+05:30)
 *
 * Security:
 *   - Credentials live ONLY in local firmware/config.h (excluded from Git).
 *   - Never embeds a Firebase service-account private key.
 *   - Never uses a publicly writable database.
 *
 * Serial Monitor Commands (115200 baud):
 *   HELP                  Show commands
 *   STATUS                Print Wi-Fi, NTP, Firebase, DFPlayer & schedule summary
 *   SYNC                  Force immediate Firebase schedule pull
 *   LIST                  List cached/active schedules
 *   TEST_TRACK <num>      Play /MP3/XXXX.mp3 (e.g., TEST_TRACK 1)
 *   TEST_NUM <0-59>       Play number clip (e.g., TEST_NUM 30)
 *   TEST_DEST <name>      Play destination clip (e.g., TEST_DEST Yelahanka)
 *   TEST_ANNOUNCE         Play full sample: Yelahanka at 06:30 PM
 *   VOL <0-30>            Set DFPlayer speaker volume
 *   STOP                  Stop current playback & clear audio queue
 *   CLEAR_HISTORY         Clear persisted triggered-reminder history
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>

#if __has_include("config.h")
  #include "config.h"
#else
  #error "Missing firmware/config.h! Copy firmware/config.example.h to firmware/config.h and configure Wi-Fi, Firebase, and DFPlayer GPIO pins."
#endif

#include "audio_manager.h"
#include "audio_tracks.h"

// ============================================================================
// Constants & Data Structures
// ============================================================================
// Safe defaults for manual hardware demo trigger (keeps existing config.h compatible)
#ifndef DB_PATH_MANUAL_COMMAND
  #define DB_PATH_MANUAL_COMMAND      "/busReminder/manualCommand"
#endif
#ifndef DB_PATH_MANUAL_CMD_STATUS
  #define DB_PATH_MANUAL_CMD_STATUS   "/busReminder/manualCommandStatus"
#endif
#ifndef MANUAL_CMD_POLL_INTERVAL_MS
  #define MANUAL_CMD_POLL_INTERVAL_MS 3000UL
#endif
#ifndef MANUAL_CMD_MAX_AGE_SEC
  #define MANUAL_CMD_MAX_AGE_SEC      120L
#endif

static constexpr size_t MAX_SCHEDULES = 32;
static constexpr size_t MAX_TRIGGER_HISTORY = 24;
static constexpr time_t MIN_VALID_EPOCH = 1700000000L; // 2023-11-14
static constexpr uint8_t LEAD_MINUTES = 1;

static const char* DAY_NAMES[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

struct BusSchedule {
  char id[48];
  char busName[40];
  char destination[64];
  uint8_t hour24;
  uint8_t minute;
  uint8_t dayMask;      // bit 0=Sun, bit 1=Mon, ..., bit 6=Sat
  bool active;
  uint8_t leadMinutes;
  bool audioAvailable;
};

// ============================================================================
// Global State
// ============================================================================
AudioManager audioMgr(DFPLAYER_RX_PIN, DFPLAYER_TX_PIN, DFPLAYER_BUSY_PIN, DFPLAYER_VOLUME);
Preferences prefs;

BusSchedule g_schedules[MAX_SCHEDULES];
size_t g_scheduleCount = 0;

String g_idToken = "";
String g_refreshToken = "";
unsigned long g_lastAuthMs = 0;
bool g_authValid = false;

bool g_wifiWasConnected = false;
unsigned long g_lastWifiAttemptMs = 0;
unsigned long g_lastScheduleSyncMs = 0;
unsigned long g_lastStatusPushMs = 0;
unsigned long g_lastReminderCheckMs = 0;
unsigned long g_lastNtpLogMs = 0;

bool g_timeSynced = false;
String g_lastScheduleSyncIso = "";
String g_lastAnnouncement = "";
String g_lastAnnouncementStatus = "IDLE";
bool g_statusDirty = false;
bool g_forceSyncRequested = false;

String g_triggerHistory[MAX_TRIGGER_HISTORY];
size_t g_triggerHistoryCount = 0;

// Manual hardware demo command state (persists last processed ID in NVS)
String g_lastManualCommandId = "";
String g_activeManualCmdId = "";
String g_activeManualCmdDest = "";
String g_activeManualCmdTime = "";
String g_pendingManualCmdId = "";
String g_pendingManualCmdDest = "";
String g_pendingManualCmdTime = "";
String g_pendingManualCmdStatus = "";
String g_pendingManualCmdMessage = "";
bool g_manualCmdStatusDirty = false;
unsigned long g_lastManualCmdPollMs = 0;

String g_serialBuffer = "";

// ============================================================================
// Time Helpers (Asia/Kolkata IST)
// ============================================================================
bool getLocalIstTime(struct tm& outTm) {
  time_t nowEpoch = time(nullptr);
  if (nowEpoch < MIN_VALID_EPOCH) {
    return false;
  }
  return localtime_r(&nowEpoch, &outTm) != nullptr;
}

String formatIsoIst(const struct tm& t) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d+05:30",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
           t.tm_hour, t.tm_min, t.tm_sec);
  return String(buf);
}

String formatDateIst(const struct tm& t) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  return String(buf);
}

String normalizeDbUrl(const char* rawUrl) {
  String url = String(rawUrl);
  url.trim();
  while (url.endsWith("/")) {
    url.remove(url.length() - 1);
  }
  return url;
}

String normalizePath(const char* rawPath) {
  String p = String(rawPath);
  p.trim();
  if (!p.startsWith("/")) p = "/" + p;
  while (p.endsWith("/")) p.remove(p.length() - 1);
  return p;
}

bool isConfiguredPlaceholder(const char* value) {
  if (!value || !value[0]) return true;
  String s(value);
  return s.indexOf("YOUR_") >= 0 || s.indexOf("your-domain.com") >= 0;
}

// ============================================================================
// NVS Persistence: Trigger History & Cached Schedules
// ============================================================================
void loadTriggerHistory() {
  g_triggerHistoryCount = 0;
  String raw = prefs.getString("trigHist", "");
  if (raw.length() == 0) return;

  int start = 0;
  while (start < (int)raw.length() && g_triggerHistoryCount < MAX_TRIGGER_HISTORY) {
    int sep = raw.indexOf('\n', start);
    String line = (sep == -1) ? raw.substring(start) : raw.substring(start, sep);
    line.trim();
    if (line.length() > 0) {
      g_triggerHistory[g_triggerHistoryCount++] = line;
    }
    if (sep == -1) break;
    start = sep + 1;
  }
  Serial.printf("[NVS] Loaded %u triggered reminder records.\n", (unsigned)g_triggerHistoryCount);
}

void saveTriggerHistory() {
  String out;
  for (size_t i = 0; i < g_triggerHistoryCount; ++i) {
    if (i > 0) out += '\n';
    out += g_triggerHistory[i];
  }
  prefs.putString("trigHist", out);
}

bool wasAlreadyTriggered(const String& key) {
  for (size_t i = 0; i < g_triggerHistoryCount; ++i) {
    if (g_triggerHistory[i] == key) return true;
  }
  return false;
}

void recordTriggered(const String& key) {
  if (wasAlreadyTriggered(key)) return;
  if (g_triggerHistoryCount < MAX_TRIGGER_HISTORY) {
    g_triggerHistory[g_triggerHistoryCount++] = key;
  } else {
    for (size_t i = 1; i < MAX_TRIGGER_HISTORY; ++i) {
      g_triggerHistory[i - 1] = g_triggerHistory[i];
    }
    g_triggerHistory[MAX_TRIGGER_HISTORY - 1] = key;
  }
  saveTriggerHistory();
}

void clearTriggerHistory() {
  g_triggerHistoryCount = 0;
  prefs.remove("trigHist");
  Serial.println("[NVS] Trigger history cleared.");
}

// ============================================================================
// Schedule Parsing & Validation
// ============================================================================
bool parseTimeHHMM(const char* str, uint8_t& outHour, uint8_t& outMin) {
  if (!str) return false;
  int h = -1, m = -1;
  if (sscanf(str, "%d:%d", &h, &m) != 2) return false;
  if (h < 0 || h > 23 || m < 0 || m > 59) return false;
  outHour = (uint8_t)h;
  outMin = (uint8_t)m;
  return true;
}

uint8_t parseDayBit(const char* dayStr) {
  if (!dayStr) return 0;
  for (uint8_t i = 0; i < 7; ++i) {
    if (strncasecmp(dayStr, DAY_NAMES[i], 3) == 0) {
      return (uint8_t)(1U << i);
    }
  }
  return 0;
}

bool parseScheduleEntry(const char* fallbackKey, JsonObjectConst obj, BusSchedule& out) {
  const char* id = obj["id"] | fallbackKey;
  const char* busName = obj["busName"] | "";
  const char* destination = obj["destination"] | "";
  const char* arrivalStr = obj["arrivalTime"] | "";

  uint8_t h = 0, m = 0;
  if (!id || !id[0] || !destination[0] || !parseTimeHHMM(arrivalStr, h, m)) {
    return false;
  }

  uint8_t mask = 0;
  if (obj["operatingDays"].is<JsonArrayConst>()) {
    for (JsonVariantConst d : obj["operatingDays"].as<JsonArrayConst>()) {
      if (d.is<const char*>()) {
        mask |= parseDayBit(d.as<const char*>());
      }
    }
  }
  if (mask == 0) {
    return false;
  }

  memset(&out, 0, sizeof(out));
  strncpy(out.id, id, sizeof(out.id) - 1);
  strncpy(out.busName, busName[0] ? busName : id, sizeof(out.busName) - 1);
  strncpy(out.destination, destination, sizeof(out.destination) - 1);
  out.hour24 = h;
  out.minute = m;
  out.dayMask = mask;
  out.active = obj["active"] | false;
  int lead = obj["announcementLeadMinutes"] | LEAD_MINUTES;
  out.leadMinutes = (lead >= 1 && lead <= 15) ? (uint8_t)lead : LEAD_MINUTES;
  out.audioAvailable = (AudioManager::findDestinationTrack(out.destination) != 0);
  return true;
}

bool applySchedulesJson(const String& payload, bool saveToCache) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.printf("[SCHED] JSON parse error: %s\n", err.c_str());
    return false;
  }

  BusSchedule parsed[MAX_SCHEDULES];
  size_t count = 0;

  if (doc.isNull()) {
    count = 0;
  } else if (doc.is<JsonObjectConst>()) {
    for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
      if (count >= MAX_SCHEDULES) break;
      if (!kv.value().is<JsonObjectConst>()) continue;
      BusSchedule item;
      if (parseScheduleEntry(kv.key().c_str(), kv.value().as<JsonObjectConst>(), item)) {
        parsed[count++] = item;
      } else {
        Serial.printf("[SCHED] Skipped invalid schedule key '%s'\n", kv.key().c_str());
      }
    }
  } else if (doc.is<JsonArrayConst>()) {
    size_t idx = 0;
    for (JsonVariantConst v : doc.as<JsonArrayConst>()) {
      if (count >= MAX_SCHEDULES) break;
      if (!v.is<JsonObjectConst>()) { idx++; continue; }
      char keyBuf[16];
      snprintf(keyBuf, sizeof(keyBuf), "idx-%u", (unsigned)idx);
      BusSchedule item;
      if (parseScheduleEntry(keyBuf, v.as<JsonObjectConst>(), item)) {
        parsed[count++] = item;
      }
      idx++;
    }
  } else {
    Serial.println("[SCHED] Unexpected JSON root type.");
    return false;
  }

  bool changed = (count != g_scheduleCount);
  if (!changed) {
    for (size_t i = 0; i < count; ++i) {
      if (memcmp(&parsed[i], &g_schedules[i], sizeof(BusSchedule)) != 0) {
        changed = true;
        break;
      }
    }
  }

  memcpy(g_schedules, parsed, sizeof(BusSchedule) * count);
  g_scheduleCount = count;

  if (saveToCache && payload.length() < 12000) {
    prefs.putString("schedCache", payload);
  }

  if (changed) {
    Serial.printf("[SCHED] Schedule list updated (%u valid entries):\n", (unsigned)g_scheduleCount);
    for (size_t i = 0; i < g_scheduleCount; ++i) {
      const BusSchedule& s = g_schedules[i];
      Serial.printf("  - [%s] %s -> %s @ %02u:%02u | %s | audio=%s\n",
                    s.id, s.busName, s.destination, s.hour24, s.minute,
                    s.active ? "ACTIVE" : "inactive",
                    s.audioAvailable ? "OK" : "MISSING");
    }
    g_statusDirty = true;
  }

  return true;
}

void loadCachedSchedules() {
  String cached = prefs.getString("schedCache", "");
  if (cached.length() == 0) {
    Serial.println("[NVS] No cached schedules stored yet.");
    return;
  }
  Serial.println("[NVS] Loading cached schedules for offline resilience...");
  applySchedulesJson(cached, false);
}

// ============================================================================
// HTTPS Helper (Firebase Auth + Realtime DB REST)
// ============================================================================
void configureTlsClient(WiFiClientSecure& client) {
#if defined(FIREBASE_ROOT_CA_PEM) && (FIREBASE_ALLOW_INSECURE_TLS == 0)
  client.setCACert(FIREBASE_ROOT_CA_PEM);
#else
  client.setInsecure();
#endif
}

bool firebaseSignIn() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (isConfiguredPlaceholder(FIREBASE_API_KEY) ||
      isConfiguredPlaceholder(FIREBASE_AUTH_EMAIL) ||
      isConfiguredPlaceholder(FIREBASE_AUTH_PASSWORD)) {
    return false;
  }

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(6000);

  String url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + FIREBASE_API_KEY;
  if (!http.begin(client, url)) {
    Serial.println("[AUTH] HTTP begin failed.");
    return false;
  }
  http.addHeader("Content-Type", "application/json");

  JsonDocument req;
  req["email"] = FIREBASE_AUTH_EMAIL;
  req["password"] = FIREBASE_AUTH_PASSWORD;
  req["returnSecureToken"] = true;
  String body;
  serializeJson(req, body);

  int code = http.POST(body);
  String resp = http.getString();
  http.end();

  if (code != 200) {
    Serial.printf("[AUTH] Firebase sign-in failed (HTTP %d): %s\n", code, resp.c_str());
    g_authValid = false;
    return false;
  }

  JsonDocument res;
  if (deserializeJson(res, resp)) {
    Serial.println("[AUTH] Failed to parse auth response.");
    return false;
  }

  g_idToken = String(res["idToken"] | "");
  g_refreshToken = String(res["refreshToken"] | "");
  g_authValid = (g_idToken.length() > 20);
  g_lastAuthMs = millis();

  if (g_authValid) {
    Serial.println("[AUTH] Firebase Email/Password authentication succeeded.");
  }
  return g_authValid;
}

bool firebaseRefreshIdToken() {
  if (g_refreshToken.length() == 0) {
    return firebaseSignIn();
  }
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(6000);

  String url = String("https://securetoken.googleapis.com/v1/token?key=") + FIREBASE_API_KEY;
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  String body = String("grant_type=refresh_token&refresh_token=") + g_refreshToken;
  int code = http.POST(body);
  String resp = http.getString();
  http.end();

  if (code != 200) {
    Serial.printf("[AUTH] Token refresh failed (HTTP %d); retrying full sign-in.\n", code);
    return firebaseSignIn();
  }

  JsonDocument res;
  if (deserializeJson(res, resp)) return firebaseSignIn();

  g_idToken = String(res["id_token"] | "");
  String newRefresh = String(res["refresh_token"] | "");
  if (newRefresh.length() > 0) g_refreshToken = newRefresh;
  g_authValid = (g_idToken.length() > 20);
  g_lastAuthMs = millis();
  if (g_authValid) {
    Serial.println("[AUTH] Firebase ID token refreshed.");
  }
  return g_authValid;
}

bool ensureFirebaseAuth() {
  if (isConfiguredPlaceholder(FIREBASE_DB_URL) || isConfiguredPlaceholder(FIREBASE_API_KEY)) {
    return false;
  }
  if (!g_authValid) {
    return firebaseSignIn();
  }
  if (millis() - g_lastAuthMs >= FIREBASE_AUTH_REFRESH_MS) {
    return firebaseRefreshIdToken();
  }
  return true;
}

bool firebaseFetchSchedules() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (!ensureFirebaseAuth()) return false;

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(6000);

  String url = normalizeDbUrl(FIREBASE_DB_URL) + normalizePath(DB_PATH_SCHEDULES) + ".json?auth=" + g_idToken;
  if (!http.begin(client, url)) {
    Serial.println("[FB] Failed to begin schedule GET.");
    return false;
  }

  int code = http.GET();
  String payload = http.getString();
  http.end();

  if (code == 401) {
    Serial.println("[FB] HTTP 401 Unauthorized — refreshing token.");
    g_authValid = false;
    return false;
  }
  if (code != 200) {
    Serial.printf("[FB] Schedule GET failed (HTTP %d): %s\n", code, payload.c_str());
    return false;
  }

  if (applySchedulesJson(payload, true)) {
    struct tm t;
    if (getLocalIstTime(t)) {
      g_lastScheduleSyncIso = formatIsoIst(t);
    }
    return true;
  }
  return false;
}

bool firebasePushDeviceStatus() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (!ensureFirebaseAuth()) return false;

  JsonDocument doc;
  doc["deviceOnline"] = true;
  doc["wifiConnected"] = (WiFi.status() == WL_CONNECTED);
  doc["timeSynchronized"] = g_timeSynced;
  doc["dfPlayerReady"] = audioMgr.isReady();
  doc["sdCardDetected"] = audioMgr.isSdDetected();
  doc["scheduleCount"] = (uint32_t)g_scheduleCount;
  doc["lastAnnouncement"] = g_lastAnnouncement;
  doc["lastAnnouncementStatus"] = g_lastAnnouncementStatus;
  doc["audioVoice"] = BusMateAudio::VOICE_NAME;
  doc["rssi"] = WiFi.RSSI();
  doc["uptimeSec"] = (uint32_t)(millis() / 1000UL);

  struct tm t;
  if (getLocalIstTime(t)) {
    doc["lastSeen"] = formatIsoIst(t);
    doc["lastSeenEpoch"] = (int64_t)time(nullptr);
  } else {
    doc["lastSeen"] = "unsynchronized";
    doc["lastSeenEpoch"] = 0;
  }
  if (g_lastScheduleSyncIso.length() > 0) {
    doc["lastScheduleSync"] = g_lastScheduleSyncIso;
  }

  String body;
  serializeJson(doc, body);

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(6000);

  String url = normalizeDbUrl(FIREBASE_DB_URL) + normalizePath(DB_PATH_DEVICE_STATUS) + ".json?auth=" + g_idToken;
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/json");

  int code = http.PUT(body);
  http.end();

  if (code == 401) {
    g_authValid = false;
    return false;
  }
  if (code != 200) {
    Serial.printf("[FB] Status PUT failed (HTTP %d)\n", code);
    return false;
  }
  g_statusDirty = false;
  return true;
}

void recordManualCommandProcessed(const String& cmdId) {
  g_lastManualCommandId = cmdId;
  prefs.putString("lastManCmd", cmdId);
}

bool firebasePushManualCommandStatus(const String& cmdId, const String& status,
                                     const String& destination, const String& scheduledTime,
                                     const String& message) {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (!ensureFirebaseAuth()) return false;
  if (cmdId.length() == 0) return false;

  JsonDocument doc;
  doc["commandId"] = cmdId;
  doc["status"] = status;
  if (destination.length() > 0) doc["destination"] = destination;
  if (scheduledTime.length() > 0) doc["scheduledTime"] = scheduledTime;
  if (message.length() > 0) doc["message"] = message;

  struct tm t;
  if (getLocalIstTime(t)) {
    doc["updatedAt"] = formatIsoIst(t);
    doc["updatedEpoch"] = (int64_t)time(nullptr);
  } else {
    doc["updatedAt"] = "unsynchronized";
    doc["updatedEpoch"] = 0;
  }

  String body;
  serializeJson(doc, body);

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(6000);

  String url = normalizeDbUrl(FIREBASE_DB_URL) + normalizePath(DB_PATH_MANUAL_CMD_STATUS) + ".json?auth=" + g_idToken;
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/json");

  int code = http.PUT(body);
  http.end();

  if (code == 401) {
    g_authValid = false;
    return false;
  }
  if (code != 200) {
    Serial.printf("[DEMO_CMD] Status PUT failed (HTTP %d) — check Firebase rules for %s\n",
                  code, DB_PATH_MANUAL_CMD_STATUS);
    return false;
  }
  Serial.printf("[DEMO_CMD] Reported status '%s' for command %s\n", status.c_str(), cmdId.c_str());
  return true;
}

void firebasePollManualCommand() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!ensureFirebaseAuth()) return;

  WiFiClientSecure client;
  configureTlsClient(client);
  HTTPClient http;
  http.setTimeout(5000);

  String url = normalizeDbUrl(FIREBASE_DB_URL) + normalizePath(DB_PATH_MANUAL_COMMAND) + ".json?auth=" + g_idToken;
  if (!http.begin(client, url)) return;

  int code = http.GET();
  String payload = http.getString();
  http.end();

  if (code == 401) {
    g_authValid = false;
    return;
  }
  if (code == 403) {
    static unsigned long lastPermWarnMs = 0;
    if (millis() - lastPermWarnMs > 60000UL) {
      lastPermWarnMs = millis();
      Serial.printf("[DEMO_CMD] HTTP 403 Forbidden reading %s — publish the updated Firebase rules first.\n",
                    DB_PATH_MANUAL_COMMAND);
    }
    return;
  }
  if (code != 200 || payload == "null" || payload.length() < 4) {
    return;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload);
  if (err || !doc.is<JsonObjectConst>()) {
    return;
  }

  String cmdId = String(doc["commandId"] | "");
  String cmdStatus = String(doc["status"] | "");
  String dest = String(doc["destination"] | "");
  String timeStr = String(doc["scheduledTime"] | "");
  int64_t createdEpoch = doc["createdEpoch"] | (int64_t)0;

  cmdId.trim();
  dest.trim();
  timeStr.trim();

  if (cmdId.length() == 0 || cmdStatus != "pending") {
    return;
  }

  // Prevent duplicate playback after reconnect or ESP32 reboot
  if (cmdId == g_lastManualCommandId) {
    return;
  }

  // Reject stale commands if NTP time is synced (prevents replaying old commands after outage)
  if (g_timeSynced && createdEpoch > 0) {
    int64_t nowEpoch = (int64_t)time(nullptr);
    int64_t ageSec = nowEpoch - createdEpoch;
    if (ageSec > (int64_t)MANUAL_CMD_MAX_AGE_SEC) {
      recordManualCommandProcessed(cmdId);
      Serial.printf("[DEMO_CMD] Ignored stale command %s (age=%llds > %lds)\n",
                    cmdId.c_str(), (long long)ageSec, (long)MANUAL_CMD_MAX_AGE_SEC);
      firebasePushManualCommandStatus(cmdId, "failed", dest, timeStr,
                                      "Command expired before ESP32 received it.");
      return;
    }
  }

  // Validate destination and HH:MM before accepting
  uint8_t h = 0, m = 0;
  if (dest.length() == 0 || !parseTimeHHMM(timeStr.c_str(), h, m)) {
    recordManualCommandProcessed(cmdId);
    firebasePushManualCommandStatus(cmdId, "failed", dest, timeStr,
                                    "Invalid destination or scheduledTime (expected HH:MM).");
    return;
  }

  // Mark processed in NVS BEFORE playback so a crash/reboot never replays the same command
  recordManualCommandProcessed(cmdId);
  Serial.printf("[DEMO_CMD] Received command %s: %s @ %s\n", cmdId.c_str(), dest.c_str(), timeStr.c_str());

  // Immediately report receipt
  firebasePushManualCommandStatus(cmdId, "received", dest, timeStr,
                                  "ESP32 received demo command.");

  // Do NOT interrupt an announcement already playing
  if (audioMgr.isBusy()) {
    firebasePushManualCommandStatus(cmdId, "failed", dest, timeStr,
                                    "Speaker busy: another announcement is currently playing.");
    return;
  }

  // Reuse existing destination audio guard & 86-track audio manager
  uint16_t destTrack = AudioManager::findDestinationTrack(dest.c_str());
  if (destTrack == 0) {
    String errMsg = String("AUDIO_MISSING:") + dest;
    firebasePushManualCommandStatus(cmdId, "failed", dest, timeStr, errMsg);
    return;
  }

  char labelBuf[128];
  snprintf(labelBuf, sizeof(labelBuf), "DEMO -> %s (%02u:%02u)", dest.c_str(), h, m);

  bool queued = audioMgr.enqueueAnnouncement("DEMO", dest.c_str(), h, m, labelBuf);
  if (!queued) {
    firebasePushManualCommandStatus(cmdId, "failed", dest, timeStr, audioMgr.getLastStatus());
    return;
  }

  g_activeManualCmdId = cmdId;
  g_activeManualCmdDest = dest;
  g_activeManualCmdTime = timeStr;
  g_lastAnnouncement = String(labelBuf);
  g_lastAnnouncementStatus = "PLAYING";
  g_statusDirty = true;

  firebasePushManualCommandStatus(cmdId, "playing", dest, timeStr,
                                  "Playing announcement on ESP32 speaker.");
}

// ============================================================================
// Audio Status Callback
// ============================================================================
void onAudioStatus(const String& label, const String& status) {
  g_lastAnnouncement = label;
  g_lastAnnouncementStatus = status;
  g_statusDirty = true;

  // Report completion/failure for active manual demo announcement
  if (g_activeManualCmdId.length() > 0 && label.startsWith("DEMO ->")) {
    g_pendingManualCmdId = g_activeManualCmdId;
    g_pendingManualCmdDest = g_activeManualCmdDest;
    g_pendingManualCmdTime = g_activeManualCmdTime;
    if (status == "OK") {
      g_pendingManualCmdStatus = "completed";
      g_pendingManualCmdMessage = "Announcement completed on ESP32 speaker.";
    } else {
      g_pendingManualCmdStatus = "failed";
      g_pendingManualCmdMessage = status;
    }
    g_manualCmdStatusDirty = true;
    g_activeManualCmdId = "";
    g_activeManualCmdDest = "";
    g_activeManualCmdTime = "";
  }
}

// ============================================================================
// Non-blocking Wi-Fi & NTP Management
// ============================================================================
void maintainWifiAndNtp() {
  unsigned long now = millis();
  wl_status_t st = WiFi.status();

  if (st == WL_CONNECTED) {
    if (!g_wifiWasConnected) {
      g_wifiWasConnected = true;
      Serial.printf("[WIFI] Connected! IP=%s, RSSI=%d dBm\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI());
      configTzTime(NTP_TZ_INFO, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
      Serial.println("[NTP] Requested time sync (Asia/Kolkata, IST-5:30)...");
      g_forceSyncRequested = true;
      g_statusDirty = true;
    }
  } else {
    if (g_wifiWasConnected) {
      g_wifiWasConnected = false;
      Serial.println("[WIFI] Disconnected! Continuing with cached schedules.");
    }
    if (!isConfiguredPlaceholder(WIFI_SSID) &&
        (now - g_lastWifiAttemptMs >= WIFI_RETRY_INTERVAL_MS || g_lastWifiAttemptMs == 0)) {
      g_lastWifiAttemptMs = now;
      Serial.printf("[WIFI] Connecting to '%s'...\n", WIFI_SSID);
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
  }

  struct tm t;
  bool ok = getLocalIstTime(t);
  if (ok && !g_timeSynced) {
    g_timeSynced = true;
    Serial.printf("[NTP] Time synchronized! Current IST: %s (%s)\n",
                  formatIsoIst(t).c_str(), DAY_NAMES[t.tm_wday]);
    g_statusDirty = true;
  } else if (!ok && g_wifiWasConnected && (now - g_lastNtpLogMs >= 10000UL)) {
    g_lastNtpLogMs = now;
    Serial.println("[NTP] Waiting for valid NTP time sync before enabling announcements...");
  }
}

// ============================================================================
// Reminder Evaluation (Runs Every 1 Second)
// ============================================================================
void checkUpcomingReminders() {
  if (!g_timeSynced) return;

  struct tm nowTm;
  if (!getLocalIstTime(nowTm)) return;

  int nowTotalMin = nowTm.tm_hour * 60 + nowTm.tm_min;
  String todayDate = formatDateIst(nowTm);

  for (size_t i = 0; i < g_scheduleCount; ++i) {
    const BusSchedule& s = g_schedules[i];
    if (!s.active) continue;

    int arrivalTotalMin = (int)s.hour24 * 60 + (int)s.minute;
    int lead = (s.leadMinutes > 0) ? (int)s.leadMinutes : (int)LEAD_MINUTES;
    int announceTotalMin = arrivalTotalMin - lead;
    int arrivalDayOffset = 0;

    if (announceTotalMin < 0) {
      announceTotalMin += 1440;
      arrivalDayOffset = 1; // Announces at 23:59 for tomorrow's 00:00 bus
    }

    if (nowTotalMin != announceTotalMin) {
      continue;
    }

    int arrivalWday = (nowTm.tm_wday + arrivalDayOffset) % 7;
    if ((s.dayMask & (1U << arrivalWday)) == 0) {
      continue;
    }

    char keyBuf[128];
    snprintf(keyBuf, sizeof(keyBuf), "%s|%s|%02u:%02u",
             s.id, todayDate.c_str(), s.hour24, s.minute);
    String triggerKey(keyBuf);

    if (wasAlreadyTriggered(triggerKey)) {
      continue;
    }

    // Mark triggered BEFORE playback so reboot or retry can never double-announce
    recordTriggered(triggerKey);

    char labelBuf[128];
    snprintf(labelBuf, sizeof(labelBuf), "%s -> %s (%02u:%02u)",
             s.busName, s.destination, s.hour24, s.minute);

    Serial.printf("[REMINDER] Triggered! %s at IST %02d:%02d:%02d\n",
                  labelBuf, nowTm.tm_hour, nowTm.tm_min, nowTm.tm_sec);

    bool queued = audioMgr.enqueueAnnouncement(s.busName, s.destination, s.hour24, s.minute, labelBuf);
    g_lastAnnouncement = String(labelBuf);
    g_lastAnnouncementStatus = queued ? "PLAYING" : audioMgr.getLastStatus();
    g_statusDirty = true;
  }
}

// ============================================================================
// Serial Monitor Diagnostics & Testing Commands
// ============================================================================
void printStatus() {
  struct tm t;
  bool hasTime = getLocalIstTime(t);
  Serial.println("\n===== BUSMATE STATUS =====");
  Serial.printf("Wi-Fi      : %s", WiFi.status() == WL_CONNECTED ? "CONNECTED" : "DISCONNECTED");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf(" (IP=%s, RSSI=%d dBm)", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  }
  Serial.println();
  Serial.printf("NTP / IST  : %s\n", hasTime ? formatIsoIst(t).c_str() : "NOT SYNCED");
  Serial.printf("Firebase   : auth=%s, lastSync=%s\n",
                g_authValid ? "OK" : "NO",
                g_lastScheduleSyncIso.length() ? g_lastScheduleSyncIso.c_str() : "never");
  Serial.printf("DFPlayer   : ready=%s, sd=%s, busy=%s, status=%s, errors=%lu\n",
                audioMgr.isReady() ? "YES" : "NO",
                audioMgr.isSdDetected() ? "YES" : "NO",
                audioMgr.isBusy() ? "YES" : "NO",
                audioMgr.getLastStatus().c_str(),
                (unsigned long)audioMgr.getErrorCount());
  Serial.printf("Schedules  : %u loaded | Triggered history: %u\n",
                (unsigned)g_scheduleCount, (unsigned)g_triggerHistoryCount);
  Serial.printf("Last Ann.  : %s (%s)\n",
                g_lastAnnouncement.length() ? g_lastAnnouncement.c_str() : "none",
                g_lastAnnouncementStatus.c_str());
  Serial.println("==========================\n");
}

void handleSerialCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;
  Serial.printf("[CMD] > %s\n", cmd.c_str());

  if (cmd.equalsIgnoreCase("HELP")) {
    Serial.println("Commands: STATUS | SYNC | LIST | REINIT_AUDIO | TEST_TRACK <n> | TEST_NUM <0-59> | TEST_DEST <name> | TEST_ANNOUNCE | VOL <0-30> | STOP | CLEAR_HISTORY");
  } else if (cmd.equalsIgnoreCase("REINIT_AUDIO")) {
    audioMgr.begin();
    g_statusDirty = true;
  } else if (cmd.equalsIgnoreCase("PLAY_MODE GLOBAL")) {
    audioMgr.setUseGlobalIndex(true);
    Serial.println("[CMD] Playback mode set to GLOBAL index (0x03).");
  } else if (cmd.equalsIgnoreCase("PLAY_MODE MP3")) {
    audioMgr.setUseGlobalIndex(false);
    Serial.println("[CMD] Playback mode set to /MP3/XXXX.mp3 folder (0x12).");
  } else if (cmd.equalsIgnoreCase("STATUS")) {
    printStatus();
  } else if (cmd.equalsIgnoreCase("SYNC")) {
    g_forceSyncRequested = true;
    Serial.println("[CMD] Immediate Firebase schedule sync queued.");
  } else if (cmd.equalsIgnoreCase("LIST")) {
    Serial.printf("[CMD] %u schedule(s):\n", (unsigned)g_scheduleCount);
    for (size_t i = 0; i < g_scheduleCount; ++i) {
      const BusSchedule& s = g_schedules[i];
      Serial.printf("  %u. [%s] %s -> %s @ %02u:%02u active=%d mask=0x%02X audio=%s\n",
                    (unsigned)(i + 1), s.id, s.busName, s.destination,
                    s.hour24, s.minute, s.active ? 1 : 0, s.dayMask,
                    s.audioAvailable ? "OK" : "MISSING");
    }
  } else if (cmd.startsWith("TEST_TRACK ") || cmd.startsWith("test_track ")) {
    int trk = cmd.substring(11).toInt();
    if (trk > 0) audioMgr.enqueueTrack((uint16_t)trk, "TEST_TRACK");
  } else if (cmd.startsWith("TEST_NUM ") || cmd.startsWith("test_num ")) {
    int n = cmd.substring(9).toInt();
    if (n >= 0 && n <= 59) audioMgr.enqueueTrack((uint16_t)(BusMateAudio::TRACK_NUM_BASE + n), "TEST_NUM");
  } else if (cmd.startsWith("TEST_DEST ") || cmd.startsWith("test_dest ")) {
    String dest = cmd.substring(10);
    dest.trim();
    uint16_t trk = AudioManager::findDestinationTrack(dest.c_str());
    if (trk == 0) {
      Serial.printf("[CMD] AUDIO MISSING for destination '%s'\n", dest.c_str());
    } else {
      audioMgr.enqueueTrack(trk, dest.c_str());
    }
  } else if (cmd.equalsIgnoreCase("TEST_ANNOUNCE")) {
    audioMgr.enqueueAnnouncement("BMTC 285", "Yelahanka", 18, 30, "TEST: BMTC 285 -> Yelahanka (06:30 PM)");
  } else if (cmd.startsWith("VOL ") || cmd.startsWith("vol ")) {
    int v = cmd.substring(4).toInt();
    audioMgr.setVolume((uint8_t)constrain(v, 0, 30));
  } else if (cmd.equalsIgnoreCase("STOP")) {
    audioMgr.stopAll();
  } else if (cmd.equalsIgnoreCase("CLEAR_HISTORY")) {
    clearTriggerHistory();
  } else {
    Serial.println("[CMD] Unknown command. Type HELP.");
  }
}

void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (g_serialBuffer.length() > 0) {
        handleSerialCommand(g_serialBuffer);
        g_serialBuffer = "";
      }
    } else if (g_serialBuffer.length() < 120) {
      g_serialBuffer += c;
    }
  }
}

// ============================================================================
// Arduino Setup & Loop (Non-blocking & Watchdog Friendly)
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n==========================================");
  Serial.println("  BUSMATE ESP32 Smart Bus Stop Reminder");
  Serial.printf ("  Voice: %s | TZ: %s\n", BusMateAudio::VOICE_NAME, NTP_TZ_INFO);
  Serial.println("==========================================");

  prefs.begin("busmate", false);
  g_lastManualCommandId = prefs.getString("lastManCmd", "");
  if (g_lastManualCommandId.length() > 0) {
    Serial.printf("[NVS] Last processed manual command ID: %s\n", g_lastManualCommandId.c_str());
  }
  loadTriggerHistory();
  loadCachedSchedules();

  audioMgr.setStatusCallback(onAudioStatus);
#ifdef DFPLAYER_USE_GLOBAL_INDEX
  audioMgr.setUseGlobalIndex(DFPLAYER_USE_GLOBAL_INDEX != 0);
#endif
  audioMgr.begin();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (!isConfiguredPlaceholder(WIFI_SSID)) {
    Serial.printf("[WIFI] Starting non-blocking connection to '%s'...\n", WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    g_lastWifiAttemptMs = millis();
  } else {
    Serial.println("[WIFI] WARNING: WIFI_SSID is still a placeholder in config.h.");
  }

  Serial.println("[SYS] Setup complete. Type HELP in Serial Monitor for test commands.");
}

void loop() {
  unsigned long now = millis();

  // Always service serial commands and DFPlayer audio queue first
  pollSerial();
  audioMgr.update();

  // Non-blocking Wi-Fi & NTP checks
  maintainWifiAndNtp();

  // Periodic schedule check (every 1 second)
  if (now - g_lastReminderCheckMs >= 1000UL) {
    g_lastReminderCheckMs = now;
    checkUpcomingReminders();
  }

  // Periodic Firebase schedule sync (skip mid-clip start to keep timing crisp)
  bool wifiOk = (WiFi.status() == WL_CONNECTED);
  bool firebaseConfigured = !isConfiguredPlaceholder(FIREBASE_DB_URL) &&
                            !isConfiguredPlaceholder(FIREBASE_API_KEY);

  if (wifiOk && firebaseConfigured && audioMgr.isQueueEmpty()) {
    // Push manual command completion/failure ASAP after speaker finishes
    if (g_manualCmdStatusDirty) {
      if (firebasePushManualCommandStatus(g_pendingManualCmdId, g_pendingManualCmdStatus,
                                          g_pendingManualCmdDest, g_pendingManualCmdTime,
                                          g_pendingManualCmdMessage)) {
        g_manualCmdStatusDirty = false;
      }
    }

    // Poll manual hardware demo trigger every 3s for fast phone-to-speaker response
    if (now - g_lastManualCmdPollMs >= MANUAL_CMD_POLL_INTERVAL_MS) {
      g_lastManualCmdPollMs = now;
      firebasePollManualCommand();
    }

    if (g_forceSyncRequested || (now - g_lastScheduleSyncMs >= SCHEDULE_SYNC_INTERVAL_MS)) {
      g_forceSyncRequested = false;
      g_lastScheduleSyncMs = now;
      if (firebaseFetchSchedules()) {
        g_statusDirty = true;
      }
    }

    if (g_statusDirty || (now - g_lastStatusPushMs >= STATUS_HEARTBEAT_INTERVAL_MS)) {
      g_lastStatusPushMs = now;
      firebasePushDeviceStatus();
    }
  }

  yield();
}
