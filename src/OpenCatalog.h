#pragma once
#include "Freesound.h"

namespace vt {
struct OpenSound {
    juce::int64 id = 0;
    juce::String url, audioUrl;
    juce::int64 bytes = 0;
    Sample sample;
    GenreTags genres;
};

struct OpenCatalogResult {
    std::vector<OpenSound> entries;
    int total = 0;
    bool hasNext = false, unreachable = false, partial = false;
};

struct CatalogMidi {
    juce::int64 id = 0;
    juce::String name, pack, kit, audioUrl, key;
    double bpm = 0;
    juce::int64 bytes = 0;
    juce::String genre, instrument;
    Meter meter;
    double duration = 0;
};

struct MidiPreview {
    struct Note {
        int pitch = 0, velocity = 0, channel = 0;
        double start = 0, duration = 0, beat = -1, beatDuration = 0;
    };
    std::vector<Note> notes;
    juce::String pattern;
    int totalNotes = 0;
    double duration = 0, bpm = 0;
    Key key;
    Meter meter;
    juce::String instrument;
};

class OpenCatalog {
public:
    OpenCatalogResult search(const juce::String& text, int page, double projectBpm,
                             const juce::String& projectKey, const FreeSoundFilters&,
                             bool pitch = true, std::optional<int> manualTranspose = {});
    const std::vector<CatalogMidi>& midi();
    void rememberAnalysis(juce::int64 id, Sample sample);

private:
    void fetchProducerSpace();
    void updateGenres();
    std::vector<OpenSound> producerSpace_, stargate_;
    std::vector<CatalogMidi> midi_;
    double lastProducerFetch_ = -1, lastStargateFetch_ = -1;
};

juce::MemoryBlock openCatalogAudio(const OpenSound&);
std::optional<Sample> analyseOpenCatalogAudio(const OpenSound&, const juce::MemoryBlock&);
bool saveOpenCatalogSample(const OpenSound&, const juce::File& directory);
juce::File midiTarget(const CatalogMidi&, const juce::File& directory);
bool saveCatalogMidi(const CatalogMidi&, const juce::File& directory);
MidiPreview inspectMidi(juce::InputStream&);
MidiPreview inspectCatalogMidi(const CatalogMidi&);
}
