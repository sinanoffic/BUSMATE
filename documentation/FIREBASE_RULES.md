# Firebase Backend Setup & Realtime Database Rules

Never make your database publicly readable or writable (`.read: true` / `.write: true`).
Never embed a Firebase service-account private key in ESP32 firmware or frontend code.

---

## 1. Create the Firebase Project (`BUSMATE`)

1. Open [Firebase Console](https://console.firebase.google.com/) and click **Add project** (or **Create a project**).
2. Name it **`BUSMATE`** (Google Analytics optional — can be disabled).
3. Register a **Web app** under **Project Settings → General → Your apps → `</>`**.
   - Copy the config values locally into `frontend/firebase-config.js` (gitignored).
   - Also copy `apiKey` locally into `firmware/config.h` (`FIREBASE_API_KEY`).

---

## 2. Enable Authentication (Email/Password Only)

1. Go to **Build → Authentication → Get started**.
2. Open **Sign-in method** and enable **Email/Password** **only**.
   - Do **NOT** enable Anonymous authentication.
   - Do **NOT** add public self-registration to the web app.
3. Open **Users → Add user** and create **two separate accounts**:
   - **Admin Web User** (for signing into `frontend/index.html` on your phone/laptop). Copy its **User UID**.
   - **ESP32 Device User** (e.g., `esp32@busmate.local` with a strong unique password). Copy its **User UID**.
4. Enter the ESP32 email and password **locally** in `firmware/config.h` (`FIREBASE_AUTH_EMAIL` / `FIREBASE_AUTH_PASSWORD`). Never commit `config.h` or paste the password into chat.

---

## 3. Create Realtime Database (Locked Mode)

1. Go to **Build → Realtime Database → Create Database**.
2. Select a nearby region (e.g., **Singapore `asia-southeast1`** for India).
3. Choose **Start in locked mode** (NOT test mode).
4. Copy the database URL (e.g., `https://busmate-xxxxx-default-rtdb.asia-southeast1.firebasedatabase.app`) locally into:
   - `frontend/firebase-config.js` → `databaseURL`
   - `firmware/config.h` → `FIREBASE_DB_URL`
5. *(Optional)* Import [seed_schedules.example.json](seed_schedules.example.json) at `/busReminder/schedules` via the three-dot menu (**Import JSON**) if you want the 4 default demo schedules preloaded.

---

## 4. Realtime Database Security Rules

Open **Realtime Database → Rules**, replace the two UID placeholders with the UIDs copied in Step 2, and click **Publish**:

```json
{
  "rules": {
    ".read": false,
    ".write": false,
    "busReminder": {
      "schedules": {
        ".read": "auth != null",
        ".write": "auth != null && auth.uid === 'REPLACE_WITH_ADMIN_WEB_USER_UID'",
        "$scheduleId": {
          ".validate": "newData.hasChildren(['id', 'busName', 'destination', 'arrivalTime', 'operatingDays', 'active']) && newData.child('id').isString() && newData.child('busName').isString() && newData.child('destination').isString() && newData.child('arrivalTime').isString() && newData.child('arrivalTime').val().matches(/^([01][0-9]|2[0-3]):[0-5][0-9]$/) && newData.child('active').isBoolean() && newData.child('operatingDays').hasChildren()"
        }
      },
      "deviceStatus": {
        ".read": "auth != null",
        ".write": "auth != null && auth.uid === 'REPLACE_WITH_ESP32_DEVICE_UID'",
        ".validate": "newData.hasChildren(['deviceOnline', 'lastSeen', 'lastSeenEpoch', 'timeSynchronized'])"
      },
      "manualCommand": {
        ".read": "auth != null",
        ".write": "auth != null && auth.uid === 'REPLACE_WITH_ADMIN_WEB_USER_UID'",
        ".validate": "newData.hasChildren(['commandId', 'destination', 'scheduledTime', 'createdAt', 'createdEpoch', 'status']) && newData.child('commandId').isString() && newData.child('destination').isString() && (newData.child('destination').val() === 'Yelahanka' || newData.child('destination').val() === 'Hebbal Ring Road' || newData.child('destination').val() === 'Kengeri' || newData.child('destination').val() === 'Majestic') && newData.child('scheduledTime').isString() && newData.child('scheduledTime').val().matches(/^([01][0-9]|2[0-3]):[0-5][0-9]$/) && newData.child('createdAt').isString() && newData.child('createdEpoch').isNumber() && newData.child('status').val() === 'pending'"
      },
      "manualCommandStatus": {
        ".read": "auth != null",
        ".write": "auth != null && auth.uid === 'REPLACE_WITH_ESP32_DEVICE_UID'",
        ".validate": "newData.hasChildren(['commandId', 'status', 'updatedAt', 'updatedEpoch']) && newData.child('commandId').isString() && (newData.child('status').val() === 'received' || newData.child('status').val() === 'playing' || newData.child('status').val() === 'completed' || newData.child('status').val() === 'failed')"
      }
    }
  }
}
```

### What These Rules Guarantee

- Unauthenticated users cannot read or write anything (root default is `false`).
- Only the **Admin Web User UID** can create, edit, or delete schedules under `/busReminder/schedules/` and trigger demo announcements under `/busReminder/manualCommand/`.
- Only the **ESP32 Device User UID** can write heartbeats and status under `/busReminder/deviceStatus/` and update execution feedback under `/busReminder/manualCommandStatus/`.
- Both authenticated users can read schedules, device status, manual commands, and manual command status.
- Invalid schedule payloads (missing fields, bad `HH:MM` format, empty `operatingDays`) and invalid manual commands (unsupported destination, bad `HH:MM`, non-`pending` status) are rejected by Firebase server-side validation.

---

## 5. Exact Database Schema (Matches Frontend & ESP32 Firmware)

### `/busReminder/schedules/<id>`

| Field | Type | Example |
| --- | --- | --- |
| `id` | string | `"sch-1"` |
| `busName` | string | `"BMTC 285"` |
| `destination` | string | `"Yelahanka"` |
| `arrivalTime` | string (`HH:MM`, 24-hr IST) | `"18:30"` |
| `operatingDays` | string[] | `["Mon","Tue","Wed","Thu","Fri","Sat"]` |
| `active` | boolean | `true` |
| `announcementLeadMinutes` | number | `1` |

### `/busReminder/deviceStatus`

| Field | Type | Purpose |
| --- | --- | --- |
| `deviceOnline` | boolean | `true` when ESP32 is actively publishing |
| `wifiConnected` | boolean | ESP32 Wi-Fi station connection status |
| `rssi` | number | Wi-Fi signal strength (dBm) |
| `timeSynchronized` | boolean | `true` after NTP `Asia/Kolkata` sync |
| `lastSeen` | string | ISO-8601 IST timestamp of last heartbeat |
| `lastSeenEpoch` | number | Unix epoch seconds (frontend marks offline if >90s stale) |
| `lastScheduleSync` | string | ISO-8601 IST timestamp of last successful schedule pull |
| `scheduleCount` | number | Valid schedules currently loaded |
| `dfPlayerReady` | boolean | MP3-TF-16P V3.0 UART initialization status |
| `sdCardDetected` | boolean | microSD card detection status reported by module |
| `lastAnnouncement` | string | Most recent bus announcement label |
| `lastAnnouncementStatus` | string | `"IDLE"`, `"PLAYING"`, `"OK"`, `"AUDIO_MISSING:..."`, or `"DFPLAYER_ERROR:..."` |
| `audioVoice` | string | `"SD-86-track-manifest"` |
| `uptimeSec` | number | Seconds since last ESP32 boot |
