#pragma once
#include "Library.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>

namespace vt {
class DesktopBridge;
class HostBridge;
constexpr size_t drumPadCount = 8;
using DrumKit = std::array<juce::String, drumPadCount>;
enum class CaptureState : uint8_t { idle, waiting, capturing, ready, analysing, complete, silence, interrupted, expired, cancelled, failed };

struct Preferences {
    double bpm = 0;
    Key key;
    bool english = false, sync = true, pitch = true;
    float volume = .59f;
    int speedStep = 0, transpose = 0;
    bool manualTranspose = false;
    Meter meter;
};

struct Playback {
    juce::String hash, name, error;
    juce::File fitted, original;
    Fit fit;
    bool busy = false, active = false;
    double duration = 0;
    bool paused = false;
};

struct ExportStatus {
    juce::String hash, error;
    juce::File fitted, original;
    Fit fit;
    bool busy = false;
};
struct VariationsStatus {
    juce::String name, error;
    int count = 0, version = 0;
    bool busy = false;
};

class Processor : public juce::AudioProcessor {
public:
    Processor();
    explicit Processor(Library*);
    ~Processor() override;
    using AudioProcessor::processBlock;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    const juce::String getName() const override { return "Loop Meridian Bridge"; }
    double getTailLengthSeconds() const override { return 0.; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    void updateTrackProperties(const TrackProperties&) override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    void startCapture();
    void startProjectAnalysis();
    void cancelCapture();
    void analyseReference(juce::File);
    CaptureState captureStatus() const;
    float captureProgress() const;
    Project project() const;
    Preferences preferences() const;
    void setPreferences(Preferences);
    void setVolume(float);
    void play(Sample, bool sourceOnly = false);
    bool playOnline(Sample);
    bool canPlayOnline() const;
    void pausePreview(const juce::String&, bool pause);
    void seekPreview(const juce::String& hash, double position);
    bool canSeekPreview() const;
    void stop();
    void exportSample(Sample, bool original);
    juce::File exportFile(const Sample&, bool original) const;
    ExportStatus exportStatus() const;
    void generateVariations(Sample);
    VariationsStatus variationsStatus() const;
    Playback playback() const;
    Fit previewFit(const Sample&) const;
    float previewProgress() const;
    Library& library() { return *library_; }
    bool phaseAvailable() const;
    bool phaseActive() const;
    bool hasRecentHost() const;
    juce::String captureReferenceName() const;
    DrumKit drumKit() const;
    void setDrumPad(size_t, const juce::String& hash);
    void enableDesktopBridge(const juce::File& directory);
    void enableHostBridge(const juce::File& directory);
    bool desktopMode() const { return desktopBridge_ != nullptr; }
    bool hostBridgeMode() const { return hostBridge_ != nullptr; }
    bool bridgeConnected() const;
    bool bridgeAvailable() const;
    juce::String trackName() const;
    std::vector<std::pair<juce::String, juce::String>> bridgeEndpoints() const;
    void selectBridge(const juce::String&);
    void bridgePlay(const juce::String& hash, Fit, float volume);
    void bridgePlayOnline(const juce::String& hash, const juce::String& format, const juce::String& name, bool loop, Fit, float volume);
    double deviceRate() const { return sampleRate_.load(); }

private:
    struct Transport {
        double bpm = 0, barBeats = 4;
        double ppq = 0, barStart = 0, loopStart = 0, loopEnd = 0;
        bool usable = false, playing = false, phase = false, looping = false;
        Meter meter;
    };
    struct Prepared;
    class CaptureWorker;
    Transport transport();
    void capture(juce::AudioBuffer<float>&, const Transport&, double);
    void mix(juce::AudioBuffer<float>&, const Transport&, double);
    void updateCapture();
    void removeRetired();
    std::unique_ptr<Prepared> prepare(const Sample&, Fit, double rate, uint64_t ticket, bool original, bool persist = true);
    void setCaptureResult(Features, double barBeats, juce::String source, juce::String reference);
    void playPrepared(Sample, Fit, bool persist = true);
    void stopLocal();

    std::unique_ptr<juce::SharedResourcePointer<Library>> sharedLibrary_;
    Library* library_;
    mutable juce::CriticalSection stateLock_;
    Preferences prefs_;
    Project project_;
    juce::String referenceName_;
    juce::String trackName_;
    Playback playback_;
    DrumKit drumKit_;
    ExportStatus export_;
    VariationsStatus variations_;
    uint64_t exportTicket_ = 0;
    std::atomic<double> sampleRate_{44100}, hostBpm_{0}, hostBarBeats_{4}, manualBpm_{0};
    std::atomic<int> hostMeter_{0};
    std::atomic<juce::int64> lastCallback_{0}, deadline_{0};
    std::atomic<bool> hostPhase_{false}, phaseActive_{false};
    std::atomic<float> volume_{.59f};
    std::atomic<float> previewProgress_{0.f};
    std::atomic<CaptureState> captureState_{CaptureState::idle};
    std::atomic<bool> cancelCapture_{false};
    std::atomic<int> progress_{0}, target_{0};
    static constexpr int maxCapture = analysisRate * 40;
    std::vector<float> captureAudio_;
    int samplesCaptured_ = 0, decimationCount_ = 0;
    double captureBpm_ = 0, captureBarBeats_ = 4, phase_ = 0, sampleSum_ = 0;
    double captureStartBeat_ = 0.;
    Meter captureMeter_;

    mutable juce::CriticalSection preparedLock_;
    std::vector<std::unique_ptr<Prepared>> owned_;
    std::atomic<Prepared*> posted_{nullptr};
    std::atomic<uint64_t> nextTicket_{0}, audible_{0};
    std::atomic<uint64_t> previewSeek_{0};
    std::atomic<uint64_t> pausedTicket_{0};
    uint64_t seenTicket_ = 0;
    Prepared* current_ = nullptr;
    Prepared* queued_ = nullptr;
    int cursor_ = 0;
    float envelope_ = 0;
    bool fadeOut_ = false, reachedEnd_ = false;
    double priorExpectedPpq_ = 0;
    double previewPhaseOffset_ = 0;
    bool priorLocked_ = false;
    juce::ThreadPool jobs_{2};
    juce::ThreadPool exportJobs_{1};
    juce::ThreadPool variationsJobs_{1};
    std::unique_ptr<CaptureWorker> worker_;
    std::unique_ptr<DesktopBridge> desktopBridge_;
    std::unique_ptr<HostBridge> hostBridge_;
    std::atomic<bool> localReference_{false};
    std::atomic<bool> previewViaBridge_{false};
};
}
