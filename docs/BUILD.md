# Build Loop Meridian

## Requirements

- Windows x64, Visual Studio 2022 Build Tools with **Desktop development with C++**, and a Windows SDK.
- CMake 3.24 or newer, Ninja, Git, and PowerShell. Use a developer shell configured for the MSVC x64 toolchain.
- Microsoft Edge WebView2 Runtime to run the Windows desktop UI.

## Build and test

Run these commands from the repository root in an x64 Developer PowerShell.

```powershell
./tools/dependencies.ps1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target VTaktDesktop VTakt_VST3 vtakt_checks
ctest --test-dir build -R vtakt_sample_import --output-on-failure
```

The desktop executable is under `build/VTaktDesktop_artefacts/Release/`. The bridge bundle is under `build/VTakt_artefacts/Release/VST3/`. The CMake target names retain the original internal project name.

Download and expand **Loop-Meridian-1.4.7-bank.zip** from [Releases](https://github.com/furn3r/loop-meridian/releases/latest) in the repository root. The archive has a top-level `Bank` directory. Put `Bank` beside the desktop executable or set `VTAKT_BANK` to its absolute path for local use. For the full suite, configure `VTAKT_BANK_DIR` with that same directory.

```powershell
cmake -S . -B build -DVTAKT_BANK_DIR="$PWD/Bank"
./build/vtakt_checks.exe --ensure-bank-cache "$PWD/Bank"
ctest --test-dir build --output-on-failure
```

The full suite covers starter-bank integrity, pitch and tempo fitting, transport-phase playback, bridge messages, and library imports. The tests use isolated temporary libraries.

## Package the installer

Download the [Groove MIDI archive](https://storage.googleapis.com/magentadata/datasets/groove/groove-v1.0.0-midionly.zip). The packaging script verifies its SHA-256, includes the accompanying license and attribution, and checks each starter-bank audio file against the manifest.

```powershell
./tools/build-installer.ps1 -BuildDirectory build -BankDirectory Bank `
  -DrumMidiArchive ./groove-v1.0.0-midionly.zip -Destination ./Loop-Meridian-Setup.exe
```

The first normal configuration downloads the pinned WebView2 SDK. For an offline rebuild, supply `JUCE_WEBVIEW2_PACKAGE_LOCATION` with the directory containing the extracted SDK package and use the vendored source archive.

## Dependencies

| Component | Pinned version | Terms |
| --- | --- | --- |
| [JUCE](https://github.com/juce-framework/JUCE/blob/8.0.12/LICENSE.md) | 8.0.12 | AGPL v3 option used for this distribution |
| [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) | 1.4.0 | MIT |
| [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) | 0.6.4 | MIT |
| [SQLite](https://sqlite.org/copyright.html) | 3.51.2 | Public domain |
| [VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) | 3.8, bundled with JUCE | MIT |
| [Microsoft WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.3485.44) | 1.0.3485.44 | Microsoft package terms |

Exact revisions and the SQLite archive hash are in [dependencies.ps1](../tools/dependencies.ps1). Audio and MIDI provenance is documented in [Sound credits](SOUND_CREDITS.md).
