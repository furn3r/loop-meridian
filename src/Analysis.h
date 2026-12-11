#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <optional>
#include <vector>
#include <span>

namespace vt {
constexpr int analysisRate = 8192;
constexpr int wavePoints = 60;
constexpr int chromaWindows = 8;
constexpr double shortPitchSeconds = 2.5;
constexpr int matchFramesPerSecond = 8;

struct MatchFrame {
    std::array<uint8_t, 12> chroma{};
    std::array<uint8_t, 3> bands{};
    uint8_t onset = 0;
};

struct Key {
    int root = -1;
    bool minor = false;
    float certainty = 0;
    bool modeKnown = true;
    bool valid() const { return root >= 0 && root < 12; }
};

struct SampleNameMetadata {
    Key key;
    int rootMidi = -1;
    double bpm = 0;
    bool usesPositionalMetadata = false;
};

struct Meter {
    int numerator = 0, denominator = 0;
    bool valid() const { return numerator >= 1 && numerator <= 32 && denominator >= 1 &&
        denominator <= 32 && (denominator & (denominator - 1)) == 0; }
    double quarterNotes() const { return valid() ? 4. * numerator / denominator : 4.; }
    juce::String label() const;
    bool operator==(const Meter&) const = default;
};

Meter meterFromLabel(const juce::String&);
Meter meterInName(const juce::String&);
Meter wavMeter(const juce::AudioFormatReader&);
Meter midiMeter(const juce::MidiFile&);

struct Features {
    std::array<float, 12> chroma{};
    std::array<std::array<float, 12>, chromaWindows> windows{};
    std::array<float, 16> rhythm{};
    std::array<float, wavePoints> wave{};
    std::array<float, 4> tone{}; // centroid, brightness, flatness, attack
    std::vector<MatchFrame> timeline;
    Key key;
    int dominantMidi = -1;
    double bpm = 0, beats = 0;
    double timelineBeat = 0;
    float tempoConfidence = 0;
    float density = 0, rms = 0;
    Meter meter;
};

struct Sample {
    juce::File file;
    juce::String name, category, kind, tags, source, author, sourceUrl, license, licenseUrl, hash, group;
    juce::String bpmOrigin, keyOrigin;
    juce::String folderTags, catalogRoot;
    int rootMidi = -1;
    double duration = 0;
    bool favorite = false, missing = false;
    Features features;
    bool loop() const { return kind == "loop"; }
};

struct Project {
    double bpm = 0;
    double barBeats = 4;
    Key key;
    Features features;
    juce::String source;
};

struct Fit {
    double tempoRatio = 1, projectBeats = 0, targetBpm = 0;
    int semitones = 0;
    bool tempoApplied = false, keyApplied = false, excessive = false;
    double phaseAnchor = 0;
    Meter meter;
    bool operator==(const Fit&) const;
};

juce::String guessCategory(const juce::String&);
juce::String drumRole(const Sample&);
bool matchesInstrument(const Sample&, const juce::String&);
struct GenreTags {
    juce::StringArray labels;
    bool inferred = false;
    bool fromPack = false;
};
struct GenreDefinition {
    const char* label;
    const char* family;
    const char* parent;
    std::initializer_list<const char*> aliases;
};
std::span<const GenreDefinition> genreDefinitions();
GenreTags genresFor(const Sample&);
std::vector<GenreTags> classifyGenres(std::span<const Sample>);

struct ProjectPlacement {
    enum KeyMatch { exact, fitted, exempt, different, unknown };
    KeyMatch keyMatch = exempt;
    Key fittedKey;
    int midi = -1;
    double bpmDistance = -1.;
};

struct Match {
    Sample sample;
    Fit fit;
    float score = 0;
    enum Reason { neutral, tempo, key, rhythm, transpose, drumRole, similar } reason = neutral;
    int direct = 0;
    int projectFit = 0;
    ProjectPlacement placement;
    bool tightFit = false;
};

struct ProjectCompatibility {
    float score = 0;
    int label = 0;
    bool measured = false;
};

juce::String midiPattern(const juce::MidiFile&, double* duration = nullptr);
juce::String midiInstrument(const juce::MidiFile&, const juce::String& description);

Features analyse(std::span<const float>, double bpm = 0, double barBeats = 4);
Key estimateKey(const Features&);
Key keyForFit(const Sample&);
double gridBpm(double seconds, bool loop, double& beats);
std::vector<float> monoAtAnalysisRate(juce::AudioFormatReader&, double maxSeconds);
std::array<float, wavePoints> thumbnail(juce::AudioFormatReader&);
Key keyInName(const juce::String&, int* rootMidi = nullptr);
double bpmInName(const juce::String&);
SampleNameMetadata metadataInSampleName(const juce::String&);
juce::String keyName(Key, bool english);
juce::String pitchName(int);
juce::var encodeFeatures(const Features&);
Features decodeFeatures(const juce::var&);
Fit fitFor(const Sample&, const Project&, bool tempo, bool pitch);
int directProjectMatch(const Sample&, const Project&);
ProjectPlacement projectPlacement(const Sample&, const Project&, const Fit&);
bool hasProjectAudio(const Project&);
ProjectCompatibility projectCompatibility(const Sample&, const Project&, const Fit&);
bool strongProjectFit(const Sample&, const Project&, const Fit&, const ProjectPlacement&, const ProjectCompatibility&);
std::vector<Match> rank(std::vector<Sample>, const Project&, const Sample* similarTo = nullptr,
                        bool pitch = true, std::optional<int> manualTranspose = {});
}
