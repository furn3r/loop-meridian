#include "Processor.h"
#include "Bridge.h"
#include "Editor.h"
#include <signalsmith-stretch/signalsmith-stretch.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace vt {
namespace {
using juce::String;
using juce::File;
constexpr auto fadeTime = .007;
constexpr uint64_t seekResolution = 1u << 20;
juce::int64 nowMs() { return static_cast<juce::int64>(juce::Time::getMillisecondCounterHiRes()); }
bool saneBpm(double value) { return std::isfinite(value) && value >= 30 && value <= 300; }
bool runningCapture(CaptureState s) {
    return s == CaptureState::waiting || s == CaptureState::capturing || s == CaptureState::ready || s == CaptureState::analysing;
}
double positiveRemainder(double value, double divisor) {
    const auto remainder = std::fmod(value, divisor);
    return remainder < 0 ? remainder + divisor : remainder;
}

juce::AudioBuffer<float> readAudio(juce::AudioFormatReader& reader) {
    if (reader.lengthInSamples < 1 || reader.sampleRate < 8000 || reader.sampleRate > 192000 ||
        reader.lengthInSamples > std::min<juce::int64>(12000000, static_cast<juce::int64>(reader.sampleRate * 120)))
        throw std::runtime_error("length");
    juce::AudioBuffer<float> result(std::clamp(static_cast<int>(reader.numChannels), 1, 2),
        static_cast<int>(reader.lengthInSamples));
    if (!reader.read(&result, 0, result.getNumSamples(), 0, true, result.getNumChannels() == 2))
        throw std::runtime_error("read");
    for (int c = 0; c < result.getNumChannels(); ++c) {
        auto* p = result.getWritePointer(c);
        for (int i = 0; i < result.getNumSamples(); ++i)
            p[i] = std::isfinite(p[i]) ? std::clamp(p[i], -1.f, 1.f) : 0.f;
    }
    return result;
}

juce::AudioBuffer<float> resample(const juce::AudioBuffer<float>& input, double origin, double goal) {
    if (std::abs(origin - goal) < .01) return input;
    const auto step = origin / goal;
    const auto target = static_cast<int>(std::lround(input.getNumSamples() / step));
    if (target < 1 || target > 12000000) throw std::runtime_error("length");
    juce::AudioBuffer<float> result(input.getNumChannels(), target);
    const auto cutoff = std::min(1.0, goal / origin);
    constexpr int half = 12;
    for (int frame = 0; frame < target; ++frame) {
        const auto position = frame * step;
        const auto middle = static_cast<int>(position);
        std::array<double, 2> values{};
        double gain = 0;
        for (int source = middle - half + 1; source <= middle + half; ++source) {
            const auto dt = position - source;
            if (source < 0 || source >= input.getNumSamples() || std::abs(dt) >= half) continue;
            const auto angle = std::numbers::pi_v<double> * dt * cutoff;
            const auto sinc = std::abs(angle) < 1.e-6 ? 1. : std::sin(angle) / angle;
            const auto coefficient = cutoff * sinc * (.5 + .5 * std::cos(std::numbers::pi_v<double> * dt / half));
            for (int c = 0; c < input.getNumChannels(); ++c) values[c] += input.getSample(c, source) * coefficient;
            gain += coefficient;
        }
        for (int c = 0; c < input.getNumChannels(); ++c)
            result.setSample(c, frame, gain != 0 ? static_cast<float>(values[c] / gain) : 0.0f);
    }
    return result;
}

juce::AudioBuffer<float> stretchAudio(const juce::AudioBuffer<float>& input, double rate, int frames, const Fit& fit, bool loop) {
    if (input.getNumSamples() == frames && fit.semitones == 0) return input;
    const auto ratio = static_cast<double>(input.getNumSamples()) / frames;
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    stretch.presetDefault(input.getNumChannels(), static_cast<float>(rate));
    stretch.setTransposeSemitones(static_cast<float>(fit.semitones));
    // Warm up the phase vocoder with preceding/following audio for circular loops.
    const int padding = std::max(stretch.outputSeekLength(static_cast<float>(ratio)), static_cast<int>(rate * .15));
    const int outputPadding = static_cast<int>(std::lround(padding / ratio));
    juce::AudioBuffer<float> padded(input.getNumChannels(), input.getNumSamples() + padding * 2);
    juce::AudioBuffer<float> output(input.getNumChannels(), frames + outputPadding * 2);
    padded.clear();
    for (int c = 0; c < input.getNumChannels(); ++c) {
        padded.copyFrom(c, padding, input, c, 0, input.getNumSamples());
        if (loop) for (int i = 0; i < padding; ++i) {
            const auto tail = ((i - padding) % input.getNumSamples() + input.getNumSamples()) % input.getNumSamples();
            padded.setSample(c, i, input.getSample(c, tail));
            padded.setSample(c, padding + input.getNumSamples() + i, input.getSample(c, i % input.getNumSamples()));
        }
    }
    if (!stretch.exact(padded.getArrayOfReadPointers(), padded.getNumSamples(), output.getArrayOfWritePointers(), output.getNumSamples()))
        throw std::runtime_error("stretch");
    juce::AudioBuffer<float> result(input.getNumChannels(), frames);
    for (int c = 0; c < input.getNumChannels(); ++c)
        result.copyFrom(c, 0, output, c, outputPadding, frames);
    const auto magnitude = result.getMagnitude(0, frames);
    if (magnitude > .9999f) result.applyGain(.9999f / magnitude);
    return result;
}

bool writeWave(const File& target, const juce::AudioBuffer<float>& samples, double rate, double bpm, double beats, Meter meter = {}) {
    juce::TemporaryFile temp(target);
    std::unique_ptr<juce::OutputStream> out = temp.getFile().createOutputStream();
    if (!out) return false;
    juce::WavAudioFormat format;
    auto options = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withBitsPerSample(24)
        .withNumChannels(samples.getNumChannels());
    if (bpm > 0 && beats > 0) {
        options = options.withMetadata(juce::WavAudioFormat::acidTempo, String(bpm, 3))
            .withMetadata(juce::WavAudioFormat::acidStretch, "1");
        if (std::abs(std::round(beats) - beats) < .07)
            options = options.withMetadata(juce::WavAudioFormat::acidBeats, String(juce::roundToInt(beats)));
        if (meter.valid()) options = options.withMetadata(juce::WavAudioFormat::acidNumerator, String(meter.numerator))
            .withMetadata(juce::WavAudioFormat::acidDenominator, String(meter.denominator));
    }
    auto writer = format.createWriterFor(out, options);
    if (!writer || !writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples())) return false;
    writer.reset();
    return temp.overwriteTargetFileWithTemporary();
}

