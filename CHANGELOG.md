# Changelog

## 1.4.7

- Enable automatic BPM and pitch fitting by default across the application. The player's **1× · Original** restores the source tempo and pitch.
- Keep declared loop beat counts when fitting BPM. Align online and local audio previews to the current FL Studio transport position where available.
- Route eligible online previews through the shared fitting engine and support Freesound MP3 previews on Windows.
- Use MIDI beat positions for project-tempo auditions and infer a preview key when the file has no key tag.

## 1.4.6

- Capture up to eight bars and compare candidate notes, rhythmic accents, and spectral overlap against the captured audio.
- Analyze more online candidates and move stronger audio-confirmed matches to the top.

## 1.4.5

- Add time-signature filters, unified playback controls, and project-aware sorting.
- Bundle the Groove MIDI Dataset and add filters for genre, instrument, part, and meter.
- Align the installer and VST3 bridge with the desktop design.
