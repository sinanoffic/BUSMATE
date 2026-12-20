#include "audio_manager.h"
#include "audio_tracks.h"

namespace {
constexpr uint16_t DEFAULT_CLIP_DURATION_MS = 1800;
constexpr uint16_t CLIP_DURATION_MARGIN_MS = 1800;  // Generous fallback so MP3-TF-16P V3.0 never cuts clips off
constexpr uint16_t INTER_CLIP_GAP_MS       = 120;   // Clean settle time between clips to prevent err03/overlap
constexpr uint16_t MIN_PLAY_TIME_MS        = 220;   // Ignore spurious early BUSY/finish glitches
constexpr uint16_t MAX_CLIP_TIMEOUT_MS     = 8000;  // Hard upper bound so queue can never stall
}

AudioManager::AudioManager(int8_t espRxPin, int8_t espTxPin, int8_t busyPin, uint8_t volume)
  : _espRxPin(espRxPin),
    _espTxPin(espTxPin),
    _busyPin(busyPin),
    _volume(volume > 30 ? 30 : volume),
    _serial(2) {}

void AudioManager::flushSerialRx(unsigned long ms) {
  unsigned long end = millis() + ms;
  while (millis() < end) {
    while (_serial.available()) _serial.read();
    delay(2);
  }
}

int AudioManager::queryModuleParam(uint8_t cmd, uint16_t param, unsigned long timeoutMs) {
  flushSerialRx(80);
  uint8_t pkt[10] = { 0x7E, 0xFF, 0x06, cmd, 0x01, (uint8_t)(param >> 8), (uint8_t)(param & 0xFF), 0x00, 0x00, 0xEF };
  uint16_t sum = 0;
  for (int i = 1; i <= 6; ++i) sum += pkt[i];
  uint16_t cs = (uint16_t)(0 - sum);
  pkt[7] = (uint8_t)(cs >> 8);
  pkt[8] = (uint8_t)(cs & 0xFF);
  _serial.write(pkt, 10);
  _serial.flush();

  uint8_t buf[10];
  int idx = 0;
  unsigned long end = millis() + timeoutMs;
  while (millis() < end) {
    while (_serial.available()) {
      uint8_t b = (uint8_t)_serial.read();
      if (idx == 0 && b != 0x7E) continue;
      buf[idx++] = b;
      if (idx == 10) {
        if (buf[9] == 0xEF && buf[3] == cmd) {
          return (int)(((uint16_t)buf[5] << 8) | buf[6]);
        }
        idx = 0;
      }
    }
    delay(2);
  }
  return -1;
}