juce::AudioBuffer<float> variationOf(const juce::AudioBuffer<float>& input, double rate, double beats, int version) {
    juce::AudioBuffer<float> output(input);
    const auto length = input.getNumSamples();
    const auto beatCount = std::clamp(beats > 0 ? juce::roundToInt(beats) : 1, 1, 64);
    const auto slots = beatCount * 4;
    constexpr int patterns[5][4]{{0, 0, 2, 1}, {0, 2, 1, 3}, {0, 1, 0, 2}, {0, 3, 2, 3}, {0, 2, 3, 1}};
    constexpr float gains[5][4]{{1.f, .75f, 1.f, .60f}, {1.f, .93f, .74f, 1.f}, {1.f, .62f, .82f, .59f},
        {1.f, .69f, 1.f, .88f}, {1.f, .94f, .68f, .83f}};
    auto edge = [&](int slot) { return static_cast<int>(static_cast<int64_t>(length) * slot / slots); };
    const auto fade = std::max(1, juce::roundToInt(rate * .006));
    for (int slot = 0; slot < slots; ++slot) {
        const auto start = edge(slot);
        const auto frameCount = edge(slot + 1) - start;
        const auto step = slot % 4;
        int sourceSlot = slot - step + patterns[version][step];
        if (version == 2 && step == 3 && slot / 4 % 2 == 1) sourceSlot = slot;
        const auto from = edge(sourceSlot);
        const auto sourceFrames = std::max(1, edge(sourceSlot + 1) - from);
        for (int channel = 0; channel < output.getNumChannels(); ++channel) {
            const auto* original = input.getReadPointer(channel);
            auto* replaced = output.getWritePointer(channel);
            for (int frame = 0; frame < frameCount; ++frame) {
                const auto overlap = std::min({1.f, frame / static_cast<float>(fade), (frameCount - 1 - frame) / static_cast<float>(fade)});
                const auto offset = std::min(frame, sourceFrames - 1);
                const auto source = std::min(length - 1, from + (version == 3 && step == 3 ? sourceFrames - 1 - offset : offset));
                const auto changed = original[source] * gains[version][step];
                replaced[start + frame] = original[start + frame] + overlap * (changed - original[start + frame]);
            }
        }
    }
    return output;
}

File exportPath(const File& exportDir, const Sample& sample, int frames, double rate, Fit fit, bool original) {
    const auto folder = exportDir.getChildFile(original ? "Original" : "Fitted 2")
        .getChildFile(sample.hash.substring(0, 20));
    const auto name = File::createLegalFileName(sample.name).substring(0, 65);
    String suffix;
    if (!original) {
        if (fit.tempoApplied) suffix += " " + String(fit.targetBpm, 3) + " BPM";
        if (fit.meter.valid()) suffix += " " + fit.meter.label().replaceCharacter('/', '-');
        if (fit.keyApplied) suffix += " " + String(fit.semitones > 0 ? "+" : "") + String(fit.semitones) + " st";
        suffix += " @" + String(juce::roundToInt(rate)) + "-" + String(frames);
    }
    return folder.getChildFile((name.isEmpty() ? "Sample" : name) + suffix + ".wav");
}

double outputLength(Fit fit, double rate, int sourceFrames) {
    return fit.tempoApplied && fit.projectBeats > 0
        ? rate * 60 * fit.projectBeats / fit.targetBpm : sourceFrames / fit.tempoRatio;
}

bool needsFittedFile(Fit fit, double fittedFrames, int sourceFrames) {
    return fit.keyApplied || fit.tempoApplied ||
        std::abs(fittedFrames - sourceFrames) >= 1.;
}

File stableWave(const File& exportDir, const Sample& sample, const juce::AudioBuffer<float>& output,
                double rate, Fit fit, bool original) {
    static juce::CriticalSection saveLock;
    const auto target = exportPath(exportDir, sample, output.getNumSamples(), rate, fit, original);
    const auto folder = target.getParentDirectory();
    const juce::ScopedLock lock(saveLock);
    if (folder.createDirectory().failed() && !folder.isDirectory()) throw std::runtime_error("export");
    if (target.getSize() > 44) return target;
    if (original && sample.file.hasFileExtension("wav;wave")) {
        juce::TemporaryFile temp(target);
        if (sample.file.copyFileTo(temp.getFile()) && temp.overwriteTargetFileWithTemporary()) return target;
    } else if (writeWave(target, output, rate, original ? sample.features.bpm : fit.targetBpm,
        original ? sample.features.beats : fit.projectBeats, original ? sample.features.meter : fit.meter)) return target;
    if (target.getSize() > 44) return target;
    throw std::runtime_error("export");
}
}

struct Processor::Prepared {
    juce::AudioBuffer<float> audio;
    Fit fit;
    File fitted, original;
    double rate = 0;
    uint64_t ticket = 0;
    bool loop = false;
    std::atomic<bool> retired{false};
};

class Processor::CaptureWorker final : public juce::Thread {
public:
    explicit CaptureWorker(Processor& processor) : juce::Thread("V Takt analysis"), owner_(processor) { startThread(); }
    ~CaptureWorker() override { signalThreadShouldExit(); notify(); waitForThreadToExit(-1); }
    void run() override {
        while (!threadShouldExit()) {
            owner_.updateCapture();
            owner_.removeRetired();
            wait(24);
        }
    }
private:
    Processor& owner_;
};

Processor::Processor() : Processor(nullptr) {}
Processor::Processor(Library* library) : juce::AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
    sharedLibrary_(library ? nullptr : std::make_unique<juce::SharedResourcePointer<Library>>()),
    library_(library ? library : &sharedLibrary_->get()),
    captureAudio_(maxCapture), worker_(std::make_unique<CaptureWorker>(*this)) {}
