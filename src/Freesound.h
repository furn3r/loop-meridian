#pragma once
#include "Analysis.h"
#include <optional>
#include <vector>

namespace vt {
struct FreeSoundEntry {
    juce::int64 id = 0;
    juce::String name, uploader, preview, ogg, tags, tonality;
    double duration = 0, bpm = 0;
    bool loop = false;
    juce::String categoryCode, analysisOgg, pack;
    int noteMidi = -1;
    bool singleEvent = false;
};
struct FreeSoundFilters {
    juce::String instrument, genre, kind, key;
    int minBpm = 0, maxBpm = 0;
    int minDuration = 0, maxDuration = 0;
    juce::String sort;
    juce::String meter;
};
struct FreeSoundResult {
    std::vector<FreeSoundEntry> entries;
    enum Error { none, auth, slow, connection } error = none;
    int total = 0;
    bool hasNext = false;
};
std::vector<FreeSoundEntry> cc0Sounds(const juce::var& reply);
FreeSoundResult searchFreesound(const juce::String& text, const juce::String& token, int page = 1,
                                double projectBpm = 0, const FreeSoundFilters& = {});
Sample freesoundMetadata(const FreeSoundEntry&, const Features& = {});
std::optional<Sample> analyseFreesoundPreview(const FreeSoundEntry&);
std::optional<Sample> analyseFreesoundPreview(const FreeSoundEntry&, const juce::MemoryBlock&, bool mp3 = false);
juce::MemoryBlock downloadFreesoundPreview(const juce::String& url);
bool saveFreesoundSample(const FreeSoundEntry&, const juce::File& directory);
}
