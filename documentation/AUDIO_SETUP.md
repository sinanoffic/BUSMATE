# BUSMATE Audio Setup & Voice Library

> **Active Firmware Notice:** The active ESP32 firmware (`firmware/audio_tracks.h`) uses the **verified 86-track manifest** in [`../audio/sd_audio_manifest.csv`](../audio/sd_audio_manifest.csv) with **global-index playback (`0x03`, `DFPLAYER_USE_GLOBAL_INDEX = 1`)** — tracks `0001`–`0086` (`0083`–`0086` destinations). See the root [`README.md`](../README.md#audio-library-verified-86-track-manifest) for the current track map. The notes below document the earlier 72-track folder-mode layout (`0101+`).

## Overview

BUSMATE uses a modular, reusable voice library played by the **DFPlayer Mini** via `playMp3Folder(trackNumber)` from `/MP3/XXXX.mp3` on a **FAT32-formatted 4 GB microSD card**.

- **TTS Engine**: `edge-tts` (authorized by user)
- **Voice**: `en-IN-NeerjaNeural` (Female, Indian English, rate `-6%`)
- **Format**: Tagless CBR **128 kbps**, **44.1 kHz**, **mono**, MPEG-1 Layer III (`libmp3lame`), high-pass filtered at 120 Hz and loudness-normalized (`-14 LUFS`, `-1.0 dBTP`) for clarity on an 8 Ω, 3 W speaker.

## Track Number Layout (`/MP3/`)

| Range | Purpose | Example |
| --- | --- | --- |
| `0001`–`0008` | Reusable announcement & time phrases | `0001.mp3` ("Attention please."), `0002.mp3` ("The bus to"), `0003.mp3` ("scheduled for"), `0004.mp3` ("will arrive in one minute."), `0005.mp3` ("AM"), `0006.mp3` ("PM"), `0007.mp3` ("oh"), `0008.mp3` ("o'clock") |
| `0010`–`0069` | Numbers `0` through `59` (`track = 10 + n`) | `0016.mp3` ("six"), `0040.mp3` ("thirty") |
| `0101`+ | Bus destinations | `0101.mp3` ("Yelahanka"), `0102.mp3` ("Hebbal Ring Road"), `0103.mp3` ("Kengeri"), `0104.mp3` ("Majestic") |

Full metadata and exact durations are stored in [`../audio/audio_manifest.json`](../audio/audio_manifest.json) and compiled into [`../firmware/audio_tracks.h`](../firmware/audio_tracks.h).

## Dynamic Time Pronunciation Examples

- **06:05 PM**: `0001` → `0002` → `<dest>` → `0003` → `0016` (six) → `0007` (oh) → `0015` (five) → `0006` (PM) → `0004`
- **06:15 PM**: `0001` → `0002` → `<dest>` → `0003` → `0016` (six) → `0025` (fifteen) → `0006` (PM) → `0004`
- **06:30 PM**: `0001` → `0002` → `<dest>` → `0003` → `0016` (six) → `0040` (thirty) → `0006` (PM) → `0004`
- **07:00 AM**: `0001` → `0002` → `<dest>` → `0003` → `0017` (seven) → `0008` (o'clock) → `0005` (AM) → `0004`

## Preparing the microSD Card

1. Confirm your 4 GB microSD card is formatted as **FAT32** (do not erase existing data unexpectedly).
2. Insert the card into Windows and note its drive letter (e.g., `E:`).
3. Run the safe copy script (backs up any conflicting `/MP3/` files, never formats):

```powershell
powershell -ExecutionPolicy Bypass -File "c:\Users\Admin\Documents\BusMate\audio\copy_to_sd.ps1" -DriveLetter E
```

## Adding a New Destination Later

If a schedule uses a destination not in `audio_tracks.h`, the ESP32 logs **`AUDIO MISSING`** and refuses to play an unrelated recording. To add it:

```powershell
python "c:\Users\Admin\Documents\BusMate\audio\add_destination.py" "Shivajinagar"
```

This generates the next numbered MP3 (e.g., `0105.mp3`), updates `audio/audio_manifest.json`, and regenerates `firmware/audio_tracks.h`. Then copy the new MP3 to `/MP3/` on the SD card and re-upload the ESP32 firmware.

## Playback Completion Without BUSY Pin

If `DFPLAYER_BUSY_PIN` is `-1` (not wired), `AudioManager` uses DFPlayer's serial `DFPlayerPlayFinished` event together with the exact per-clip duration stored in `audio_tracks.h` (+160 ms safety margin) so clips play cleanly back-to-back without overlapping or cutting off.
