# Audio Tool

A real-time audio player built for the Low-Level Programming course (TU Wien).

It plays WAV files through a three-thread pipeline: a raylib UI thread, a DSP worker thread, and a platform audio thread (ALSA on Linux, WASAPI on Windows), communicating only through lock-free SPSC queues.

## Features

- WAV playback: 16/24/32-bit integer and 32-bit float, mono or stereo
- Resampling of any input rate to 48 kHz output
- Playback speed and pitch, volume, low-pass and high-pass filters
- Oscilloscope fed by the audio thread
- Drag and drop WAV files, or open them from the audios folder

## Building

Requires a C++23 compiler, CMake 3.20+, Conan 2, and on Linux the ALSA development headers (`libasound2-dev`).

```
conan install . --build=missing -s build_type=Release
cmake --preset conan-release        # Linux
cmake --preset conan-default        # Windows
cmake --build --preset conan-release
```

On Linux you can then start the app with `./run.sh`, or run `./build/Release/audio_tool` directly. On Windows the executable is at `build/Release/audio_tool.exe`.

## Architecture

![Architecture](architecture.svg)

The UI pushes commands (play, pause, seek, filter changes), the DSP decodes and processes WAV data and pushes 256-frame blocks, and the audio thread writes PCM to the device while mirroring played samples back for the oscilloscope.

## Releases

Every push to main builds both platforms with GitHub Actions and publishes two rolling releases (`release-linux`, `release-windows`) containing the binary and sample audio files.