bool AudioManager::begin() {
  if (_espRxPin < 0 || _espTxPin < 0) {
    _ready = false;
    _sdDetected = false;
    _lastStatus = "DFPLAYER_PINS_UNCONFIGURED";
    Serial.println("[AUDIO] ERROR: DFPLAYER_RX_PIN / DFPLAYER_TX_PIN not configured in config.h");
    return false;
  }

  if (_busyPin >= 0) {
    pinMode(_busyPin, INPUT);
    Serial.printf("[AUDIO] Using BUSY pin feedback on GPIO %d\n", _busyPin);
  } else {
    Serial.println("[AUDIO] BUSY pin not connected; using DFPlayer serial events + manifest durations");
  }

  Serial.printf("[AUDIO] Initializing DFPlayer Mini on UART2 (ESP RX=GPIO%d, ESP TX=GPIO%d, 9600 baud)...\n",
                _espRxPin, _espTxPin);
  // Drive TX HIGH cleanly before starting UART2 to avoid spurious framing errors on MP3-TF-16P V3.0
  pinMode(_espTxPin, OUTPUT);
  digitalWrite(_espTxPin, HIGH);
  delay(100);
  _serial.begin(9600, SERIAL_8N1, _espRxPin, _espTxPin);
  delay(1000);
  // Check for continuous MP3-TF-16P V3.0 err03 flood (7E FF 06 40 00 00 03 FE B8 EF)
  uint8_t errWindow[10] = {0};
  int err03Hits = 0;
  unsigned long peekEnd = millis() + 250;
  while (millis() < peekEnd) {
    while (_serial.available()) {
      memmove(errWindow, errWindow + 1, 9);
      errWindow[9] = (uint8_t)_serial.read();
      if (errWindow[0] == 0x7E && errWindow[3] == 0x40 && errWindow[6] == 0x03 && errWindow[9] == 0xEF) {
        err03Hits++;
      }
    }
    delay(2);
  }
  while (_serial.available()) _serial.read(); // Flush stale power-on bytes

  if (err03Hits >= 2) {
    _ready = false;
    _sdDetected = false;
    _lastStatus = "MP3_ERR03_RX_FLOOD";
    _errorCount++;
    Serial.printf("[AUDIO] ERROR: MP3-TF-16P V3.0 flooding err03 (%d frames/250ms = serial RX error).\n", err03Hits);
    Serial.println("[AUDIO] Check: 1) GPIO17 -> 1k ohm -> MP3 RX (pin 2) continuity, 2) common GND, 3) VCC=5V (not 3.3V), 4) hard power-cycle module.");
    return false;
  }

  if (!_player.begin(_serial, /*isACK=*/true, /*doReset=*/false)) {
    // Fallback retry with explicit reset for modules that need soft-reset handshake
    while (_serial.available()) _serial.read();
    if (!_player.begin(_serial, /*isACK=*/true, /*doReset=*/true)) {
      _ready = false;
      _sdDetected = false;
      _lastStatus = "DFPLAYER_INIT_FAILED";
      _errorCount++;
      Serial.println("[AUDIO] ERROR: MP3-TF-16P V3.0 failed to initialize!");
      Serial.println("[AUDIO] Check: 1) VCC=5V & common GND, 2) GPIO17->1k->MP3 RX (pin 2), 3) GPIO16<-MP3 TX (pin 3), 4) FAT32 microSD.");
      return false;
    }
  }

  _ready = true;
  _player.setTimeOut(600);
  _player.volume(_volume);
  delay(200);
  _player.EQ(DFPLAYER_EQ_NORMAL);
  delay(150);
  _player.outputDevice(DFPLAYER_DEVICE_SD);
  delay(600);
  flushSerialRx(150);

  // Use clean direct queries (MP3-TF-16P V3.0 responds reliably with proper pacing)
  int onlineDevices = queryModuleParam(0x3F, 0x0000, 800);
  int fileCount = queryModuleParam(0x48, 0x0000, 800);
  Serial.printf("[AUDIO] MP3-TF-16P V3.0 onlineDevices=0x%02X, tfFileCount=%d, volume=%u\n",
                onlineDevices >= 0 ? onlineDevices : 0, fileCount, _volume);

  bool sdBitOnline = (onlineDevices > 0) && ((onlineDevices & 0x02) != 0);
  _sdDetected = sdBitOnline || (fileCount > 0);

  if (!_sdDetected) {
    // One more retry after extra settle delay for slower SD cards
    delay(500);
    onlineDevices = queryModuleParam(0x3F, 0x0000, 1000);
    fileCount = queryModuleParam(0x48, 0x0000, 1000);
    sdBitOnline = (onlineDevices > 0) && ((onlineDevices & 0x02) != 0);
    _sdDetected = sdBitOnline || (fileCount > 0);
  }

  if (!_sdDetected) {
    _lastStatus = "SD_CARD_NOT_DETECTED";
    Serial.println("[AUDIO] WARNING: microSD card not detected or empty (no MP3 files reported).");
  } else {
    _lastStatus = "READY";
    Serial.printf("[AUDIO] MP3-TF-16P V3.0 ready! SD online (%d files), manifest: %s (%u expected tracks)\n",
                  fileCount, BusMateAudio::VOICE_NAME, BusMateAudio::TOTAL_TRACKS);
  }

  return _ready;
}

bool AudioManager::isBusy() const {
  if (_playingClip || _queueHead != _queueTail) return true;
  if (_busyPin >= 0 && digitalRead(_busyPin) == LOW) return true;
  return false;
}

void AudioManager::setVolume(uint8_t volume) {
  _volume = volume > 30 ? 30 : volume;
  if (_ready) {
    _player.volume(_volume);
    Serial.printf("[AUDIO] Volume set to %u/30\n", _volume);
  }
}

int AudioManager::readFileCount() {
  if (!_ready) return -1;
  return _player.readFileCounts();
}

void AudioManager::stopAll() {
  _queueHead = 0;
  _queueTail = 0;
  _playingClip = false;
  _clipFinishedEvent = false;
  _currentMarksEnd = false;
  _currentTrack = 0;
  if (_ready) {
    _player.stop();
  }
  Serial.println("[AUDIO] Playback stopped and queue cleared.");
}

