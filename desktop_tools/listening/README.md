# pico2vibe M5.1 Offline Listening Interface

A standalone, zero-dependency HTML/CSS/JavaScript A/B comparison utility for generated M5.1 listening packs.

## Features
- **Local-only**: Runs directly in the browser with no CDN imports and no network uploads.
- **Sample-aligned Web Audio clock**: All candidate WAVs for the active signal start simultaneously on one shared `AudioContext` clock and loop identically.
- **Click-free switching**: 15 ms linear crossfade (`gainA + gainB = 1`) via per-track `GainNode`s preserves phase coherence during switching.
- **Blind-by-default**: Loads `blind_manifest.json` without reading `answer_key.json` until you explicitly click **Reveal Identities**.
- **Raw vs Level-Matched**: Toggle between raw and loudness/RMS-matched renders while preserving the playhead position.
- **Scoring & JSON Export**: Rate each blind slot and export results cleanly as `m5-1-listening-evaluation.json`.

## Usage
1. Generate a listening pack locally:
   ```bash
   python desktop_tools/scripts/generate_listening_pack.py --exe build/m5-1/desktop/m5_audio_compare --set musical --group classic_pulse --blind --seed 42
   ```
   Use a new or empty output folder for each pack. The exported listening_pack_id links scores to the correct key.
2. Open `desktop_tools/listening/index.html` in Chromium, Edge, or Firefox (either via `file://` or a local `python -m http.server --directory desktop_tools/listening 8000`).
3. Click **Select Listening Pack Folder** and pick the generated `build/m5-1/listening_pack` directory.
4. Audition with `Space` (Play/Pause), `0` (Dry Reference), and `1..9` (Blind candidates).
5. Export your scores before optionally clicking **Reveal Identities**.
