# AquaGrain

Granular sampler (AU / VST3 instrument) for Logic Pro.

- Drop audio (WAV / AIFF / MP3 / M4A / MP4 / MOV / FLAC) on the waveform, or use LOAD.
- Grains stay around **Position** (CLASSIC). LOOP moves back and forth, CLOUD scatters.
- Drag on the waveform to make a **zone**. A zone can take its grains from another file and
  have its own **Pitch** and **Formant** (formant-preserving pitch shift, Signalsmith Stretch).
  Zones never overlap: a new zone cuts the ones under it.
- The audio is stored inside the project (FLAC), so projects reopen with the same sound.

## Install (Mac)

1. Download `AquaGrain-mac` from the latest run in the **Actions** tab and unzip `AquaGrain-AU.zip`.
2. Put `AquaGrain.component` in `~/Library/Audio/Plug-Ins/Components/`.
3. Open Logic → it appears under **AU Instruments › Shohei › AquaGrain**.
   If macOS blocks it: System Settings › Privacy & Security › Allow, or run
   `xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/AquaGrain.component`.

## Level between playback and bounce

All processing runs sample by sample. The render test checks that the output is bit-identical
for block sizes 512 / 37 / 1024 and for realtime vs offline. If a bounce still sounds louder,
check that **Normalize** is set to *Off* in Logic's Bounce window.

## Build

```
cmake -S . -B build -DAQUAGRAIN_TESTS=ON
cmake --build build --target AquaGrain_AU RenderTest
```

Third-party: JUCE 8 (AGPLv3 / commercial), Signalsmith Stretch and Signalsmith Linear (MIT, see ThirdParty).