Processor::~Processor() {
    hostBridge_.reset();
    desktopBridge_.reset();
    worker_.reset();
    ++nextTicket_;
    jobs_.removeAllJobs(true, -1);
    exportJobs_.removeAllJobs(true, -1);
    variationsJobs_.removeAllJobs(true, -1);
}
juce::AudioProcessorEditor* Processor::createEditor() {
    return hostBridgeMode() ? makeBridgeEditor(*this) : new Editor(*this);
}
void Processor::updateTrackProperties(const TrackProperties& properties) {
    const juce::ScopedLock lock(stateLock_);
    trackName_ = properties.name.value_or(String{}).substring(0, 100);
}
void Processor::enableDesktopBridge(const File& directory) { desktopBridge_ = std::make_unique<DesktopBridge>(directory); }
void Processor::enableHostBridge(const File& directory) { hostBridge_ = std::make_unique<HostBridge>(*this, directory); }
bool Processor::bridgeConnected() const { return desktopBridge_ ? desktopBridge_->state().has_value() : hostBridge_ && hostBridge_->connected(); }
bool Processor::bridgeAvailable() const { return desktopBridge_ && desktopBridge_->listening(); }
String Processor::trackName() const {
    if (desktopBridge_) if (auto state = desktopBridge_->state()) return state->name;
    const juce::ScopedLock lock(stateLock_);
    return trackName_;
}
std::vector<std::pair<String, String>> Processor::bridgeEndpoints() const {
    return desktopBridge_ ? desktopBridge_->endpoints() : std::vector<std::pair<String, String>>{};
}
void Processor::selectBridge(const String& id) {
    if (!desktopBridge_) return;
    localReference_ = false;
    previewViaBridge_ = false;
    stopLocal();
    desktopBridge_->select(id);
}
void Processor::bridgePlay(const String& hash, Fit fit, float volume) {
    auto sample = library_->findSample(hash);
    if (sample && !sample->missing) {
        setVolume(volume);
        playPrepared(std::move(*sample), fit);
    } else {
        stopLocal();
        const juce::ScopedLock lock(stateLock_);
        playback_ = {hash, {}, "missing"};
    }
}

void Processor::bridgePlayOnline(const String& hash, const String& format, const String& name, bool loop, Fit fit, float volume) {
    stopLocal();
    if (format != ".ogg" && format != ".wav" && format != ".mp3") return;
    Sample sample;
    sample.file = library_->onlinePreviewDirectory().getChildFile(hash + format);
    sample.hash = hash;
    sample.name = name;
    sample.kind = loop ? "loop" : "shot";
    setVolume(volume);
    playPrepared(std::move(sample), fit, false);
}

