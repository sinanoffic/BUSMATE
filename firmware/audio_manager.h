#pragma once

#include <Arduino.h>
#include <DFRobotDFPlayerMini.h>

class AudioManager {
public:
  AudioManager(int8_t espRxPin, int8_t espTxPin, int8_t busyPin, uint8_t volume);

  bool begin();
  void update();

  // Returns true if DFPlayer initialized and SD card is accessible
  bool isReady() const { return _ready; }
  bool isSdDetected() const { return _sdDetected; }
  bool isBusy() const;
  bool isQueueEmpty() const { return _queueHead == _queueTail && !_playingClip; }

  // Enqueue a single track number (/MP3/XXXX.mp3)
  bool enqueueTrack(uint16_t trackNumber, const char* label = nullptr);

  // Enqueue a full BUSMATE announcement:
  // "Attention please. The bus to <destination>, scheduled for <time>, will arrive in one minute."
  // Returns false (and sets status AUDIO_MISSING:<destination>) if destination audio does not exist.
  bool enqueueAnnouncement(const char* busName, const char* destination,
                           uint8_t arrivalHour24, uint8_t arrivalMinute,
                           const char* contextLabel = nullptr);

  // Lookup destination track (case-insensitive, whitespace normalized). Returns 0 if missing.
  static uint16_t findDestinationTrack(const char* destination);

  // Estimated duration in ms from generated manifest header
  static uint16_t getTrackDurationMs(uint16_t trackNumber);

  // Stops current playback and clears pending clip queue
  void stopAll();

  void setVolume(uint8_t volume);
  void setUseGlobalIndex(bool useGlobal) { _useGlobalIndex = useGlobal; }
  bool getUseGlobalIndex() const { return _useGlobalIndex; }
  int readFileCount();

  // Last playback/announcement diagnostics
  const String& getLastStatus() const { return _lastStatus; }
  const String& getLastAnnouncementLabel() const { return _lastAnnouncementLabel; }
  uint32_t getErrorCount() const { return _errorCount; }

  // Callback invoked when a full announcement sequence completes or errors
  typedef void (*StatusCallback)(const String& label, const String& status);
  void setStatusCallback(StatusCallback cb) { _statusCb = cb; }

private:
  struct ClipItem {
    uint16_t track;
    bool marksAnnouncementEnd;
    char label[64];
  };

  static constexpr size_t QUEUE_CAPACITY = 48;

  bool pushClip(uint16_t track, bool marksEnd = false, const char* label = nullptr);
  bool popClip(ClipItem& out);
  size_t freeSlots() const;
  void startNextClip();
  void drainDfPlayerEvents();
  void handleDfEvent(uint8_t type, int value);
  int queryModuleParam(uint8_t cmd, uint16_t param, unsigned long timeoutMs = 800);
  void flushSerialRx(unsigned long ms = 120);
  static String normalizeText(const char* input);

  int8_t _espRxPin;
  int8_t _espTxPin;
  int8_t _busyPin;
  uint8_t _volume;

  HardwareSerial _serial;
  DFRobotDFPlayerMini _player;

  bool _ready = false;
  bool _sdDetected = false;
  bool _useGlobalIndex = false;
  bool _playingClip = false;
  bool _clipFinishedEvent = false;
  uint16_t _currentTrack = 0;
  uint16_t _currentTrackDurMs = 1500;
  bool _currentMarksEnd = false;
  String _currentLabel;
  unsigned long _clipStartedMs = 0;
  unsigned long _gapUntilMs = 0;

  ClipItem _queue[QUEUE_CAPACITY];
  size_t _queueHead = 0;
  size_t _queueTail = 0;

  String _lastStatus = "IDLE";
  String _lastAnnouncementLabel = "";
  uint32_t _errorCount = 0;
  StatusCallback _statusCb = nullptr;
};
