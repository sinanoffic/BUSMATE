#pragma once
// ============================================================================
// BUSMATE ESP32 Local Configuration Template
// Copy this file to firmware/config.h and fill in your real values.
// firmware/config.h is listed in .gitignore — NEVER commit credentials!
// ============================================================================

// --- Wi-Fi Configuration (2.4 GHz network required for ESP32) ---
#define WIFI_SSID               "YOUR_WIFI_SSID"
#define WIFI_PASSWORD           "YOUR_WIFI_PASSWORD"

// --- Firebase Realtime Database Configuration ---
// Use a dedicated Firebase Authentication Email/Password account for the ESP32.
// NEVER embed a Firebase service-account private key.
// NEVER make your Firebase database publicly writable.
#define FIREBASE_API_KEY        "YOUR_FIREBASE_WEB_API_KEY"
#define FIREBASE_DB_URL         "https://YOUR_PROJECT_ID-default-rtdb.YOUR_REGION.firebasedatabase.app"
#define FIREBASE_AUTH_EMAIL     "esp32-device@your-domain.com"
#define FIREBASE_AUTH_PASSWORD  "YOUR_DEVICE_ACCOUNT_PASSWORD"

// Database paths (must match frontend/index.html)
#define DB_PATH_SCHEDULES          "/busReminder/schedules"
#define DB_PATH_DEVICE_STATUS      "/busReminder/deviceStatus"
#define DB_PATH_MANUAL_COMMAND     "/busReminder/manualCommand"
#define DB_PATH_MANUAL_CMD_STATUS  "/busReminder/manualCommandStatus"

// --- TLS Certificate Verification ---
// Set to 0 when you provide FIREBASE_ROOT_CA_PEM in config.h (recommended for production).
// Default 1 uses TLS encryption without pinning a specific root CA (simplifies initial setup).
#define FIREBASE_ALLOW_INSECURE_TLS  1

// --- MP3-TF-16P V3.0 Hardware UART2 Mapping (Verified Pinout) ---
// ESP32 GPIO16 / RX2 <- MP3-TF-16P TX (pin 3)
// ESP32 GPIO17 / TX2 -> 1k ohm resistor -> MP3-TF-16P RX (pin 2)
// DFPLAYER_BUSY_PIN  : Leave as -1 unless BUSY is physically wired to an ESP32 GPIO
#define DFPLAYER_RX_PIN         16
#define DFPLAYER_TX_PIN         17
#define DFPLAYER_BUSY_PIN       -1

// Speaker volume: 0 (mute) to 30 (max). 22-26 is loud & clean on an 8 ohm 3W speaker.
#define DFPLAYER_VOLUME         24

// Playback mode:
// 1 = Global track index (command 0x03) — required for verified 86-track manifest on MP3-TF-16P V3.0
// 0 = /MP3/XXXX.mp3 folder mode (command 0x12)
#define DFPLAYER_USE_GLOBAL_INDEX 1

// --- Timezone & NTP ---
// POSIX timezone string for Asia/Kolkata (UTC+05:30, no DST)
#define NTP_TZ_INFO             "IST-5:30"
#define NTP_SERVER_1            "pool.ntp.org"
#define NTP_SERVER_2            "time.google.com"
#define NTP_SERVER_3            "time.nist.gov"

// --- Sync & Heartbeat Intervals (milliseconds) ---
#define SCHEDULE_SYNC_INTERVAL_MS    15000UL
#define STATUS_HEARTBEAT_INTERVAL_MS 30000UL
#define WIFI_RETRY_INTERVAL_MS       10000UL
#define FIREBASE_AUTH_REFRESH_MS     3000000UL  // 50 minutes (idToken expires at 60 min)