bool Processor::isBusesLayoutSupported(const BusesLayout& layout) const {
    const auto output = layout.getMainOutputChannelSet();
    return layout.getMainInputChannelSet() == output &&
        (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay(double rate, int) {
    sampleRate_.store(std::clamp(rate, 8000., 192000.));
    lastCallback_ = 0;
    hostBpm_ = 0;
    priorLocked_ = false;
}
void Processor::releaseResources() { lastCallback_ = 0; }

Processor::Transport Processor::transport() {
    Transport t;
    if (const auto* playhead = getPlayHead()) if (const auto p = playhead->getPosition()) {
        t.usable = true;
        t.playing = p->getIsPlaying();
        if (const auto bpm = p->getBpm(); bpm && saneBpm(*bpm)) t.bpm = *bpm;
        if (const auto sig = p->getTimeSignature()) {
            t.meter = {sig->numerator, sig->denominator};
            t.barBeats = t.meter.quarterNotes();
        }
        auto ppq = p->getPpqPosition();
        if ((!ppq || !std::isfinite(*ppq)) && t.bpm > 0) {
            if (const auto seconds = p->getTimeInSeconds(); seconds && std::isfinite(*seconds))
                ppq = *seconds * t.bpm / 60.;
            else if (const auto frame = p->getTimeInSamples())
                ppq = *frame * t.bpm / (60. * sampleRate_.load(std::memory_order_relaxed));
        }
        if (ppq && std::isfinite(*ppq) && std::abs(*ppq) < 1.e9) {
            t.phase = true;
            t.ppq = *ppq;
            t.barStart = std::floor(t.ppq / t.barBeats) * t.barBeats;
            if (const auto bar = p->getPpqPositionOfLastBarStart(); bar && std::isfinite(*bar) &&
                *bar <= t.ppq + .001 && t.ppq - *bar <= t.barBeats + .001) t.barStart = *bar;
        }
        if (p->getIsLooping()) if (const auto lp = p->getLoopPoints(); lp && lp->ppqEnd > lp->ppqStart) {
            t.looping = true;
            t.loopStart = lp->ppqStart;
            t.loopEnd = lp->ppqEnd;
        }
    }
    return t;
}

bool Processor::hasRecentHost() const { return nowMs() - lastCallback_.load() <= 1050; }
void Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    juce::ScopedNoDenormals denormals;
    if (isNonRealtime()) {
        phaseActive_ = false;
        return;
    }
    const auto t = transport();
    const auto rate = sampleRate_.load(std::memory_order_relaxed);
    lastCallback_.store(nowMs(), std::memory_order_relaxed);
    hostBpm_.store(t.bpm, std::memory_order_relaxed);
    hostPhase_.store(t.phase, std::memory_order_relaxed);
    hostBarBeats_.store(t.barBeats, std::memory_order_relaxed);
    hostMeter_.store(t.meter.valid() ? t.meter.numerator * 64 + t.meter.denominator : 0, std::memory_order_relaxed);
    if (buffer.getNumSamples() == 0 || buffer.getNumChannels() == 0) return;
    capture(buffer, t, rate);
    mix(buffer, t, rate);
}

void Processor::startProjectAnalysis() {
    if (runningCapture(captureStatus())) return;
    auto prefs = preferences();
    prefs.bpm = 0;
    prefs.key = {};
    prefs.sync = prefs.pitch = true;
    prefs.manualTranspose = false;
    prefs.speedStep = prefs.transpose = 0;
    setPreferences(prefs);
    stop();
    startCapture();
}

void Processor::startCapture() {
    if (desktopBridge_) {
        if (runningCapture(captureState_.load())) cancelCapture_ = true;
        if (desktopBridge_->capture(true)) localReference_ = false;
        return;
    }
    const auto status = captureState_.load();
    if (runningCapture(status)) return;
    {
        const juce::ScopedLock lock(stateLock_);
        project_ = {};
        referenceName_.clear();
    }
    cancelCapture_ = false;
    progress_ = 0;
    target_ = 0;
    deadline_ = nowMs() + 14000;
    captureState_ = CaptureState::waiting;
}

void Processor::cancelCapture() {
    if (desktopBridge_ && !localReference_) desktopBridge_->capture(false);
    else cancelCapture_ = true;
}
CaptureState Processor::captureStatus() const {
    if (desktopBridge_ && !localReference_) {
        if (auto state = desktopBridge_->state()) return state->capture;
        return CaptureState::idle;
    }
    return captureState_.load();
}
float Processor::captureProgress() const {
    if (desktopBridge_ && !localReference_) if (auto state = desktopBridge_->state()) return state->captureProgress;
    return static_cast<float>(progress_.load()) / std::max(1, target_.load());
}
float Processor::previewProgress() const {
    if (previewViaBridge_) if (auto state = desktopBridge_->state()) return state->previewProgress;
    return previewProgress_.load(std::memory_order_relaxed);
}
bool Processor::phaseAvailable() const {
    if (desktopBridge_) if (auto state = desktopBridge_->state()) return state->phaseAvailable;
    return hostPhase_.load() && hasRecentHost();
}
bool Processor::phaseActive() const {
    if (previewViaBridge_) if (auto state = desktopBridge_->state()) return state->phaseActive;
    return phaseActive_.load() && hasRecentHost();
}

void Processor::capture(juce::AudioBuffer<float>& buffer, const Transport& t, double rate) {
    auto state = captureState_.load(std::memory_order_acquire);
    int startSample = 0;
    if (state == CaptureState::waiting) {
        const bool start = t.usable ? t.playing : buffer.getMagnitude(0, buffer.getNumSamples()) > .0008f;
        if (!start || cancelCapture_) return;
        if (t.phase && t.bpm > 0 && (!t.looping || t.loopEnd - t.loopStart >= t.barBeats)) {
            const auto barPhase = t.ppq - t.barStart;
            if (barPhase > .001) {
                const auto untilBar = std::max(0., t.barBeats - barPhase) * rate * 60. / t.bpm;
                if (untilBar >= buffer.getNumSamples()) return;
                startSample = juce::roundToInt(untilBar);
            }
        }
        if (!captureState_.compare_exchange_strong(state, CaptureState::capturing)) return;
        samplesCaptured_ = decimationCount_ = 0;
        phase_ = sampleSum_ = 0;
        captureBpm_ = t.bpm > 0 ? t.bpm : manualBpm_.load();
        captureBarBeats_ = t.barBeats;
        captureMeter_ = t.meter;
        captureStartBeat_ = t.phase ? t.ppq + startSample * t.bpm / (rate * 60.) : 0.;
        constexpr double maxSeconds = maxCapture / double(analysisRate);
        const auto barSeconds = captureBpm_ > 0 ? 60. * t.barBeats / captureBpm_ : 2.;
        const auto loopBars = t.looping && t.loopEnd > t.loopStart
            ? std::max(1., std::round((t.loopEnd - t.loopStart) / t.barBeats)) : 8.;
        const auto bars = std::min({8., loopBars, std::max(1., std::floor(maxSeconds / barSeconds))});
        const auto duration = captureBpm_ > 0 ? barSeconds * bars : 8.;
        target_ = std::clamp(juce::roundToInt(duration * analysisRate), 2 * analysisRate, maxCapture);
        deadline_ = nowMs() + static_cast<juce::int64>(1000. * (std::min(duration, maxSeconds) + 3.));
        state = CaptureState::capturing;
    }
    if (state != CaptureState::capturing || cancelCapture_) return;
    if (t.usable && !t.playing) {
        const auto result = samplesCaptured_ >= analysisRate ? CaptureState::ready : CaptureState::interrupted;
        captureState_.compare_exchange_strong(state, result, std::memory_order_release);
        return;
    }
    const auto goal = target_.load(std::memory_order_relaxed);
    const auto* l = buffer.getReadPointer(0);
    const auto* r = buffer.getNumChannels() >= 2 ? buffer.getReadPointer(1) : l;
    for (int i = startSample; i < buffer.getNumSamples() && samplesCaptured_ < goal; ++i) {
        const auto value = .5f * (l[i] + r[i]);
        sampleSum_ += std::isfinite(value) ? std::clamp(value, -4.f, 4.f) : 0.f;
        ++decimationCount_;
        phase_ += analysisRate;
        if (phase_ >= rate) {
            captureAudio_[samplesCaptured_++] = static_cast<float>(sampleSum_ / decimationCount_);
            phase_ -= rate;
            sampleSum_ = 0;
            decimationCount_ = 0;
        }
    }
    progress_.store(samplesCaptured_, std::memory_order_relaxed);
    if (samplesCaptured_ >= goal)
        captureState_.compare_exchange_strong(state, CaptureState::ready, std::memory_order_release);
}

void Processor::setCaptureResult(Features f, double barBeats, String source, String reference) {
    const juce::ScopedLock lock(stateLock_);
    project_.key = f.key;
    project_.bpm = f.bpm;
    project_.features = std::move(f);
    project_.barBeats = barBeats;
    project_.source = std::move(source);
    referenceName_ = std::move(reference);
}

void Processor::updateCapture() {
    auto s = captureState_.load(std::memory_order_acquire);
    if ((s == CaptureState::waiting || s == CaptureState::capturing || s == CaptureState::ready) && cancelCapture_) {
        captureState_.compare_exchange_strong(s, CaptureState::cancelled);
        return;
    }
    if (s == CaptureState::waiting && nowMs() > deadline_.load()) {
        captureState_.compare_exchange_strong(s, CaptureState::expired);
        return;
    }
    if (s == CaptureState::capturing && (!hasRecentHost() || nowMs() > deadline_.load())) {
        captureState_.compare_exchange_strong(s, CaptureState::interrupted);
        return;
    }
    if (s != CaptureState::ready || !captureState_.compare_exchange_strong(s, CaptureState::analysing)) return;
    try {
        auto f = analyse(std::span<const float>(captureAudio_.data(), static_cast<size_t>(samplesCaptured_)), captureBpm_, captureBarBeats_);
        f.timelineBeat = captureStartBeat_;
        f.meter = captureMeter_;
        std::fill_n(captureAudio_.begin(), samplesCaptured_, 0.f);
        if (cancelCapture_) captureState_ = CaptureState::cancelled;
        else if (f.rms < .00008f) captureState_ = CaptureState::silence;
        else {
            setCaptureResult(f, captureBarBeats_, "host", {});
            captureState_ = CaptureState::complete;
        }
    } catch (...) { captureState_ = CaptureState::failed; }
    // This buffer belongs exclusively to the worker until the next request.
}

void Processor::analyseReference(File file) {
    if (runningCapture(captureState_.load())) return;
    auto prefs = preferences();
    prefs.bpm = 0;
    prefs.key = {};
    prefs.sync = prefs.pitch = true;
    prefs.manualTranspose = false;
    prefs.speedStep = prefs.transpose = 0;
    setPreferences(prefs);
    stop();
    if (desktopBridge_) {
        desktopBridge_->capture(false);
        localReference_ = true;
    }
    cancelCapture_ = false;
    captureState_ = CaptureState::analysing;
    jobs_.addJob([this, file = std::move(file)] {
        try {
            const auto reader = Library::readerFor(file);
            if (!reader) throw std::runtime_error("read");
            const auto mono = monoAtAnalysisRate(*reader, 28);
            auto meter = wavMeter(*reader);
            if (!meter.valid()) meter = meterInName(file.getFileNameWithoutExtension());
            const auto wavBpm = reader->metadataValues[juce::WavAudioFormat::acidTempo].getDoubleValue();
            auto f = analyse(mono, saneBpm(wavBpm) ? wavBpm : bpmInName(file.getFileNameWithoutExtension()), meter.quarterNotes());
            f.meter = meter;
            const auto labeled = keyInName(file.getFileNameWithoutExtension());
            if (labeled.valid()) f.key = labeled;
            if (f.bpm <= 0) {
                double fullBeats = 0.;
                f.bpm = gridBpm(reader->lengthInSamples / reader->sampleRate, true, fullBeats);
                f.beats = mono.size() * f.bpm / (60. * analysisRate);
            }
            if (cancelCapture_) captureState_ = CaptureState::cancelled;
            else if (f.rms < .00008f) captureState_ = CaptureState::silence;
            else { setCaptureResult(f, meter.quarterNotes(), "file", file.getFileNameWithoutExtension()); captureState_ = CaptureState::complete; }
        } catch (...) { captureState_ = CaptureState::failed; }
    });
}

Project Processor::project() const {
    if (desktopBridge_ && !localReference_) if (auto state = desktopBridge_->state()) {
        const auto prefs = preferences();
        auto output = state->project;
        if (!output.key.valid()) output.key = estimateKey(output.features);
        if (prefs.bpm > 0) output.bpm = prefs.bpm;
        if (prefs.key.valid()) output.key = prefs.key;
        if (prefs.meter.valid()) { output.features.meter = prefs.meter; output.barBeats = prefs.meter.quarterNotes(); }
        return output;
    }
    const juce::ScopedLock lock(stateLock_);
    auto output = project_;
    const auto host = hostBpm_.load();
    if (saneBpm(host) && hasRecentHost()) {
        output.bpm = host;
        output.barBeats = hostBarBeats_.load();
        const auto signature = hostMeter_.load();
        if (signature > 0) output.features.meter = {signature / 64, signature % 64};
    }
    if (desktopBridge_ && localReference_)
        if (auto state = desktopBridge_->state(); state && saneBpm(state->project.bpm)) {
            output.bpm = state->project.bpm;
            output.barBeats = state->project.barBeats;
            if (state->project.features.meter.valid()) output.features.meter = state->project.features.meter;
        }
    if (prefs_.bpm > 0) output.bpm = prefs_.bpm;
    if (prefs_.key.valid()) output.key = prefs_.key;
    if (prefs_.meter.valid()) { output.features.meter = prefs_.meter; output.barBeats = prefs_.meter.quarterNotes(); }
    return output;
}
Preferences Processor::preferences() const { const juce::ScopedLock lock(stateLock_); return prefs_; }
void Processor::setPreferences(Preferences prefs) {
    prefs.bpm = saneBpm(prefs.bpm) ? prefs.bpm : 0;
    if (prefs.key.valid()) prefs.key.certainty = 1.f;
    prefs.volume = std::clamp(prefs.volume, 0.f, 1.f);
    prefs.speedStep = std::clamp(prefs.speedStep, -1, 1);
    prefs.transpose = std::clamp(prefs.transpose, -12, 12);
    const juce::ScopedLock lock(stateLock_);
    prefs_ = prefs;
    manualBpm_ = prefs_.bpm;
    volume_ = prefs_.volume;
}
void Processor::setVolume(float gain) {
    gain = std::clamp(gain, 0.f, 1.f);
    {
        const juce::ScopedLock lock(stateLock_);
        prefs_.volume = gain;
        volume_ = gain;
    }
    if (desktopBridge_) desktopBridge_->volume(gain);
}
String Processor::captureReferenceName() const {
    if (desktopBridge_ && !localReference_) if (auto state = desktopBridge_->state()) return state->reference;
    const juce::ScopedLock lock(stateLock_);
    return referenceName_;
}
DrumKit Processor::drumKit() const { const juce::ScopedLock lock(stateLock_); return drumKit_; }
void Processor::setDrumPad(size_t index, const String& hash) {
    if (index >= drumKit_.size() || (hash.isNotEmpty() && (hash.length() != 64 || !hash.containsOnly("0123456789abcdef")))) return;
    const juce::ScopedLock lock(stateLock_);
    drumKit_[index] = hash;
}

Fit Processor::previewFit(const Sample& sample) const {
    const auto prefs = preferences();
    const auto context = project();
    auto fit = fitFor(sample, context, prefs.sync, prefs.pitch && !prefs.manualTranspose);
    fit.phaseAnchor = context.source == "host" && std::isfinite(context.features.timelineBeat) ? context.features.timelineBeat : 0.;
    if (prefs.manualTranspose) {
        fit.semitones = prefs.transpose;
        fit.keyApplied = fit.semitones != 0;
    }
    if (prefs.speedStep != 0) {
        const auto speed = std::ldexp(1.0, prefs.speedStep);
        fit.tempoRatio *= speed;
        if (fit.tempoApplied) fit.projectBeats /= speed;
        else if (sample.loop() && sample.features.bpm > 0 && sample.features.beats > 0) {
            fit.tempoApplied = true;
            fit.targetBpm = sample.features.bpm * speed;
            fit.projectBeats = sample.features.beats;
        }
    }
    return fit;
}

std::unique_ptr<Processor::Prepared> Processor::prepare(const Sample& sample, Fit fit, double rate, uint64_t ticket, bool original, bool persist) {
    if (!sample.file.existsAsFile()) throw std::runtime_error("missing");
    const auto reader = Library::readerFor(sample.file);
    if (!reader) throw std::runtime_error("read");
    const auto input = readAudio(*reader);
    auto result = std::make_unique<Prepared>();
    result->ticket = ticket;
    result->fit = fit;
    result->rate = rate;
    result->loop = sample.loop();
    const auto exportDir = library_->exportDirectory();
    if (original) {
        result->original = stableWave(exportDir, sample, input, reader->sampleRate, {}, true);
        return result;
    }
    const auto atHostRate = resample(input, reader->sampleRate, rate);
    const auto frames = outputLength(fit, rate, atHostRate.getNumSamples());
    if (frames < 1 || frames > 12000000.) throw std::runtime_error("length");
    result->audio = stretchAudio(atHostRate, rate, juce::roundToInt(frames), fit, result->loop);
    if (!persist) return result;
    if (needsFittedFile(fit, frames, atHostRate.getNumSamples())) {
        result->fitted = stableWave(exportDir, sample, result->audio, rate, fit, false);
        result->original = stableWave(exportDir, sample, input, reader->sampleRate, {}, true);
    }
    else {
        result->original = stableWave(exportDir, sample, input, reader->sampleRate, {}, true);
        result->fitted = result->original;
    }
    return result;
}

void Processor::play(Sample sample, bool sourceOnly) {
    const auto fit = sourceOnly ? Fit{} : previewFit(sample);
    if (desktopBridge_ && desktopBridge_->play(sample.hash, fit, preferences().volume)) {
        previewViaBridge_ = true;
        stopLocal();
        return;
    }
    previewViaBridge_ = false;
    playPrepared(std::move(sample), fit);
}

bool Processor::canPlayOnline() const {
    if (desktopBridge_) if (auto state = desktopBridge_->state(); state && state->onlinePreview) return true;
    return !desktopBridge_ || hasRecentHost();
}

bool Processor::playOnline(Sample sample) {
    auto fit = previewFit(sample);
    if (desktopBridge_) if (auto state = desktopBridge_->state()) {
        if (state->onlinePreview && desktopBridge_->playOnline(sample, fit, preferences().volume)) {
            previewViaBridge_ = true;
            stopLocal();
            return true;
        }
        desktopBridge_->stop();
    }
    if (desktopBridge_ && !hasRecentHost()) return false;
    previewViaBridge_ = false;
    playPrepared(std::move(sample), fit, false);
    return true;
}

void Processor::playPrepared(Sample sample, Fit fit, bool persist) {
    const auto rate = sampleRate_.load();
    uint64_t ticket;
    {
        const juce::ScopedLock lock(stateLock_);
        ticket = ++nextTicket_;
        playback_ = {sample.hash, sample.name, {}, {}, {}, fit, true, false};
    }
    jobs_.addJob([this, sample = std::move(sample), fit, rate, ticket, persist] {
        try {
            if (nextTicket_.load() != ticket) return;
            auto result = prepare(sample, fit, rate, ticket, false, persist);
            const juce::ScopedLock state(stateLock_);
            if (nextTicket_.load() != ticket) return;
            playback_.fitted = result->fitted;
            playback_.original = result->original;
            playback_.duration = result->audio.getNumSamples() / result->rate;
            playback_.busy = false;
            const juce::ScopedLock prepared(preparedLock_);
            auto* pointer = result.get();
            owned_.push_back(std::move(result));
            if (auto* stale = posted_.exchange(pointer, std::memory_order_acq_rel)) stale->retired = true;
        } catch (const std::exception& e) {
            const juce::ScopedLock lock(stateLock_);
            if (nextTicket_.load() == ticket) {
                playback_.busy = false;
                playback_.error = e.what();
            }
        }
    });
}

void Processor::pausePreview(const String& hash, bool pause) {
    if (previewViaBridge_) if (auto state = desktopBridge_->state()) {
        if (state->onlinePreview) desktopBridge_->pause(hash, pause);
        return;
    }
    const juce::ScopedLock lock(stateLock_);
    if (hash == playback_.hash && playback_.error.isEmpty()) pausedTicket_ = pause ? nextTicket_.load() : 0;
}

bool Processor::canSeekPreview() const {
    if (previewViaBridge_) if (auto state = desktopBridge_->state()) return state->seekAvailable;
    return true;
}

void Processor::seekPreview(const String& hash, double position) {
    if (hash.isEmpty() || !std::isfinite(position) || position < 0 || position > 1) return;
    if (previewViaBridge_) if (const auto state = desktopBridge_->state()) {
        if (state->seekAvailable) desktopBridge_->seek(hash, position);
        return;
    }
    const juce::ScopedLock lock(stateLock_);
    if (hash != playback_.hash || playback_.error.isNotEmpty()) return;
    // Keep the frame target and its playback ticket in one atomic mailbox for the audio thread.
    const auto fraction = static_cast<uint64_t>(std::llround(position * (seekResolution - 1)));
    previewSeek_.store(nextTicket_.load() * seekResolution + fraction, std::memory_order_release);
}

void Processor::stop() {
    if (desktopBridge_) desktopBridge_->stop();
    previewViaBridge_ = false;
    stopLocal();
}

void Processor::stopLocal() {
    const juce::ScopedLock lock(stateLock_);
    ++nextTicket_;
    playback_.busy = false;
    playback_.error.clear();
}

File Processor::exportFile(const Sample& sample, bool original) const {
    const auto fit = previewFit(sample);
    auto rate = sampleRate_.load();
    if (desktopBridge_) if (auto state = desktopBridge_->state(); state && state->playback.hash == sample.hash &&
        (original || state->playback.fit == fit)) {
        const auto& file = original ? state->playback.original : state->playback.fitted;
        if (file.isAChildOf(library_->exportDirectory()) && file.existsAsFile()) return file;
    }
    {
        const juce::ScopedLock lock(stateLock_);
        if (playback_.hash == sample.hash && (original || playback_.fit == fit)) {
            const auto& file = original ? playback_.original : playback_.fitted;
            if (file.existsAsFile()) return file;
        }
        if (export_.hash == sample.hash && (original || export_.fit == fit)) {
            const auto& file = original ? export_.original : export_.fitted;
            if (file.existsAsFile()) return file;
        }
    }
    if (desktopBridge_) if (auto state = desktopBridge_->state()) rate = state->sampleRate;
    const auto frames = sample.duration * rate;
    if (!original && (!std::isfinite(frames) || frames < 1. || frames > 12000000.)) return {};
    const auto sourceFrames = original ? 0 : static_cast<int>(std::lround(frames));
    const auto fittedFrames = original ? 0. : outputLength(fit, rate, sourceFrames);
    if (!original && (!std::isfinite(fittedFrames) || fittedFrames < 1. || fittedFrames > 12000000.)) return {};
    const auto file = exportPath(library_->exportDirectory(), sample, juce::roundToInt(fittedFrames), rate, fit,
        original || !needsFittedFile(fit, fittedFrames, sourceFrames));
    return file.getSize() > 44 ? file : File{};
}

ExportStatus Processor::exportStatus() const {
    const juce::ScopedLock lock(stateLock_);
    return export_;
}

VariationsStatus Processor::variationsStatus() const {
    const juce::ScopedLock lock(stateLock_);
    return variations_;
}

void Processor::generateVariations(Sample sample) {
    {
        const juce::ScopedLock lock(stateLock_);
        if (variations_.busy || sample.missing) return;
        variations_.name = sample.name;
        variations_.error.clear();
        variations_.count = 0;
        variations_.busy = true;
    }
    const auto fit = previewFit(sample);
    auto rate = sampleRate_.load();
    if (desktopBridge_) if (auto state = desktopBridge_->state()) rate = state->sampleRate;
    variationsJobs_.addJob([this, sample = std::move(sample), fit, rate] {
        int count = 0;
        String error;
        try {
            const auto source = prepare(sample, fit, rate, 0, false);
            auto beats = sample.loop() ? (fit.projectBeats > 0 ? fit.projectBeats : sample.features.beats) : 0.;
            auto bpm = sample.loop() ? (fit.tempoApplied ? fit.targetBpm : sample.features.bpm) : 0.;
            const auto folder = library_->createdDirectory().getChildFile(juce::Uuid().toString());
            if (folder.createDirectory().failed()) throw std::runtime_error("directory");
            auto key = keyForFit(sample);
            if (key.valid()) key.root = (key.root + fit.semitones + 12) % 12;
            for (int i = 0; i < 5; ++i) {
                const auto name = sample.name + " / " + String(i + 1);
                const auto file = folder.getChildFile("Take " + String(i + 1) + ".wav");
                if (!writeWave(file, variationOf(source->audio, rate, beats, i), rate, bpm, beats))
                    throw std::runtime_error("write");
                auto meta = std::make_unique<juce::DynamicObject>();
                meta->setProperty("name", name);
                meta->setProperty("category", sample.category);
                meta->setProperty("kind", sample.kind);
                meta->setProperty("tags", sample.tags + " variation");
                meta->setProperty("source", "Created");
                meta->setProperty("author", sample.author);
                meta->setProperty("sourceUrl", sample.sourceUrl);
                meta->setProperty("license", sample.license);
                meta->setProperty("licenseUrl", sample.licenseUrl);
                meta->setProperty("group", sample.hash);
                meta->setProperty("bpm", bpm);
                meta->setProperty("beats", beats);
                if (key.valid()) {
                    meta->setProperty("key", key.root);
                    if (key.modeKnown) meta->setProperty("mode", key.minor ? "minor" : "major");
                    else meta->setProperty("modeKnown", false);
                }
                if (sample.rootMidi >= 0) meta->setProperty("rootMidi", std::clamp(sample.rootMidi + fit.semitones, 0, 127));
                if (!file.withFileExtension("json").replaceWithText(juce::JSON::toString(juce::var(meta.release()), true)))
                    throw std::runtime_error("metadata");
                ++count;
            }
        } catch (const std::exception& e) { error = e.what(); }
        if (count > 0) library_->addFolder(library_->createdDirectory());
        const juce::ScopedLock lock(stateLock_);
        variations_.count = count;
        variations_.error = error;
        variations_.busy = false;
        ++variations_.version;
    });
}

void Processor::exportSample(Sample sample, bool original) {
    if (exportFile(sample, original).existsAsFile()) return;
    const auto fit = previewFit(sample);
    uint64_t ticket;
    {
        const juce::ScopedLock lock(stateLock_);
        if (export_.hash != sample.hash) export_ = {sample.hash};
        if (export_.fit != fit) export_.fitted = File{};
        export_.fit = fit;
        export_.error.clear();
        export_.busy = true;
        ticket = ++exportTicket_;
    }
    auto rate = sampleRate_.load();
    if (desktopBridge_) if (auto state = desktopBridge_->state()) rate = state->sampleRate;
    exportJobs_.addJob([this, sample = std::move(sample), original, fit, rate, ticket] {
        try {
            {
                const juce::ScopedLock lock(stateLock_);
                if (ticket != exportTicket_) return;
            }
            auto result = prepare(sample, fit, rate, ticket, original);
            const juce::ScopedLock lock(stateLock_);
            if (ticket != exportTicket_) return;
            if (result->original.existsAsFile()) export_.original = result->original;
            if (result->fitted.existsAsFile()) export_.fitted = result->fitted;
            export_.busy = false;
        } catch (const std::exception& e) {
            const juce::ScopedLock lock(stateLock_);
            if (ticket != exportTicket_) return;
            export_.busy = false;
            export_.error = e.what();
        }
    });
}

Playback Processor::playback() const {
    if (previewViaBridge_) if (auto state = desktopBridge_->state()) return state->playback;
    const juce::ScopedLock lock(stateLock_);
    auto p = playback_;
    p.active = audible_.load() != 0 && audible_.load() == nextTicket_.load() && hasRecentHost();
    p.paused = pausedTicket_.load() != 0 && pausedTicket_.load() == nextTicket_.load();
    p.active = p.active && !p.paused;
    return p;
}

void Processor::removeRetired() {
    const juce::ScopedLock lock(preparedLock_);
    std::erase_if(owned_, [](const auto& item) { return item->retired.load(std::memory_order_acquire); });
}

void Processor::mix(juce::AudioBuffer<float>& buffer, const Transport& t, double rate) {
    const auto required = nextTicket_.load(std::memory_order_acquire);
    if (required != seenTicket_) {
        seenTicket_ = required;
        if (queued_) { queued_->retired.store(true, std::memory_order_release); queued_ = nullptr; }
        if (current_) fadeOut_ = true;
    }
    if (auto* incoming = posted_.exchange(nullptr, std::memory_order_acq_rel)) {
        if (incoming->ticket == required) {
            if (queued_) queued_->retired.store(true, std::memory_order_release);
            queued_ = incoming;
            if (current_) fadeOut_ = true;
        } else incoming->retired.store(true, std::memory_order_release);
    }
    const auto paused = pausedTicket_.load(std::memory_order_acquire);
    const auto change = [&] {
        if (current_) current_->retired.store(true, std::memory_order_release);
        current_ = queued_;
        queued_ = nullptr;
        cursor_ = 0;
        previewPhaseOffset_ = 0.;
        envelope_ = 0;
        fadeOut_ = reachedEnd_ = priorLocked_ = false;
        audible_.store(current_ ? current_->ticket : 0, std::memory_order_relaxed);
    };
    if (!current_) {
        if (!queued_) { phaseActive_ = false; previewProgress_ = 0.f; return; }
        change();
    }
    const auto volume = volume_.load(std::memory_order_relaxed);
    const auto speed = t.bpm / (rate * 60.);
    const auto fadeStep = static_cast<float>(1. / (rate * fadeTime));
    const auto compatibleClock = [&](const Prepared* p) {
        return p && p->loop && p->fit.tempoApplied && p->fit.projectBeats > 0 && t.playing && t.phase && t.bpm > 0 &&
            std::abs(t.bpm - p->fit.targetBpm) < .35;
    };
    const auto hostBeat = [&](int frame) {
        auto beat = t.ppq + speed * frame;
        if (t.looping && t.ppq < t.loopEnd && beat >= t.loopEnd)
            beat = t.loopStart + positiveRemainder(beat - t.loopStart, t.loopEnd - t.loopStart);
        return beat;
    };
    auto locked = compatibleClock(current_);
    if (locked && priorLocked_ && std::abs(priorExpectedPpq_ - t.ppq) > .04) envelope_ = 0;
    bool checkSeek = true;
    for (int frame = 0; frame < buffer.getNumSamples() && current_; ++frame) {
        const auto size = current_->audio.getNumSamples();
        if (std::abs(current_->rate - rate) > .01 || size < 1) {
            change(); locked = compatibleClock(current_); checkSeek = true; continue;
        }
        bool sought = false;
        if (checkSeek) {
            checkSeek = false;
            auto request = previewSeek_.load(std::memory_order_acquire);
            if (request / seekResolution == current_->ticket &&
                previewSeek_.compare_exchange_strong(request, 0, std::memory_order_acq_rel)) {
                const auto fraction = static_cast<double>(request % seekResolution) / (seekResolution - 1);
                cursor_ = std::min(size - 1, static_cast<int>(fraction * size));
                envelope_ = 0;
                reachedEnd_ = false;
                sought = true;
                if (locked) previewPhaseOffset_ = current_->fit.phaseAnchor + (static_cast<double>(cursor_) / size) * current_->fit.projectBeats - hostBeat(frame);
            }
        }
        if (current_->ticket == required && current_->ticket == paused) {
            if (!sought && locked && envelope_ > 0) {
                auto position = std::min(size - 1, static_cast<int>(size * positiveRemainder(
                    hostBeat(frame) - current_->fit.phaseAnchor + previewPhaseOffset_, current_->fit.projectBeats) / current_->fit.projectBeats));
                cursor_ = position;
            }
            envelope_ = 0;
            locked = false;
            break;
        }
        if (!current_->loop && cursor_ >= size) reachedEnd_ = true;
        if (!locked && current_->loop && cursor_ >= size) cursor_ = 0;
        if (reachedEnd_ || (fadeOut_ && envelope_ <= 0)) {
            change(); locked = compatibleClock(current_); checkSeek = true; continue;
        }
        auto position = cursor_;
        if (locked) {
            const auto beat = hostBeat(frame) - current_->fit.phaseAnchor + previewPhaseOffset_;
            position = std::min(size - 1, static_cast<int>(size * positiveRemainder(beat, current_->fit.projectBeats) / current_->fit.projectBeats));
        }
        envelope_ = std::clamp(envelope_ + (fadeOut_ ? -fadeStep : fadeStep), 0.f, 1.f);
        auto gain = volume * envelope_;
        if (!current_->loop) gain *= std::min(1.f, (size - position) * fadeStep);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
            float value = 0;
            if (buffer.getNumChannels() == 1 && current_->audio.getNumChannels() == 2)
                value = .5f * (current_->audio.getSample(0, position) + current_->audio.getSample(1, position));
            else value = current_->audio.getSample(std::min(channel, current_->audio.getNumChannels() - 1), position);
            buffer.addSample(channel, frame, value * gain);
        }
        cursor_ = position + 1;
    }
    phaseActive_.store(locked && current_, std::memory_order_relaxed);
    previewProgress_.store(current_ && current_->audio.getNumSamples() > 0 ?
        std::min(1.f, static_cast<float>(cursor_) / current_->audio.getNumSamples()) : 0.f, std::memory_order_relaxed);
    priorExpectedPpq_ = t.ppq + speed * buffer.getNumSamples();
    priorLocked_ = locked && current_;
}