String AudioManager::normalizeText(const char* input) {
  String out;
  if (!input) return out;
  bool prevSpace = true;
  for (const char* p = input; *p; ++p) {
    char c = *p;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!prevSpace) {
        out += ' ';
        prevSpace = true;
      }
    } else {
      out += (char)tolower((unsigned char)c);
      prevSpace = false;
    }
  }
  while (out.length() > 0 && out[out.length() - 1] == ' ') {
    out.remove(out.length() - 1);
  }
  return out;
}

uint16_t AudioManager::findDestinationTrack(const char* destination) {
  String norm = normalizeText(destination);
  if (norm.length() == 0) return 0;
  for (size_t i = 0; i < BusMateAudio::DESTINATION_TRACK_COUNT; ++i) {
    if (norm.equals(BusMateAudio::DESTINATION_TRACKS[i].normalizedName)) {
      return BusMateAudio::DESTINATION_TRACKS[i].track;
    }
  }
  return 0;
}

uint16_t AudioManager::getTrackDurationMs(uint16_t trackNumber) {
  for (size_t i = 0; i < BusMateAudio::TRACK_DURATION_COUNT; ++i) {
    if (BusMateAudio::TRACK_DURATIONS[i].track == trackNumber) {
      return BusMateAudio::TRACK_DURATIONS[i].durationMs;
    }
  }
  return DEFAULT_CLIP_DURATION_MS;
}

size_t AudioManager::freeSlots() const {
  if (_queueTail >= _queueHead) {
    return (QUEUE_CAPACITY - 1) - (_queueTail - _queueHead);
  }
  return (_queueHead - _queueTail) - 1;
}

bool AudioManager::pushClip(uint16_t track, bool marksEnd, const char* label) {
  if (freeSlots() == 0) return false;
  ClipItem& item = _queue[_queueTail];
  item.track = track;
  item.marksAnnouncementEnd = marksEnd;
  if (label && label[0]) {
    strncpy(item.label, label, sizeof(item.label) - 1);
    item.label[sizeof(item.label) - 1] = '\0';
  } else {
    item.label[0] = '\0';
  }
  _queueTail = (_queueTail + 1) % QUEUE_CAPACITY;
  return true;
}

bool AudioManager::popClip(ClipItem& out) {
  if (_queueHead == _queueTail) return false;
  out = _queue[_queueHead];
  _queueHead = (_queueHead + 1) % QUEUE_CAPACITY;
  return true;
}

bool AudioManager::enqueueTrack(uint16_t trackNumber, const char* label) {
  if (!_ready) {
    Serial.printf("[AUDIO] Cannot enqueue track %04u: DFPlayer not ready.\n", trackNumber);
    return false;
  }
  if (!pushClip(trackNumber, label != nullptr, label)) {
    Serial.println("[AUDIO] ERROR: Audio queue full.");
    return false;
  }
  Serial.printf("[AUDIO] Queued single track /MP3/%04u.mp3\n", trackNumber);
  return true;
}

