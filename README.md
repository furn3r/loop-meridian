<div align="center">
  <img src="assets/LoopMeridianIcon.png" alt="Loop Meridian logo" width="104">
  <h1>Loop Meridian</h1>
  <p><strong>Find samples in the context of your FL Studio project.</strong></p>
  <p>Free, open-source Splice alternative for FL Studio · Windows x64</p>
  <p>
    <a href="https://github.com/furn3r/loop-meridian/releases/latest"><strong>Download for Windows</strong></a> ·
    <a href="docs/GETTING_STARTED.md">Getting started</a> ·
    <a href="docs/BUILD.md">Build from source</a> ·
    <a href="https://github.com/furn3r/loop-meridian/issues">Report an issue</a>
  </p>
</div>

![Loop Meridian Project Match in English](docs/media/project-match.png)

Loop Meridian is a Windows desktop companion for producers who want to hear a loop against their arrangement before bringing it into FL Studio. The VST3 bridge captures a passage from your mixer, sends the project tempo to the browser, and plays auditions through the mixer at the current position in the song.

## What you can do

| Workflow | Features |
| --- | --- |
| Match a project | Capture up to eight bars. Rank sounds by harmony, rhythm, tempo, meter, and how much space they leave in the mix. |
| Audition in sync | Fit loop tempo and transpose tonal clips automatically. Compare with the source in **1× · Original**. |
| Bring sounds into FL Studio | Drag a fitted WAV into the Playlist or Channel Rack. Keep favorites and a set of eight audition pads. |
| Browse audio | Index your folders and search the starter bank, Open Catalog, or Freesound CC0. Filter by instrument, genre, key, BPM, sound type, duration, and meter. |
| Explore MIDI | Preview note patterns as piano or drums. Browse 1,150 bundled Groove MIDI performances and import your own MIDI folders. |

## Quick start

1. Download **Loop-Meridian-Setup.exe** from [Releases](https://github.com/furn3r/loop-meridian/releases/latest) and run it on Windows x64.
2. In FL Studio, open **Options → Manage plugins → Find installed plugins**. Add **Loop Meridian Bridge** to a Mixer effect slot.
3. Open Loop Meridian and select **Project Match → Analyze project**. Play the passage you want to match in FL Studio.
4. Audition sounds, then drag a sample from the list into the Playlist.

The [user guide](docs/GETTING_STARTED.md) covers setup, project matching, personal libraries, MIDI, Freesound, and troubleshooting.

## Documentation

| Guide | Covers |
| --- | --- |
| [Getting started](docs/GETTING_STARTED.md) | Install, connect FL Studio, audition, and import |
| [Build from source](docs/BUILD.md) | Dependencies, Windows builds, tests, and installer packaging |
| [Architecture](docs/ARCHITECTURE.md) | Audio engine, project matching, bridge, catalog, and UI |
| [Sound credits](docs/SOUND_CREDITS.md) | Audio and MIDI attribution, licenses, and upstream sources |
| [Contributing](CONTRIBUTING.md) | Reporting issues and preparing changes |
| [Changelog](CHANGELOG.md) | Release history |

## License

Loop Meridian is licensed under [AGPL-3.0](LICENSE). The bundled audio starter bank is CC0-1.0. The Google Magenta Groove MIDI Dataset is CC BY 4.0. See the [sound credits](docs/SOUND_CREDITS.md) for source attribution and [build guide](docs/BUILD.md#dependencies) for third-party code.
