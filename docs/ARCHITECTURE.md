# Architecture

| Area | Role | Source |
| --- | --- | --- |
| Desktop application | JUCE audio device and Windows WebView2 with a bundled HTML interface | [Desktop.cpp](../src/Desktop.cpp), [DesktopWebEditor.cpp](../src/DesktopWebEditor.cpp), [LoopMeridian.html](../assets/LoopMeridian.html) |
| Project analysis | Captures audio and compares chroma, rhythmic accents, and spectral overlap after tempo and pitch fitting | [Processor.cpp](../src/Processor.cpp), [Analysis.cpp](../src/Analysis.cpp) |
| Bridge and preview | Transfers tempo, transport position, analysis, and preview controls between the desktop app and VST3 over localhost | [Bridge.cpp](../src/Bridge.cpp), [Processor.cpp](../src/Processor.cpp) |
| Catalog | Indexes local audio and MIDI with SQLite and FTS5, fetches metadata and online previews on demand | [Library.cpp](../src/Library.cpp), [Freesound.cpp](../src/Freesound.cpp), [OpenCatalog.cpp](../src/OpenCatalog.cpp) |
| Installer | Installs the application, VST3 bundle, starter content, and shortcuts | [tools/setup](../tools/setup), [build-installer.ps1](../tools/build-installer.ps1) |

The bridge captures a passage on a bar boundary. The matching engine compares candidates after mapping them onto the project tempo and pitch. It weighs the notes that sound at the same time and the rhythmic and spectral space left in the mix. Audio analysis and matching run locally.

The player prepares audio off the real-time thread with Signalsmith Stretch. When FL Studio supplies a playing transport, the bridge selects the corresponding position in the prepared loop from the host beat clock. The same fitted WAV can be exported for drag-and-drop. Standalone previews use the desktop audio device.

Freesound and Open Catalog requests retrieve results and previews from their public services. Local library paths, favorites, fitted exports, and bridge state belong to the desktop profile.