void Processor::getStateInformation(juce::MemoryBlock& destination) {
    const juce::ScopedLock lock(stateLock_);
    auto state = std::make_unique<juce::DynamicObject>();
    state->setProperty("bpm", prefs_.bpm);
    state->setProperty("key", prefs_.key.root);
    state->setProperty("minor", prefs_.key.minor);
    state->setProperty("meter", prefs_.meter.label());
    state->setProperty("english", prefs_.english);
    state->setProperty("sync", prefs_.sync);
    state->setProperty("pitch", prefs_.pitch);
    state->setProperty("volume", prefs_.volume);
    state->setProperty("speedStep", prefs_.speedStep);
    state->setProperty("manualTranspose", prefs_.manualTranspose);
    state->setProperty("transpose", prefs_.transpose);
    juce::Array<juce::var> kit;
    for (const auto& hash : drumKit_) kit.add(hash);
    state->setProperty("drumKit", juce::var(kit));
    state->setProperty("source", project_.source);
    state->setProperty("barBeats", project_.barBeats);
    state->setProperty("features", encodeFeatures(project_.features));
    state->setProperty("reference", referenceName_);
    const auto json = juce::JSON::toString(juce::var(state.release()), true);
    destination.replaceAll(json.toRawUTF8(), json.getNumBytesAsUTF8());
}

