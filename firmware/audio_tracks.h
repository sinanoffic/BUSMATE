#pragma once
// Auto-generated from audio/sd_audio_manifest.csv (86-track microSD library).
// Target module: MP3-TF-16P V3.0 (/MP3/XXXX.mp3).
// Do NOT edit track numbers manually unless the microSD library changes.

#include <stddef.h>
#include <stdint.h>

namespace BusMateAudio {

// Fixed announcement phrase tracks in /MP3/XXXX.mp3
constexpr uint16_t TRACK_ATTENTION       = 1;   // "Attention please."
constexpr uint16_t TRACK_BUS_TO          = 2;   // "The bus to."
constexpr uint16_t TRACK_SCHEDULED_FOR   = 3;   // "Scheduled for."
constexpr uint16_t TRACK_ARRIVE_ONE_MIN  = 4;   // "Will arrive in one minute."
constexpr uint16_t TRACK_PLEASE_BE_READY = 5;   // "Please be ready."
constexpr uint16_t TRACK_THANK_YOU       = 6;   // "Thank you." (available, unused)

// Minute/number tracks 0-59: 0007.mp3 = 0 ... 0066.mp3 = 59 (7 + n)
constexpr uint16_t TRACK_NUM_BASE        = 7;

// Dedicated 12-hour tracks 1-12: 0067.mp3 = 1 ... 0078.mp3 = 12 (66 + hour12)
constexpr uint16_t TRACK_HOUR_BASE       = 66;

// Time marker tracks
constexpr uint16_t TRACK_AM              = 79;  // "AM"
constexpr uint16_t TRACK_PM              = 80;  // "PM"
constexpr uint16_t TRACK_OCLOCK          = 81;  // "O'clock"
constexpr uint16_t TRACK_OH              = 82;  // "Oh"

struct TrackDuration {
  uint16_t track;
  uint16_t durationMs;
};

struct DestinationTrack {
  const char* normalizedName;
  const char* displayName;
  uint16_t track;
};

static const TrackDuration TRACK_DURATIONS[] = {
  {   1, 1149 }, // attention_please: Attention please.
  {   2, 1149 }, // the_bus_to: The bus to.
  {   3, 1202 }, // scheduled_for: Scheduled for.
  {   4, 1750 }, // will_arrive_in_one_minute: Will arrive in one minute.
  {   5, 1019 }, // please_be_ready: Please be ready.
  {   6,  705 }, // thank_you: Thank you.
  {   7,  705 }, // num_00: zero
  {   8,  705 }, // num_01: one
  {   9,  575 }, // num_02: two
  {  10,  679 }, // num_03: three
  {  11,  601 }, // num_04: four
  {  12,  731 }, // num_05: five
  {  13,  810 }, // num_06: six
  {  14,  784 }, // num_07: seven
  {  15,  679 }, // num_08: eight
  {  16,  810 }, // num_09: nine
  {  17,  653 }, // num_10: ten
  {  18,  757 }, // num_11: eleven
  {  19,  653 }, // num_12: twelve
  {  20,  836 }, // num_13: thirteen
  {  21,  836 }, // num_14: fourteen
  {  22,  888 }, // num_15: fifteen
  {  23,  967 }, // num_16: sixteen
  {  24, 1071 }, // num_17: seventeen
  {  25,  862 }, // num_18: eighteen
  {  26,  914 }, // num_19: nineteen
  {  27,  836 }, // num_20: twenty
  {  28, 1019 }, // num_21: twenty-one
  {  29,  940 }, // num_22: twenty-two
  {  30,  993 }, // num_23: twenty-three
  {  31,  940 }, // num_24: twenty-four
  {  32,  993 }, // num_25: twenty-five
  {  33, 1071 }, // num_26: twenty-six
  {  34, 1019 }, // num_27: twenty-seven
  {  35,  967 }, // num_28: twenty-eight
  {  36,  993 }, // num_29: twenty-nine
  {  37,  679 }, // num_30: thirty
  {  38,  914 }, // num_31: thirty-one
  {  39,  836 }, // num_32: thirty-two
  {  40,  862 }, // num_33: thirty-three
  {  41,  914 }, // num_34: thirty-four
  {  42,  888 }, // num_35: thirty-five
  {  43, 1045 }, // num_36: thirty-six
  {  44,  967 }, // num_37: thirty-seven
  {  45,  914 }, // num_38: thirty-eight
  {  46,  888 }, // num_39: thirty-nine
  {  47,  862 }, // num_40: forty
  {  48, 1019 }, // num_41: forty-one
  {  49,  940 }, // num_42: forty-two
  {  50,  940 }, // num_43: forty-three
  {  51,  914 }, // num_44: forty-four
  {  52,  967 }, // num_45: forty-five
  {  53,  967 }, // num_46: forty-six
  {  54,  993 }, // num_47: forty-seven
  {  55,  888 }, // num_48: forty-eight
  {  56,  914 }, // num_49: forty-nine
  {  57,  757 }, // num_50: fifty
  {  58,  967 }, // num_51: fifty-one
  {  59,  914 }, // num_52: fifty-two
  {  60,  940 }, // num_53: fifty-three
  {  61,  940 }, // num_54: fifty-four
  {  62,  967 }, // num_55: fifty-five
  {  63,  993 }, // num_56: fifty-six
  {  64, 1019 }, // num_57: fifty-seven
  {  65, 1045 }, // num_58: fifty-eight
  {  66,  914 }, // num_59: fifty-nine
  {  67,  679 }, // hour_01: one
  {  68,  627 }, // hour_02: two
  {  69,  575 }, // hour_03: three
  {  70,  496 }, // hour_04: four
  {  71,  601 }, // hour_05: five
  {  72,  810 }, // hour_06: six
  {  73,  757 }, // hour_07: seven
  {  74,  653 }, // hour_08: eight
  {  75,  705 }, // hour_09: nine
  {  76,  601 }, // hour_10: ten
  {  77,  757 }, // hour_11: eleven
  {  78,  601 }, // hour_12: twelve
  {  79,  653 }, // am: AM
  {  80,  679 }, // pm: PM
  {  81,  784 }, // oclock: O'clock
  {  82,  522 }, // oh: Oh
  {  83, 1019 }, // dest_yelahanka: Yelahanka
  {  84, 1254 }, // dest_hebbal_ring_road: Hebbal Ring Road
  {  85,  836 }, // dest_kengeri: Kengeri
  {  86,  914 }, // dest_majestic: Majestic
};
constexpr size_t TRACK_DURATION_COUNT = sizeof(TRACK_DURATIONS) / sizeof(TRACK_DURATIONS[0]);

static const DestinationTrack DESTINATION_TRACKS[] = {
  { "yelahanka", "Yelahanka", 83 },
  { "hebbal ring road", "Hebbal Ring Road", 84 },
  { "kengeri", "Kengeri", 85 },
  { "majestic", "Majestic", 86 },
};
constexpr size_t DESTINATION_TRACK_COUNT = sizeof(DESTINATION_TRACKS) / sizeof(DESTINATION_TRACKS[0]);

constexpr const char* VOICE_NAME = "SD-86-track-manifest";
constexpr uint16_t TOTAL_TRACKS = 86;

} // namespace BusMateAudio