bool AudioManager::enqueueAnnouncement(const char* busName, const char* destination,
                                       uint8_t arrivalHour24, uint8_t arrivalMinute,
                                       const char* contextLabel) {
  if (!_ready || !_sdDetected) {
    _lastStatus = !_ready ? "DFPLAYER_NOT_READY" : "SD_CARD_NOT_DETECTED";
    _errorCount++;
    Serial.printf("[AUDIO] ERROR: Cannot announce (%s).\n", _lastStatus.c_str());
    if (_statusCb) _statusCb(contextLabel ? String(contextLabel) : String(destination), _lastStatus);
    return false;
  }

  if (arrivalHour24 > 23 || arrivalMinute > 59) {
    _lastStatus = "INVALID_TIME";
    Serial.printf("[AUDIO] ERROR: Invalid arrival time %02u:%02u\n", arrivalHour24, arrivalMinute);
    return false;
  }

  uint16_t destTrack = findDestinationTrack(destination);
  if (destTrack == 0) {
    _lastStatus = String("AUDIO_MISSING:") + String(destination ? destination : "");
    _lastAnnouncementLabel = contextLabel ? String(contextLabel) : String(busName) + " -> " + String(destination);
    Serial.printf("[AUDIO] AUDIO MISSING for destination '%s'. Skipping announcement to avoid wrong audio.\n",
                  destination ? destination : "(empty)");
    Serial.printf("[AUDIO] Run: python audio/add_destination.py \"%s\"\n",
                  destination ? destination : "Destination");
    if (_statusCb) _statusCb(_lastAnnouncementLabel, _lastStatus);
    return false;
  }

  bool isPm = (arrivalHour24 >= 12);
  uint8_t hour12 = arrivalHour24 % 12;
  if (hour12 == 0) hour12 = 12;

  uint16_t seq[12];
  size_t count = 0;
  seq[count++] = BusMateAudio::TRACK_ATTENTION;        // 0001: "Attention please."
  seq[count++] = BusMateAudio::TRACK_BUS_TO;           // 0002: "The bus to."
  seq[count++] = destTrack;                            // 0083-0086: destination
  seq[count++] = BusMateAudio::TRACK_SCHEDULED_FOR;    // 0003: "Scheduled for."
  seq[count++] = BusMateAudio::TRACK_HOUR_BASE + hour12; // 0067-0078: dedicated hour clip

  if (arrivalMinute == 0) {
    seq[count++] = BusMateAudio::TRACK_OCLOCK;         // 0081: "O'clock"
  } else if (arrivalMinute < 10) {
    seq[count++] = BusMateAudio::TRACK_OH;             // 0082: "Oh"
    seq[count++] = BusMateAudio::TRACK_NUM_BASE + arrivalMinute; // 0008-0016: 1-9
  } else {
    seq[count++] = BusMateAudio::TRACK_NUM_BASE + arrivalMinute; // 0017-0066: 10-59
  }

  seq[count++] = isPm ? BusMateAudio::TRACK_PM : BusMateAudio::TRACK_AM; // 0080 PM / 0079 AM
  seq[count++] = BusMateAudio::TRACK_ARRIVE_ONE_MIN;   // 0004: "Will arrive in one minute."
  seq[count++] = BusMateAudio::TRACK_PLEASE_BE_READY;  // 0005: "Please be ready."
  // Note: BusMateAudio::TRACK_THANK_YOU (0006) is kept available but unused.

  if (freeSlots() < count) {
    _lastStatus = "AUDIO_QUEUE_FULL";
    _errorCount++;
    Serial.println("[AUDIO] ERROR: Audio queue full; cannot enqueue announcement.");
    return false;
  }

  String label = contextLabel
    ? String(contextLabel)
    : String(busName ? busName : "BUS") + " -> " + String(destination) + " (" +
      String(hour12) + ":" + (arrivalMinute < 10 ? "0" : "") + String(arrivalMinute) +
      (isPm ? " PM)" : " AM)");

  for (size_t i = 0; i < count; ++i) {
    bool isEnd = (i == count - 1);
    pushClip(seq[i], isEnd, isEnd ? label.c_str() : nullptr);
  }

  _lastAnnouncementLabel = label;
  _lastStatus = "PLAYING";

  Serial.printf("[AUDIO] Queued announcement for %s (%u clips): ", label.c_str(), (unsigned)count);
  for (size_t i = 0; i < count; ++i) {
    Serial.printf("%04u%s", seq[i], (i + 1 < count) ? " -> " : "\n");
  }
  return true;
}

void AudioManager::startNextClip() {
  ClipItem next;
  if (!popClip(next)) return;

  _currentTrack = next.track;
  _currentTrackDurMs = getTrackDurationMs(next.track);
  _currentMarksEnd = next.marksAnnouncementEnd;
  _currentLabel = String(next.label);
  _clipFinishedEvent = false;
  _playingClip = true;
  _clipStartedMs = millis();

  // Clear any stale late ACK/finish bytes from the previous track before starting the next
  drainDfPlayerEvents();

  if (_useGlobalIndex) {
    Serial.printf("[AUDIO] Playing global track #%04u (~%u ms, 0x03 mode)\n", _currentTrack, _currentTrackDurMs);
    _player.play(_currentTrack);
  } else {
    Serial.printf("[AUDIO] Playing /MP3/%04u.mp3 (~%u ms, 0x12 mode)\n", _currentTrack, _currentTrackDurMs);
    _player.playMp3Folder(_currentTrack);
  }
}

void AudioManager::drainDfPlayerEvents() {
  while (_ready && _player.available()) {
    uint8_t type = _player.readType();
    int value = _player.read();
    handleDfEvent(type, value);
  }
}

