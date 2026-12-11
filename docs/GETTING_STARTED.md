# Getting started

## Install and connect

1. Save your work and close FL Studio and Loop Meridian.
2. Run **Loop-Meridian-Setup.exe** from [Releases](https://github.com/furn3r/loop-meridian/releases/latest). The installer places the application in `%ProgramFiles%\Loop Meridian` and the bridge in `%CommonProgramFiles%\VST3` by default. Keep the standard VST3 path for automatic discovery. Choose a separate folder for your samples when prompted.
3. In FL Studio, open **Options → Manage plugins → Find installed plugins**. Load **Loop Meridian Bridge** into a Mixer effect slot. Use the Master to capture the arrangement or a specific Mixer insert to match a single part.
4. Open Loop Meridian. The FL Studio indicator shows the selected mixer connection. If you have multiple bridge instances, choose the one you want from the connection control.

The installer can update the application and bridge together. It reuses the saved library path. The Windows application uses WebView2 Runtime. [FL Studio plugin installation](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/basics_externalplugins.htm) · [Microsoft WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/).

## Match, audition, and import

- Choose **Project Match → Analyze project** and play the section in FL Studio. Capture starts on a bar boundary and listens for up to eight bars. Use **Analyze file** to start with a local audio file.
- Filter results by instrument, genre, sound type, tempo, key, or time signature. Use the **BPM** and **Key** column controls to sort toward the project, and the adjacent reset control to return to the match ranking.
- Click Play on a row. The player follows the project tempo and transposes pitched sounds by default. **1× · Original** restores the original tempo and pitch. The **Key** menu also supports manual semitone shifts. Transposition preserves the source's major or minor mode. Untuned drums keep their pitch under automatic matching.
- A fitted loop starts at the current song position when the bridge has a running transport. Click or drag along the waveform to seek. Pause and resume with the bottom player.
- Drag a local sample to the **Playlist** or **Channel Rack** to insert the fitted WAV. The row menu can reveal the original. Keep any fitted export that an FL Studio project references.

## Libraries and MIDI

- Add folders from **My Folders** or put audio in your chosen sample folder. WAV, AIFF, and FLAC are indexed. Nested sample-bank folders appear under their parent library. A folder may supply `cover.jpg` or `cover.png`.
- Use the heart to save a favorite. The row menu can assign a sound to a pad or create five rhythmic variants. Use **Window → Pads** to open the eight-pad panel.
- MIDI files in added folders appear in **MIDI**. Filter by genre, instrument, part, and meter. Click Play to audition the notes with piano or drum sounds. Drag locally available MIDI into FL Studio. Online MIDI entries must be saved before drag-and-drop.
- The **Downloads** view shows saved catalog sounds. Its delete action sends the downloaded copy to the Windows Recycle Bin.

## Online catalog and Freesound

The online catalog searches open collections and Freesound CC0 together after Freesound is connected. Open **Online Catalog**, choose the Freesound connection control, and paste your personal API token. Create one from your Freesound account. **Add** saves a local copy. For Freesound, that copy is the preview, and the original is available from the source page. [Freesound API credentials](https://freesound.org/apiv2/apply) · [Freesound API documentation](https://freesound.org/docs/api/overview.html).

## Troubleshooting

| Symptom | Check |
| --- | --- |
| The bridge is missing from FL Studio | Run the FL Studio plugin scan again. Check the VST3 installation path. |
| The desktop app does not see FL Studio | Start both applications under the same Windows account. Check that the Mixer insert has an active bridge. |
| Capture waits for audio | Route a playing track through the selected insert. Check the effect bypass and Smart Disable settings. |
| Pitch does not match the arrangement | Check the analyzed key and the player's **Key** setting. You can set the project key in **Project settings**. |
| A known sound is missing | Check the sample folder, file format, and scan status. Refresh the library after moving a folder. |
| An online preview cannot be fitted | Check your connection. Use **1× · Original** to hear the source when it is available. |

Use **EN / RU** at the top of the desktop window to switch the interface language.
