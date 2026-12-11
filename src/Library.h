#pragma once
#include "Analysis.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <functional>
#include <map>

namespace vt {
struct Query {
    juce::String text, category, kind, source, instrument, drumRole, excludeHash;
    bool favorites = false, describe = false, eitherMode = false, availableOnly = false;
    double minBpm = 0, maxBpm = 0;
    Key key;
    std::optional<bool> minorOnly;
};

struct ScanStatus {
    int total = 0, indexed = 0, skipped = 0, missing = 0;
    juce::StringArray examples;
    bool running = false, bank = false;
};

struct ImportedMidi {
    juce::int64 id = 0;
    juce::File file;
    juce::String name, bank, folder, pattern;
    double bpm = 0;
    Key key;
    double duration = 0;
    Meter meter;
    juce::String instrument, genre, part;
    bool bundled = false;
};

class Library : private juce::Timer {
public:
    Library();
    Library(juce::File libraryDirectory, juce::File bankDirectory, juce::File samplesDirectory = {});
    ~Library() override;
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void addFolder(juce::File);
    void rescan();
    void startSampleImport();
    juce::File samplesDirectory() const { return samplesDirectory_; }
    std::vector<juce::File> importFolders() const;
    std::map<juce::String, std::vector<juce::File>> sampleLocations() const;
    bool canGroupBanks(const juce::File& root) const;
    bool isNewBank(const juce::File& root, const juce::File& folder) const;
    std::vector<ImportedMidi> importedMidi() const;
    juce::File bankDirectory() const { return bank_; }
    juce::File onlinePreviewDirectory() const { return directory_.getChildFile("Online Preview"); }
    int midiRevision() const { return midiRevision_.load(); }
    std::vector<Sample> search(const Query&) const;
    std::optional<Sample> findSample(const juce::String& hash) const;
    void setFavorite(const juce::String&, bool, std::function<void(bool)> done = {});
    void removeDownload(juce::int64, std::function<void(bool)>);
    ScanStatus scanStatus() const;
    int revision() const { return revision_.load(); }
    juce::File exportDirectory() const;
    juce::File createdDirectory() const;
    juce::File freesoundDirectory() const;
    juce::File openCatalogDirectory() const;
    juce::File midiDirectory() const;
    juce::int64 downloadId(const Sample&) const;
    juce::File indexFile() const { return directory_.getChildFile("catalog-v1.sqlite3"); }
    static juce::File defaultDirectory();
    static juce::File findBank();
    static juce::File findSamplesDirectory();
    static juce::File desktopExecutable();
    static bool supported(const juce::File&);
    static std::unique_ptr<juce::AudioFormatReader> readerFor(const juce::File&);
    static bool hasCurrentBankFeatureCache(const juce::File& bank);
    static juce::var bankFeatureCache(const juce::File& bank);

private:
    using FolderSnapshot = std::map<juce::String, std::pair<juce::int64, juce::int64>>;
    bool scan(juce::File, bool isBank, const FolderSnapshot* expectedFiles = nullptr);
    void begin();
    void timerCallback() override;
    void checkSampleFolder();
    void checkMissingFiles();
    void checkMidiFiles();
    void rememberExistingBanks();
    bool usesSampleFolder(const juce::File&) const;

    juce::File directory_, bank_, samplesDirectory_;
    mutable juce::CriticalSection lock_;
    ScanStatus status_;
    std::atomic<int> revision_{0};
    std::atomic<int> midiRevision_{0};
    std::atomic<bool> closing_{false};
    std::atomic<bool> sampleCheckQueued_{false};
    std::optional<FolderSnapshot> observedSamples_, indexedSamples_;
    struct MidiIndexEntry {
        std::pair<juce::int64, juce::int64> stamp;
        std::optional<ImportedMidi> midi;
    };
    std::map<juce::String, MidiIndexEntry> midiIndex_;
    std::vector<ImportedMidi> midiFiles_;
    juce::StringArray existingBanks_;
    double nextMidiCheck_ = 0;
    double nextMissingCheck_ = 0;
    juce::ThreadPool jobs_{1};
};
}
