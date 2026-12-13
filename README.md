# Drum Sampler

This is a drum sampler plug-in for VCV rack. It allows you to load in and play drum samples accessibly. It is meant to be paired with a companion sequencer. As well as trigger inputs, it also has volt-per-octave inputs. I made this plug-in because I wanted to do drums excessively, but didn't have a way of doing them. So I made this. It was vibe-coded with AI, open code specifically. I am not a software developer and do not claim to be. If you are a user, then feel free to enjoy this plugin, and if you notice any bugs or errors, please report them. If you are a developer and feel that you can make a meaningful improvement or contribution to this plugin, then please feel free to submit that contribution for review.

An accessible 8-slot drum sampler for VCV Rack, built RackAccess-first. Each
slot has its own trigger, pitch knob plus volt-per-octave input, decay,
volume, start/end slice points, reverse, loop, choke group, time stretch, and
high-quality (cubic) playback toggle — with matching CV inputs throughout —
plus a stereo mix output alongside the eight individual slot outputs.
Samples load from the module context menu.

## Using Drum Sampler with VoiceOver and RackAccess

Tab order follows the panel slot rows, then the mix outputs. Every slot has
the same dedicated controls, spoken as “Slot N …”:

- **Slot N Pitch** — −24 to +24 semitones, spoken in semitones. The
  **Slot N V/Oct** input adds 1 volt per octave on top of the knob, so slots
  can be played melodically.
- **Slot N Decay** — 0.01–2 s, spoken in seconds.
- **Slot N Volume** — level, spoken as a percentage display.
- **Slot N Start** / **Slot N End** — slice start and end points as percent
  of the sample (End defaults to 100%).
- **Slot N Mute**, **Slot N Reverse**, **Slot N Loop** — Off/On switches, each
  with a matching CV input (gate-level).
- **Slot N Choke Group** — 0 (none) to 8; triggering a slot chokes other
  playing slots in the same group, hi-hat style.
- **Slot N Time Stretch** — ×0.25 to ×4 playback rate, spoken as a multiplier.
- **Slot N High Quality** — Off/On cubic interpolation playback.

Matching CV inputs per slot: **Trigger**, **V/Oct**, **Decay CV**,
**Volume CV**, **Start CV**, **End CV**, **Mute CV**, **Reverse CV**,
**Loop CV**, and **Time Stretch CV**.

**Loading samples:** open the module context menu — **Slot 01–08: Load
sample…** opens a file picker, **Clear sample** unloads. On macOS,
**Paste file path from clipboard** loads a file path copied in your file manager (Finder on macOS, Explorer/file lists on Windows, copied URI/path on Linux where xclip or wl-paste is available). On macOS, sample decoding uses
AudioToolbox (many formats); on Windows/Linux, WAV decoding uses the bundled
dr_wav loader.

**Outputs:** **Slot 1–8 Audio** individual outputs, plus **Mix Left** and
**Mix Right** stereo mix.

## Controls reference (per slot, ×8)

| Control | Range | Default | Spoken value |
|---|---|---|---|
| Pitch | −24 to +24 st | 0 st | semitones |
| Decay | 0.01–2 s | 1 s | seconds |
| Volume | 0–2 | 1 | percent display |
| Start / End | 0–100% | 0% / 100% | percent |
| Time Stretch | ×0.25–×4 | ×1 | multiplier |
| Choke Group | 0–8 | 0 | group number |
| Mute / Reverse / Loop / High Quality | Off / On | Off | On/Off |

## Ports (per slot, ×8)

Trigger, V/Oct, Decay CV, Volume CV, Start CV, End CV, Mute CV, Reverse CV,
Loop CV, Time Stretch CV inputs; Audio output. Plus Mix Left and Mix Right
outputs.

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/DrumSampler-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v2.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence and origins

Drum Sampler is free software under the **GNU General Public License v3.0 or
later** (see the `LICENSE` file). Bundled component: `src/dr_wav.h` (dr_libs
WAV loader, public domain or MIT-0), used for sample decoding on
Windows/Linux.
