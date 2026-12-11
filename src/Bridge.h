#pragma once
#include "Processor.h"

namespace vt {
struct BridgeState {
    juce::String id, name, reference;
    Project project;
    Playback playback;
    CaptureState capture = CaptureState::idle;
    float captureProgress = 0, previewProgress = 0;
    double sampleRate = 44100;
    bool phaseActive = false, phaseAvailable = false;
    bool seekAvailable = false;
    bool onlinePreview = false;
};

class DesktopBridge {
public:
    explicit DesktopBridge(const juce::File& directory);
    ~DesktopBridge();
    std::optional<BridgeState> state() const;
    std::vector<std::pair<juce::String, juce::String>> endpoints() const;
    void select(const juce::String& id);
    bool capture(bool start);
    bool play(const juce::String& hash, Fit, float volume);
    bool playOnline(const Sample&, Fit, float volume);
    bool pause(const juce::String& hash, bool paused);
    bool seek(const juce::String& hash, double position);
    bool stop();
    bool volume(float);
    bool listening() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

class HostBridge {
public:
    HostBridge(Processor&, const juce::File& directory);
    ~HostBridge();
    bool connected() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
}