void Processor::setStateInformation(const void* data, int length) {
    if (!data || length <= 0 || length > 128 * 1024) return;
    const auto state = juce::JSON::parse(String::fromUTF8(static_cast<const char*>(data), length));
    if (!state.isObject()) return;
    Preferences p;
    p.bpm = static_cast<double>(state.getProperty("bpm", 0.0));
    p.key = {static_cast<int>(state.getProperty("key", -1)), static_cast<bool>(state.getProperty("minor", false)), 1.0f};
    p.meter = meterFromLabel(state["meter"].toString());
    p.english = static_cast<bool>(state.getProperty("english", false));
    p.sync = static_cast<bool>(state.getProperty("sync", true));
    p.pitch = static_cast<bool>(state.getProperty("pitch", true));
    p.volume = static_cast<float>(static_cast<double>(state.getProperty("volume", .59)));
    p.speedStep = static_cast<int>(state.getProperty("speedStep", 0));
    p.manualTranspose = static_cast<bool>(state.getProperty("manualTranspose", false));
    p.transpose = static_cast<int>(state.getProperty("transpose", 0));
    setPreferences(p);
    const auto kit = state["drumKit"];
    const auto* pads = kit.getArray();
    for (size_t i = 0; i < drumPadCount; ++i) {
        setDrumPad(i, {});
        if (pads && i < static_cast<size_t>(pads->size())) setDrumPad(i, (*pads)[static_cast<int>(i)].toString());
    }
    auto features = decodeFeatures(state["features"]);
    const auto beats = static_cast<double>(state.getProperty("barBeats", 4.0));
    setCaptureResult(features, features.meter.valid() ? features.meter.quarterNotes() : std::clamp(beats, .125, 128.),
        state["source"].toString(), state["reference"].toString());
    if (desktopBridge_) localReference_ = state["source"].toString() == "file";
}
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    auto processor = std::make_unique<vt::Processor>();
    processor->enableHostBridge(vt::Library::defaultDirectory());
    return processor.release();
}
