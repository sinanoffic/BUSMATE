#!/usr/bin/env python3
"""
Add a new bus destination recording to BUSMATE's MP3 library,
update audio/audio_manifest.json, and regenerate firmware/audio_tracks.h.

Usage:
    python audio/add_destination.py "Shivajinagar"
"""
import asyncio
import json
import re
import shutil
import sys
from pathlib import Path

from generate_audio import (
    GEN_DIR,
    MANIFEST_PATH,
    MP3_DIR,
    find_ffmpeg,
    normalize_key,
    postprocess_mp3,
    synth_to_file,
    verify_mp3,
    write_firmware_header,
)


async def add_destination(name: str) -> None:
    name = name.strip()
    if not name:
        raise SystemExit("Destination name cannot be empty.")

    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    norm = normalize_key(name)

    for d in manifest.get("destinations", []):
        if d["normalizedKey"] == norm:
            print(f"Destination '{name}' already exists as {d['filename']} (track {d['trackNumber']}).")
            return

    existing_dest_tracks = [int(d["trackNumber"]) for d in manifest.get("destinations", [])]
    next_track = max(existing_dest_tracks, default=100) + 1
    filename = f"{next_track:04d}.mp3"
    slug = "dest_" + re.sub(r"[^a-z0-9]+", "_", norm).strip("_")

    ffmpeg = find_ffmpeg()
    raw_path = GEN_DIR / f"{next_track:04d}_{slug}_raw.mp3"
    final_path = MP3_DIR / filename

    print(f"Generating track {next_track} ({filename}) for destination '{name}'...")
    await synth_to_file(name, raw_path)
    dur_ms = postprocess_mp3(ffmpeg, raw_path, final_path, trailing_pad_ms=90)
    ok, v_dur, v_status = verify_mp3(final_path)
    if not ok:
        raise RuntimeError(f"Verification failed: {v_status}")

    shutil.copy2(final_path, GEN_DIR / f"{next_track:04d}_{slug}.mp3")
    raw_path.unlink(missing_ok=True)

    manifest["tracks"].append({
        "trackNumber": next_track,
        "filename": filename,
        "mp3Path": f"/MP3/{filename}",
        "spokenText": name,
        "ttsInput": name,
        "category": "destination",
        "destination": name,
        "durationMs": v_dur,
        "sizeBytes": final_path.stat().st_size,
        "verified": ok,
        "verificationStatus": v_status,
    })
    manifest["destinations"].append({
        "destination": name,
        "normalizedKey": norm,
        "trackNumber": next_track,
        "filename": filename,
        "durationMs": v_dur,
        "verified": ok,
    })
    manifest["totalTracks"] = len(manifest["tracks"])

    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    write_firmware_header(manifest["tracks"], manifest["destinations"])
    print(f"Added '{name}' -> /MP3/{filename} ({v_dur} ms).")
    print("Next steps:")
    print("  1. Copy the new file into /MP3/ on your microSD card (or run audio/copy_to_sd.ps1).")
    print("  2. Re-compile & upload firmware/BUSMATE_ESP32.ino so the new destination mapping is included.")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit('Usage: python audio/add_destination.py "Destination Name"')
    asyncio.run(add_destination(" ".join(sys.argv[1:])))
