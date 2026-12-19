#!/usr/bin/env python3
"""
BUSMATE Complete Voice Library Generator
Uses edge-tts (en-IN-NeerjaNeural) + FFmpeg to create DFPlayer Mini-compatible
tagless mono MP3 clips, exact duration measurements, audio_manifest.json,
and firmware/audio_tracks.h.
"""
import asyncio
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import edge_tts
from mutagen.mp3 import MP3

VOICE = "en-IN-NeerjaNeural"
RATE = "-6%"   # Moderate, clear speaking speed for noisy public bus stops
PITCH = "+0Hz"

ROOT = Path(__file__).resolve().parent.parent
AUDIO_DIR = ROOT / "audio"
GEN_DIR = AUDIO_DIR / "generated"
MP3_DIR = AUDIO_DIR / "MP3"
MANIFEST_PATH = AUDIO_DIR / "audio_manifest.json"
PREVIEW_PATH = AUDIO_DIR / "voice_preview.mp3"
HEADER_PATH = ROOT / "firmware" / "audio_tracks.h"

NUMBER_WORDS = [
    "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
    "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen",
    "twenty", "twenty one", "twenty two", "twenty three", "twenty four", "twenty five", "twenty six", "twenty seven", "twenty eight", "twenty nine",
    "thirty", "thirty one", "thirty two", "thirty three", "thirty four", "thirty five", "thirty six", "thirty seven", "thirty eight", "thirty nine",
    "forty", "forty one", "forty two", "forty three", "forty four", "forty five", "forty six", "forty seven", "forty eight", "forty nine",
    "fifty", "fifty one", "fifty two", "fifty three", "fifty four", "fifty five", "fifty six", "fifty seven", "fifty eight", "fifty nine",
]

PHRASE_TRACKS = [
    (1, "phrase_attention", "Attention please.", "phrase"),
    (2, "phrase_bus_to", "The bus to", "phrase"),
    (3, "phrase_scheduled_for", "scheduled for", "phrase"),
    (4, "phrase_arrive_one_min", "will arrive in one minute.", "phrase"),
    (5, "time_am", "A.M.", "time"),
    (6, "time_pm", "P.M.", "time"),
    (7, "time_oh", "oh", "time"),
    (8, "time_oclock", "o'clock", "time"),
]

# Spoken overrides if edge-tts needs clearer rendering
DISPLAY_TEXT_OVERRIDES = {
    5: "AM",
    6: "PM",
}

DEFAULT_DESTINATIONS = [
    (101, "Yelahanka"),
    (102, "Hebbal Ring Road"),
    (103, "Kengeri"),
    (104, "Majestic"),
]


def find_ffmpeg() -> str:
    exe = shutil.which("ffmpeg")
    if exe:
        return exe
    try:
        import imageio_ffmpeg
        return imageio_ffmpeg.get_ffmpeg_exe()
    except Exception:
        pass
    # Check winget install locations
    local = Path(os.environ.get("LOCALAPPDATA", ""))
    winget_dir = local / "Microsoft" / "WinGet" / "Packages"
    if winget_dir.exists():
        matches = list(winget_dir.glob("Gyan.FFmpeg*/**/ffmpeg.exe"))
        if matches:
            return str(matches[0])
    # Check Program Files / common paths
    for p in [
        Path("C:/ffmpeg/bin/ffmpeg.exe"),
        Path("C:/Program Files/ffmpeg/bin/ffmpeg.exe"),
    ]:
        if p.exists():
            return str(p)
    raise FileNotFoundError("ffmpeg not found. Please install FFmpeg or add it to PATH.")


def normalize_key(text: str) -> str:
    return re.sub(r"\s+", " ", text.strip().lower())


def c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