void AudioManager::handleDfEvent(uint8_t type, int value) {
  switch (type) {
    case DFPlayerPlayFinished: {
      unsigned long elapsed = millis() - _clipStartedMs;
      // In 0x03 global-index mode, value equals _currentTrack.
      // In 0x12 /MP3/ mode, MP3-TF-16P V3.0 reports the global FAT index (e.g. 88 for /MP3/0002.mp3),
      // so accept completion once at least 75% of the manifest clip duration has elapsed.
      bool isRealFinish = _useGlobalIndex
        ? ((value <= 0) || (value == (int)_currentTrack))
        : (elapsed >= ((unsigned long)_currentTrackDurMs * 3UL) / 4UL);
      Serial.printf("[AUDIO] DFPlayer event: PlayFinished (value=%d, expected=%u, elapsed=%lu ms)%s\n",
                    value, _currentTrack, elapsed, isRealFinish ? "" : " [IGNORED stale]");
      if (_playingClip && isRealFinish && elapsed >= MIN_PLAY_TIME_MS) {
        _clipFinishedEvent = true;
      }
      break;
    }
    case DFPlayerCardInserted:
      _sdDetected = true;
      _lastStatus = "READY";
      Serial.println("[AUDIO] DFPlayer event: microSD card inserted.");
      break;
    case DFPlayerCardRemoved:
      _sdDetected = false;
      _playingClip = false;
      _lastStatus = "SD_CARD_REMOVED";
      _errorCount++;
      Serial.println("[AUDIO] ERROR: microSD card removed!");
      break;
    case DFPlayerCardOnline:
      _sdDetected = true;
      Serial.println("[AUDIO] DFPlayer event: microSD card online.");
      break;
    case DFPlayerError:
      _errorCount++;
      Serial.printf("[AUDIO] DFPlayer ERROR code=%d ", value);
      switch (value) {
        case Busy:           Serial.println("(Busy)"); break;
        case Sleeping:       Serial.println("(Sleeping)"); break;
        case SerialWrongStack: Serial.println("(SerialWrongStack)"); break;
        case CheckSumNotMatch: Serial.println("(CheckSumNotMatch)"); break;
        case FileIndexOut:   Serial.println("(FileIndexOut - track missing!)"); break;
        case FileMismatch:   Serial.println("(FileMismatch - track missing on SD!)"); break;
        case Advertise:      Serial.println("(Advertise)"); break;
        default:             Serial.println("(Unknown)"); break;
      }
      _lastStatus = String("DFPLAYER_ERROR:") + String(value);
      if (_playingClip && (value == FileIndexOut || value == FileMismatch)) {
        _clipFinishedEvent = true; // Advance past missing file rather than stalling
      }
      break;
    case TimeOut:
      Serial.println("[AUDIO] DFPlayer event: TimeOut");
      break;
    default:
      break;
  }
}

void AudioManager::update() {
  if (!_ready) return;

  drainDfPlayerEvents();

  unsigned long now = millis();

  if (_playingClip) {
    unsigned long elapsed = now - _clipStartedMs;
    bool finished = false;

    if (_clipFinishedEvent) {
      finished = true;
    } else if (_busyPin >= 0 && elapsed >= MIN_PLAY_TIME_MS && digitalRead(_busyPin) == HIGH) {
      finished = true;
    } else if (elapsed >= (unsigned long)_currentTrackDurMs + CLIP_DURATION_MARGIN_MS) {
      // Reliable duration fallback when BUSY pin is unconnected or serial finish event is missed
      finished = true;
    } else if (elapsed >= MAX_CLIP_TIMEOUT_MS) {
      finished = true;
      Serial.printf("[AUDIO] WARNING: Track %04u timed out after %u ms\n", _currentTrack, MAX_CLIP_TIMEOUT_MS);
    }

    if (finished) {
      _playingClip = false;
      bool wasEnd = _currentMarksEnd;
      String doneLabel = _currentLabel;
      _currentMarksEnd = false;
      _gapUntilMs = now + INTER_CLIP_GAP_MS;

      if (wasEnd) {
        if (!_lastStatus.startsWith("DFPLAYER_ERROR:")) {
          _lastStatus = "OK";
        }
        Serial.printf("[AUDIO] Completed announcement: %s (status=%s)\n",
                      doneLabel.c_str(), _lastStatus.c_str());
        if (_statusCb) _statusCb(doneLabel, _lastStatus);
      }
    }
    return;
  }

  if (_queueHead != _queueTail && (long)(now - _gapUntilMs) >= 0) {
    startNextClip();
  }
}
