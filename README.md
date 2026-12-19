# BUSMATE

**ESP32-based timetable-driven bus arrival voice announcement system with Firebase-powered schedule management and a mobile-responsive admin dashboard.**

> **Important:** BUSMATE announces buses strictly according to the **configured timetable** (1 minute before the scheduled arrival time in `Asia/Kolkata` IST). It is **not** a GPS or live bus-tracking system.

---

## Table of Contents

- [Features](#features)
- [System Architecture](#system-architecture)
- [Hardware & Wiring](#hardware--wiring)
- [Repository Structure](#repository-structure)
- [Audio Library (Verified 86-Track Manifest)](#audio-library-verified-86-track-manifest)
- [Firebase Backend Setup](#firebase-backend-setup)
- [ESP32 Firmware Setup](#esp32-firmware-setup)
- [Admin Web Dashboard & Vercel Deployment](#admin-web-dashboard--vercel-deployment)
- [Security Notes](#security-notes)
- [Troubleshooting](#troubleshooting)

---

## Features

- **Timetable Voice Announcements:** Automatically plays modular prerecorded announcements **1 minute before** each active scheduled arrival time (including midnight wraparound `00:00` → `23:59`).
- **Accurate Time Sync:** NTP synchronization using POSIX timezone `IST-5:30` (`Asia/Kolkata`, UTC+05:30).
- **Offline Resilience:** Latest valid schedule JSON is cached in ESP32 NVS (`Preferences`), and triggered-reminder history is persisted across reboots to prevent duplicate announcements.
- **Role-Separated Firebase Backend:** Separate Email/Password accounts for the Admin web dashboard (read/write schedules) and the ESP32 device (read schedules, write heartbeat status).
- **Mobile-Responsive Admin Dashboard:** Create, edit, one-tap activate/deactivate, and delete bus schedules from any phone or desktop over HTTPS via Vercel.
- **Live ESP32 Status:** Displays online/offline state, staleness detection (>90s), last seen time, NTP sync state, and last announcement status.
- **Safe Audio Guard:** If a destination lacks a prerecorded track, the ESP32 reports `AUDIO_MISSING:<destination>` instead of playing a wrong announcement.

---

## System Architecture

```mermaid
flowchart LR
    Admin["Admin Phone / Desktop Browser"] -->|HTTPS| Vercel["Vercel Hosted Dashboard (frontend/)"]
    Vercel -->|Firebase Auth + RTDB SDK| Firebase["Firebase RTDB (asia-southeast1)"]
    ESP32["ESP32 DevKit V1"] -->|HTTPS REST + Auth Token| Firebase
    NTP["NTP Servers (IST-5:30)"] -->|UDP 123| ESP32
    ESP32 -->|UART2 9600 bps (Global Index 0x03)| MP3["MP3-TF-16P V3.0"]
    SD["4 GB microSD (FAT32, 86 tracks)"] --> MP3
    MP3 --> Speaker["8 ohm 3W Speaker"]
```

- **Admin Dashboard** (`frontend/`) writes bus timetables to `/busReminder/schedules`.
- **ESP32 Firmware** (`firmware/`) polls `/busReminder/schedules` every 15 seconds, caches schedules in NVS, and pushes device health heartbeats to `/busReminder/deviceStatus` every 30 seconds.
- **MP3-TF-16P V3.0** plays sequential tracks using **global-index playback (`0x03`)** based on exact clip durations compiled into `firmware/audio_tracks.h`.

---

## Hardware & Wiring

### Bill of Materials

| Component | Specification |
| --- | --- |
| Microcontroller | ESP32 DevKit V1 (`ESP32-D0WD-V3`) |
| Audio Module | MP3-TF-16P V3.0 (DFPlayer Mini compatible) |
| Speaker | 8 Ω, 3 W speaker |
| Storage | 4 GB microSD card, formatted as **FAT32** |
| Passive Component | 1 kΩ resistor (in series on ESP32 TX → MP3 RX) |
| Power | Stable 5 V supply (USB or regulated 5 V) with common ground |

### Verified Pinout Table

| ESP32 DevKit V1 | Connection | MP3-TF-16P V3.0 / Component | Notes |
| --- | --- | --- | --- |
| `VIN` / `5V` | Direct | `VCC` (Pin 1) | Use 5 V, **not** 3.3 V |
| `GND` | Direct | `GND` (Pin 7 or 10) | Common ground required |
| `GPIO16 (RX2)` | Direct | `TX` (Pin 3) | ESP32 receives module responses |
| `GPIO17 (TX2)` | Via **1 kΩ resistor** | `RX` (Pin 2) | Reduces UART noise/framing errors |
| Not connected (`-1`) | — | `BUSY` (Pin 16) | Firmware uses serial events + manifest durations |
| — | Direct | `SPK_1` (Pin 6) & `SPK_2` (Pin 8) | Connected to 8 Ω 3 W speaker |

---

## Repository Structure

```text
BUSMATE/
├── audio/
│   ├── sd_audio_manifest.csv     # Verified 86-track microSD manifest (source of truth)
│   ├── add_destination.py        # Helper to generate new destination clips
│   ├── generate_audio.py         # TTS audio generation pipeline
│   └── copy_to_sd.ps1            # Safe PowerShell copy helper (never formats SD)
├── documentation/
│   ├── AUDIO_SETUP.md            # Audio pipeline notes
│   ├── FIREBASE_RULES.md         # Locked Realtime Database rules & schema
│   └── seed_schedules.example.json # Example timetable JSON for initial import
├── firmware/
│   ├── BUSMATE_ESP32.ino         # Main ESP32 firmware
│   ├── audio_manager.h / .cpp    # Non-blocking DFPlayer/MP3-TF-16P UART2 driver
│   ├── audio_tracks.h            # Compiled 86-track durations & destination map
│   ├── config.example.h          # Safe configuration template (copy to config.h)
│   └── README.md                 # Firmware reference
├── frontend/
│   ├── index.html                # Mobile-responsive admin dashboard (single-page app)
│   ├── build.js                  # Zero-dependency Vercel build script (env -> dist/)
│   ├── package.json              # Build entry point for Vercel
│   ├── vercel.json               # SPA routing & security headers
│   ├── .env.example              # Vercel environment variable template
│   └── firebase-config.example.js # Local dev config template
└── README.md
```

Local secrets and generated binaries (`firmware/config.h`, `frontend/firebase-config.js`, `.env`, `FIREBASE_SETUP_TASK.md`, `frontend/dist/`, `audio/MP3/`, `audio/generated/`) are excluded via `.gitignore`.

---

## Audio Library (Verified 86-Track Manifest)

The active ESP32 firmware (`firmware/audio_tracks.h`) matches the **86-track manifest** in [`audio/sd_audio_manifest.csv`](audio/sd_audio_manifest.csv) using **global-index playback (`0x03`, `DFPLAYER_USE_GLOBAL_INDEX = 1`)**.

### Track Map (`0001` – `0086`)

| Track Range | Count | Purpose | Examples |
| --- | --- | --- | --- |
| `0001` – `0006` | 6 | Announcement phrases | `0001`: *"Attention please."*, `0002`: *"The bus to."*, `0003`: *"Scheduled for."*, `0004`: *"Will arrive in one minute."*, `0005`: *"Please be ready."*, `0006`: *"Thank you."* |
| `0007` – `0066` | 60 | Minutes / numbers `0`–`59` (`track = 7 + n`) | `0007`: `zero`, `0037`: `thirty`, `0066`: `fifty-nine` |
| `0067` – `0078` | 12 | Dedicated 12-hour clips `1`–`12` (`track = 66 + hour12`) | `0072`: `six`, `0078`: `twelve` |
| `0079` – `0082` | 4 | Time markers | `0079`: `AM`, `0080`: `PM`, `0081`: `O'clock`, `0082`: `Oh` |
| `0083` – `0086` | 4 | Destinations | `0083`: `Yelahanka`, `0084`: `Hebbal Ring Road`, `0085`: `Kengeri`, `0086`: `Majestic` |

### microSD Card Requirements

- Capacity: **4 GB microSD** (standard SD/SDHC, formatted as **FAT32**).
- Format: **44.1 kHz, mono, CBR ~128 kbps MP3** (tagless recommended for MP3-TF-16P V3.0).
- File order matters for global-index playback (`0x03`): copy tracks sequentially from `0001.mp3` through `0086.mp3` onto a clean `/MP3/` folder (do **not** mix in unrelated audio files).
- Pre-generated MP3 files are intentionally excluded from Git to keep the repository lightweight.

### Example Announcement Assembly

For **Yelahanka** at **06:30 PM** (triggered at **06:29 PM IST**):

```text
0001 ("Attention please.")
→ 0002 ("The bus to.")
→ 0083 ("Yelahanka")
→ 0003 ("Scheduled for.")
→ 0072 ("six")
→ 0037 ("thirty")
→ 0080 ("PM")
→ 0004 ("Will arrive in one minute.")
→ 0005 ("Please be ready.")
```

> **Note:** [`documentation/AUDIO_SETUP.md`](documentation/AUDIO_SETUP.md) and `audio/generate_audio.py` describe an earlier 72-track folder-mode layout (`0101+` destinations). For the active firmware, always follow **`audio/sd_audio_manifest.csv`** and **`firmware/audio_tracks.h`** (86 tracks, global-index `0x03`).

---

## Firebase Backend Setup

Full step-by-step instructions and exact security rules live in [`documentation/FIREBASE_RULES.md`](documentation/FIREBASE_RULES.md).

1. Create a Firebase project (Spark / free tier works) and register a **Web App**.
2. Enable **Authentication → Email/Password** only (disable Anonymous & public signup).
3. Create **two separate users**:
   - **Admin Web User** (signs into the dashboard on your phone/desktop).
   - **ESP32 Device User** (authenticates the hardware via REST API).
4. Create a **Realtime Database** in **Singapore (`asia-southeast1`)** in **Locked Mode**.
5. Publish the strict role-separated rules from [`documentation/FIREBASE_RULES.md`](documentation/FIREBASE_RULES.md) replacing the two UID placeholders.
6. *(Optional)* Import [`documentation/seed_schedules.example.json`](documentation/seed_schedules.example.json) at `/busReminder/schedules`.

### Database Schema

- **Schedules:** `/busReminder/schedules/<scheduleId>` — `{ id, busName, destination, arrivalTime ("HH:MM"), operatingDays ([...]), active (bool), announcementLeadMinutes (1) }`
- **Device Status:** `/busReminder/deviceStatus` — `{ deviceOnline, wifiConnected, rssi, timeSynchronized, lastSeen, lastSeenEpoch, lastScheduleSync, scheduleCount, dfPlayerReady, sdCardDetected, lastAnnouncement, lastAnnouncementStatus, audioVoice, uptimeSec }`

---

## ESP32 Firmware Setup

1. Install **Arduino IDE 2.x** (or `arduino-cli`) with:
   - **ESP32 Arduino Core** (`3.x`)
   - **`ArduinoJson`** (`7.x`)
   - **`DFRobotDFPlayerMini`**
2. Copy the configuration template:
   ```powershell
   Copy-Item firmware/config.example.h firmware/config.h
   ```
3. Fill in your local 2.4 GHz Wi-Fi credentials, Firebase Web API key, Realtime Database URL, and dedicated ESP32 Auth email/password in `firmware/config.h`. Keep `DFPLAYER_RX_PIN=16`, `DFPLAYER_TX_PIN=17`, `DFPLAYER_BUSY_PIN=-1`, and `DFPLAYER_USE_GLOBAL_INDEX=1`.
4. Compile and flash `firmware/BUSMATE_ESP32.ino` to your ESP32 board.
5. Open Serial Monitor at **115200 baud** and send `HELP` to view diagnostic commands (`STATUS`, `SYNC`, `LIST`, `TEST_TRACK 1`, `TEST_ANNOUNCE`, `VOL 24`, `STOP`).

---

## Admin Web Dashboard & Vercel Deployment

The admin dashboard (`frontend/index.html`) uses Tailwind CSS, Lucide icons, and the Firebase Compat SDK (`10.12.2`). No local bundler is required.

### Option A: Local Usage

1. Copy `frontend/firebase-config.example.js` to `frontend/firebase-config.js` and fill in your Firebase Web App config.
2. Open `frontend/index.html` in a browser (if `firebase-config.js` is absent, the app runs safely in **Demo Data** mode using `localStorage`).

### Option B: Deploy to Vercel (HTTPS Mobile Access)

1. Import this GitHub repository into [Vercel](https://vercel.com/).
2. Set **Root Directory** to `frontend`.
   - Build Command: `npm run build` (runs `node build.js`)
   - Output Directory: `dist`
3. Add these **Environment Variables** in Vercel Project Settings (see [`frontend/.env.example`](frontend/.env.example)):
   - `FIREBASE_API_KEY`
   - `FIREBASE_AUTH_DOMAIN`
   - `FIREBASE_DATABASE_URL`
   - `FIREBASE_PROJECT_ID`
   - `FIREBASE_STORAGE_BUCKET`
   - `FIREBASE_MESSAGING_SENDER_ID`
   - `FIREBASE_APP_ID`
4. Deploy. `frontend/build.js` generates `dist/firebase-config.js` at build time from Vercel's environment variables so credentials are never committed to Git.
5. Open the HTTPS Vercel URL on your phone, tap **Sign In**, and authenticate with your Admin Email/Password account. Any schedule edits sync automatically with the ESP32 within 15 seconds when online.

---

## Security Notes

- **Never commit** `firmware/config.h`, `frontend/firebase-config.js`, `.env`, service-account JSONs, Wi-Fi passwords, or personal emails/UIDs.
- **Never weaken** Firebase Realtime Database rules to `.read: true` or `.write: true`.
- **Note on Firebase Web API Keys:** A Firebase Web `apiKey` identifies your Firebase project to Google servers and is not a server secret on its own; **access control is enforced by Firebase Authentication and Realtime Database Security Rules**. Still, injecting it via Vercel environment variables keeps the repository clean and reusable.
- **TLS Pinning:** Set `FIREBASE_ALLOW_INSECURE_TLS` to `0` and add `FIREBASE_ROOT_CA_PEM` in `firmware/config.h` for strict production TLS verification on the ESP32.

---

## Troubleshooting

- **Dashboard shows `ESP32: Offline (Demo Data)`:** Firebase environment variables were not set during the Vercel build (or `frontend/firebase-config.js` is missing locally).
- **Dashboard shows `ESP32: Offline` after sign-in:** Ensure the ESP32 is powered on, connected to 2.4 GHz Wi-Fi, synced to NTP, and publishing heartbeats within the last 90 seconds.
- **MP3-TF-16P V3.0 `err03` or silent playback:** Verify 5 V VCC, common GND, `1 kΩ` resistor on `GPIO17 → RX`, FAT32 microSD formatting, and `DFPLAYER_USE_GLOBAL_INDEX 1`.
- **`AUDIO_MISSING:<destination>`:** Add a matching destination recording to your SD manifest and regenerate `firmware/audio_tracks.h`.
- **Schedule changes rejected on save:** Confirm you are signed in as the **Admin Web User UID** and `arrivalTime` is valid 24-hour `HH:MM` with at least one operating day.