def postprocess_mp3(ffmpeg: str, src: Path, dst: Path, trailing_pad_ms: int = 80) -> int:
    """
    Trim dead leading/trailing silence, high-pass gently for 8ohm 3W speaker clarity,
    loudness normalize, pad slightly, and export DFPlayer-friendly tagless CBR 128k mono 44.1kHz MP3.
    Returns duration in milliseconds.
    """
    pad_sec = trailing_pad_ms / 1000.0
    af = (
        "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-45dB,"
        "areverse,"
        "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-45dB,"
        "areverse,"
        "highpass=f=120,"
        "loudnorm=I=-14:TP=-1.0:LRA=7,"
        f"apad=pad_dur={pad_sec:.3f}"
    )
    cmd = [
        ffmpeg, "-y", "-hide_banner", "-loglevel", "error",
        "-i", str(src),
        "-af", af,
        "-ac", "1",
        "-ar", "44100",
        "-c:a", "libmp3lame",
        "-b:a", "128k",
        "-map_metadata", "-1",
        "-write_id3v1", "0",
        "-id3v2_version", "0",
        str(dst),
    ]
    subprocess.run(cmd, check=True)
    audio = MP3(str(dst))
    dur_ms = max(250, int(round(audio.info.length * 1000)))
    return dur_ms


async def synth_to_file(text: str, out_path: Path, retries: int = 3) -> None:
    last_err = None
    for attempt in range(1, retries + 1):
        try:
            comm = edge_tts.Communicate(text=text, voice=VOICE, rate=RATE, pitch=PITCH)
            await comm.save(str(out_path))
            if out_path.exists() and out_path.stat().st_size > 1000:
                return
            raise RuntimeError(f"Generated audio too small: {out_path.stat().st_size} bytes")
        except Exception as exc:
            last_err = exc
            print(f"  [retry {attempt}/{retries}] '{text}': {exc}", flush=True)
            await asyncio.sleep(1.5 * attempt)
    raise RuntimeError(f"Failed to synthesize '{text}' after {retries} attempts: {last_err}")


def verify_mp3(path: Path) -> tuple[bool, int, str]:
    if not path.exists() or path.stat().st_size < 1000:
        return False, 0, "file_missing_or_too_small"
    try:
        info = MP3(str(path)).info
        dur_ms = int(round(info.length * 1000))
        if dur_ms < 150:
            return False, dur_ms, "duration_too_short"
        return True, dur_ms, "verified"
    except Exception as exc:
        return False, 0, f"decode_error: {exc}"


def write_firmware_header(tracks: list[dict], destinations: list[dict]) -> None:
    by_id = {t["trackNumber"]: t for t in tracks}
    lines = [
        "#pragma once",
        "// Auto-generated by audio/generate_audio.py — do not edit manually.",
        "// Regenerate whenever destinations are added with audio/add_destination.py.",
        "",
        "#include <stdint.h>",
        "",
        "namespace BusMateAudio {",
        "",
        "// Fixed phrase and time track numbers in /MP3/XXXX.mp3",
        "constexpr uint16_t TRACK_ATTENTION      = 1;",
        "constexpr uint16_t TRACK_BUS_TO         = 2;",
        "constexpr uint16_t TRACK_SCHEDULED_FOR  = 3;",
        "constexpr uint16_t TRACK_ARRIVE_ONE_MIN = 4;",
        "constexpr uint16_t TRACK_AM             = 5;",
        "constexpr uint16_t TRACK_PM             = 6;",
        "constexpr uint16_t TRACK_OH             = 7;",
        "constexpr uint16_t TRACK_OCLOCK         = 8;",
        "constexpr uint16_t TRACK_NUM_BASE       = 10; // 0010.mp3 = 0 ... 0069.mp3 = 59",
        "",
        "struct TrackDuration {",
        "  uint16_t track;",
        "  uint16_t durationMs;",
        "};",
        "",
        "struct DestinationTrack {",
        "  const char* normalizedName;",
        "  const char* displayName;",
        "  uint16_t track;",
        "};",
        "",
        "static const TrackDuration TRACK_DURATIONS[] = {",
    ]
    for t in sorted(tracks, key=lambda x: x["trackNumber"]):
        lines.append(f"  {{ {t['trackNumber']:3d}, {t['durationMs']:4d} }}, // {t['spokenText']}")
    lines.append("};")
    lines.append(f"constexpr size_t TRACK_DURATION_COUNT = sizeof(TRACK_DURATIONS) / sizeof(TRACK_DURATIONS[0]);")
    lines.append("")
    lines.append("static const DestinationTrack DESTINATION_TRACKS[] = {")
    for d in sorted(destinations, key=lambda x: x["trackNumber"]):
        norm = normalize_key(d["destination"])
        lines.append(f'  {{ "{c_escape(norm)}", "{c_escape(d["destination"])}", {d["trackNumber"]} }},')
    lines.append("};")
    lines.append("constexpr size_t DESTINATION_TRACK_COUNT = sizeof(DESTINATION_TRACKS) / sizeof(DESTINATION_TRACKS[0]);")
    lines.append("")
    lines.append(f'constexpr const char* VOICE_NAME = "{VOICE}";')
    lines.append(f"constexpr uint16_t TOTAL_TRACKS = {len(tracks)};")
    lines.append("")
    lines.append("} // namespace BusMateAudio")
    lines.append("")
    HEADER_PATH.parent.mkdir(parents=True, exist_ok=True)
    HEADER_PATH.write_text("\n".join(lines), encoding="utf-8")


async def build_all(preview_only: bool = False) -> None:
    ffmpeg = find_ffmpeg()
    print(f"Using FFmpeg: {ffmpeg}")
    print(f"Using Voice : {VOICE} (rate={RATE}, pitch={PITCH})")

    GEN_DIR.mkdir(parents=True, exist_ok=True)
    MP3_DIR.mkdir(parents=True, exist_ok=True)

    # 1. Generate preview announcement
    preview_raw = GEN_DIR / "_preview_raw.mp3"
    preview_text = (
        "Attention please. The bus to Yelahanka, scheduled for six thirty P.M., "
        "will arrive in one minute."
    )
    print(f"\n[1/4] Generating preview: {PREVIEW_PATH}")
    await synth_to_file(preview_text, preview_raw)
    dur_ms = postprocess_mp3(ffmpeg, preview_raw, PREVIEW_PATH, trailing_pad_ms=150)
    ok, _, status = verify_mp3(PREVIEW_PATH)
    print(f"  Preview saved: {PREVIEW_PATH.name} ({dur_ms} ms, {PREVIEW_PATH.stat().st_size} bytes, {status})")

    if preview_only:
        return

    # 2. Load any existing custom destinations from manifest so reruns preserve them
    existing_dests = []
    if MANIFEST_PATH.exists():
        try:
            old = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
            for item in old.get("destinations", []):
                existing_dests.append((int(item["trackNumber"]), item["destination"]))
        except Exception:
            pass

    dest_map: dict[str, tuple[int, str]] = {}
    for trk, name in DEFAULT_DESTINATIONS:
        dest_map[normalize_key(name)] = (trk, name)
    for trk, name in existing_dests:
        if normalize_key(name) not in dest_map:
            dest_map[normalize_key(name)] = (trk, name)

    # Build full job list
    jobs: list[tuple[int, str, str, str, str | None]] = []
    # (track_num, slug, tts_text, category, destination_name)
    for trk, slug, tts_text, cat in PHRASE_TRACKS:
        jobs.append((trk, slug, tts_text, cat, None))
    for n, word in enumerate(NUMBER_WORDS):
        jobs.append((10 + n, f"num_{n:02d}", word, "number", None))
    for _, (trk, name) in sorted(dest_map.items(), key=lambda kv: kv[1][0]):
        slug = "dest_" + re.sub(r"[^a-z0-9]+", "_", normalize_key(name)).strip("_")
        jobs.append((trk, slug, name, "destination", name))

    print(f"\n[2/4] Generating {len(jobs)} reusable MP3 recordings...")
    tracks: list[dict] = []
    destinations: list[dict] = []

    for idx, (trk, slug, tts_text, cat, dest_name) in enumerate(jobs, start=1):
        filename = f"{trk:04d}.mp3"
        raw_path = GEN_DIR / f"{trk:04d}_{slug}_raw.mp3"
        final_path = MP3_DIR / filename
        display_text = DISPLAY_TEXT_OVERRIDES.get(trk, tts_text)

        await synth_to_file(tts_text, raw_path)
        pad = 120 if cat in ("phrase", "destination") and trk in (1, 4) else (60 if cat == "number" else 80)
        # Keep tight padding between words for smooth natural speech flow
        if trk in (2, 3, 7):
            pad = 45
        elif trk in (5, 6, 8):
            pad = 100
        elif cat == "destination":
            pad = 90
        dur_ms = postprocess_mp3(ffmpeg, raw_path, final_path, trailing_pad_ms=pad)
        ok, v_dur, v_status = verify_mp3(final_path)
        if not ok:
            raise RuntimeError(f"MP3 verification failed for {filename}: {v_status}")

        # Remove raw intermediate? Keep clean generated copy in audio/generated/
        gen_copy = GEN_DIR / f"{trk:04d}_{slug}.mp3"
        shutil.copy2(final_path, gen_copy)
        if raw_path.exists():
            raw_path.unlink()

        entry = {
            "trackNumber": trk,
            "filename": filename,
            "mp3Path": f"/MP3/{filename}",
            "spokenText": display_text,
            "ttsInput": tts_text,
            "category": cat,
            "destination": dest_name,
            "durationMs": v_dur,
            "sizeBytes": final_path.stat().st_size,
            "verified": ok,
            "verificationStatus": v_status,
        }
        tracks.append(entry)
        if dest_name is not None:
            destinations.append({
                "destination": dest_name,
                "normalizedKey": normalize_key(dest_name),
                "trackNumber": trk,
                "filename": filename,
                "durationMs": v_dur,
                "verified": ok,
            })
        if idx % 10 == 0 or idx == len(jobs) or cat != "number":
            print(f"  [{idx:2d}/{len(jobs)}] {filename} ({cat:11s}) {v_dur:4d}ms  \"{display_text}\"", flush=True)

    # Check for duplicate track numbers
    nums = [t["trackNumber"] for t in tracks]
    if len(nums) != len(set(nums)):
        raise RuntimeError("Duplicate track numbers detected!")

    print(f"\n[3/4] Writing manifest & firmware header...")
    manifest = {
        "engine": "edge-tts",
        "voice": VOICE,
        "language": "en-IN",
        "gender": "Female",
        "rate": RATE,
        "pitch": PITCH,
        "format": {
            "container": "mp3",
            "codec": "libmp3lame",
            "sampleRateHz": 44100,
            "channels": 1,
            "bitrate": "128k",
            "id3Tags": False,
        },
        "previewFile": "audio/voice_preview.mp3",
        "totalTracks": len(tracks),
        "destinations": destinations,
        "tracks": tracks,
    }
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    write_firmware_header(tracks, destinations)

    # 4. Build an assembled sample preview using the actual clipped MP3s so we verify concatenation flow!
    sample_tracks = [1, 2, 101, 3, 10 + 6, 10 + 30, 6, 4]
    concat_list = GEN_DIR / "_concat.txt"
    concat_list.write_text(
        "\n".join(f"file '{(MP3_DIR / f'{t:04d}.mp3').as_posix()}'" for t in sample_tracks),
        encoding="utf-8",
    )
    assembled_path = AUDIO_DIR / "assembled_preview_yelahanka_0630pm.mp3"
    subprocess.run(
        [
            ffmpeg, "-y", "-hide_banner", "-loglevel", "error",
            "-f", "concat", "-safe", "0", "-i", str(concat_list),
            "-c:a", "libmp3lame", "-b:a", "128k", "-ac", "1", "-ar", "44100",
            str(assembled_path),
        ],
        check=True,
    )
    concat_list.unlink(missing_ok=True)
    ok_a, dur_a, status_a = verify_mp3(assembled_path)
    print(f"\n[4/4] Assembled preview: {assembled_path.name} ({dur_a} ms, {status_a})")
    print(f"\nDONE: {len(tracks)} verified MP3 files in {MP3_DIR}")


if __name__ == "__main__":
    preview_only = "--preview-only" in sys.argv
    asyncio.run(build_all(preview_only=preview_only))
