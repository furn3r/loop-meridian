#include "Analysis.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <regex>
#include <map>
#include <unordered_map>

namespace vt {
namespace {
constexpr int fftSize = 4096;
constexpr auto pi = juce::MathConstants<double>::pi;
constexpr std::array<float, 12> majorProfile{6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f};
constexpr std::array<float, 12> minorProfile{6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f};
constexpr std::array<int, 7> majorScale{0,2,4,5,7,9,11}, minorScale{0,2,3,5,7,8,10};
constexpr int pitchClass(int value) { return (value % 12 + 12) % 12; }
constexpr int signedInterval(int interval) { const int shift = pitchClass(interval); return shift > 6 ? shift - 12 : shift; }

template<typename Array> float cosine(const Array& a, const Array& b) {
    float dot = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        aa += a[i] * a[i];
        bb += b[i] * b[i];
    }
    return dot / std::max(0.000001f, std::sqrt(aa * bb));
}
template<typename Array> void normalise(Array& a) {
    auto sum = std::accumulate(a.begin(), a.end(), 0.0f);
    if (sum > 0) for (auto& f : a) f /= sum;
}
float profileScore(const std::array<float, 12>& chroma, const std::array<float, 12>& model, int root) {
    std::array<float, 12> observations{}, expected{};
    const auto mean = std::accumulate(model.begin(), model.end(), 0.0f) / 12;
    for (int i = 0; i < 12; ++i) {
        observations[i] = chroma[(root + i) % 12] - 1.0f / 12;
        expected[i] = model[i] - mean;
    }
    return cosine(observations, expected);
}
Key harmonicKey(const Features&, const std::array<float, 12>&, int);
float harmonicWindows(const Features& a, const Features& b, int shift) {
    float total = 0;
    int count = 0;
    for (int w = 0; w < chromaWindows; ++w) {
        std::array<float, 12> shifted{};
        for (int i = 0; i < 12; ++i) shifted[pitchClass(i + shift)] = a.windows[w][i];
        if (std::accumulate(shifted.begin(), shifted.end(), 0.0f) > .5f &&
            std::accumulate(b.windows[w].begin(), b.windows[w].end(), 0.0f) > .5f) {
            total += cosine(shifted, b.windows[w]);
            ++count;
        }
    }
    return count >= 4 ? total / count : 0.57f;
}
template<class Array> juce::var arrayValue(const Array& floats) {
    juce::Array<juce::var> output;
    for (const auto f : floats) output.add(f);
    return output;
}
template<class Array> void readArray(const juce::var& value, Array& into) {
    if (const auto* a = value.getArray())
        for (size_t i = 0; i < std::min(into.size(), static_cast<size_t>(a->size())); ++i)
            into[i] = static_cast<float>(static_cast<double>((*a)[static_cast<int>(i)]));
}
}

juce::String Meter::label() const {
    return valid() ? juce::String(numerator) + "/" + juce::String(denominator) : juce::String{};
}

Meter meterFromLabel(const juce::String& text) {
    const auto parts = juce::StringArray::fromTokens(text.trim(), "/-", {});
    if (parts.size() != 2 || !parts[0].containsOnly("0123456789") || !parts[1].containsOnly("0123456789")) return {};
    const Meter meter{parts[0].getIntValue(), parts[1].getIntValue()};
    return meter.valid() ? meter : Meter{};
}

Meter meterInName(const juce::String& text) {
    static const std::regex explicitMeter(R"((?:\b(?:meter|time[-_ ]?signature|timesig)[_ -]+(\d{1,2})[-_/](\d{1,2})\b)|(?:\b(\d{1,2})/(\d{1,2})\b))", std::regex::icase);
    std::smatch match;
    const auto source = text.toStdString();
    if (!std::regex_search(source, match, explicitMeter)) return {};
    const auto index = match[1].matched ? 1 : 3;
    return meterFromLabel(juce::String(match[index].str()) + "/" + juce::String(match[index + 1].str()));
}

Meter wavMeter(const juce::AudioFormatReader& reader) {
    const Meter meter{reader.metadataValues[juce::WavAudioFormat::acidNumerator].getIntValue(),
        reader.metadataValues[juce::WavAudioFormat::acidDenominator].getIntValue()};
    return meter.valid() ? meter : Meter{};
}

Meter midiMeter(const juce::MidiFile& file) {
    juce::MidiMessageSequence signatures;
    file.findAllTimeSigEvents(signatures);
    if (const auto* first = signatures.getEventPointer(0)) {
        Meter meter;
        first->message.getTimeSignatureInfo(meter.numerator, meter.denominator);
        if (meter.valid()) return meter;
    }
    return {};
}

double gridBpm(double seconds, bool loop, double& beats) {
    if (!std::isfinite(seconds) || seconds <= 0) return 0;
    double best = 100, bpm = 0;
    for (double count : {1. / 32, 1. / 16, 1. / 8, .25, .5, 1., 2., 3., 4., 6., 8., 12., 16., 24., 32., 48., 64., 96., 128.}) {
        if (loop && count < 1) continue;
        const auto candidate = count * 60 / seconds;
        const auto preference = std::abs(std::log2(candidate / 120)) +
            (count == 3 || count == 6 || count == 12 || count == 24 || count == 48 || count == 96 ? .18 : 0);
        if (preference < best) {
            best = preference;
            beats = count;
            bpm = candidate;
        }
    }
    return std::clamp(bpm, 30., 300.);
}

juce::String midiPattern(const juce::MidiFile& midi, double* duration) {
    constexpr int width = 192, height = 24;
    constexpr double limit = 24.;
    struct Note { int pitch; double start, end; };
    std::vector<Note> notes;
    auto timed = midi;
    timed.convertTimestampTicksToSeconds();
    if (duration) *duration = timed.getLastTimestamp();
    auto length = 0.;
    int low = 127, high = 0;
    for (int track = 0; track < timed.getNumTracks(); ++track)
        for (const auto* event : *timed.getTrack(track)) {
            const auto time = event->message.getTimeStamp();
            if (time >= limit) break;
            if (!event->message.isNoteOn() || time < 0 || notes.size() >= 4096) continue;
            const auto pitch = event->message.getNoteNumber();
            const auto end = event->noteOffObject ? event->noteOffObject->message.getTimeStamp() : time + .18;
            notes.push_back({pitch, time, std::min(limit, std::max(time + .018, end))});
            low = std::min(low, pitch);
            high = std::max(high, pitch);
            length = std::max(length, notes.back().end);
        }
    if (notes.empty()) return {};
    length = std::clamp(length + .20, .45, limit);
    std::array<std::array<unsigned char, width>, height> bars{};
    for (const auto& note : notes) {
        const auto x = std::clamp(int(note.start * width / length), 0, width - 1);
        const auto y = high == low ? height / 2 : 2 + (high - note.pitch) * (height - 5) / (high - low);
        const auto end = std::clamp(int(std::ceil(note.end * width / length)), x + 1, width);
        std::fill(bars[y].begin() + x, bars[y].begin() + end, 1);
    }
    juce::String path;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            if (!bars[y][x]) continue;
            const auto start = x;
            while (x + 1 < width && bars[y][x + 1]) ++x;
            path << 'M' << start << ' ' << y << 'h' << x + 1 - start;
        }
    return path;
}

juce::String midiInstrument(const juce::MidiFile& midi, const juce::String& description) {
    int drums = 0, tonal = 0, program = -1;
    for (int i = 0; i < midi.getNumTracks(); ++i)
        for (const auto* event : *midi.getTrack(i)) {
            const auto& message = event->message;
            if (message.isNoteOn()) message.getChannel() == 10 ? ++drums : ++tonal;
            if (program < 0 && message.isProgramChange() && message.getChannel() != 10)
                program = message.getProgramChangeNumber();
        }
    Sample sample;
    sample.name = description;
    sample.category = guessCategory(description);
    if (drums > tonal || sample.category == "drums") return "Drums";
    for (const auto& pair : {std::pair{"guitars", "Guitars"}, {"strings", "Strings"}, {"keys", "Keys"},
             {"bass", "Bass"}, {"synths", "Synths"}, {"mallets", "Mallets"}})
        if (matchesInstrument(sample, pair.first)) return pair.second;
    if (program >= 0 && program < 8) return "Keys";
    if (program >= 24 && program < 32) return "Guitars";
    if (program >= 32 && program < 40) return "Bass";
    if (program >= 40 && program < 56) return "Strings";
    if (program >= 80 && program < 104) return "Synths";
    return "Melody";
}

Features analyse(std::span<const float> samples, double providedBpm, double barBeats) {
    Features f;
    if (samples.empty()) return f;
    f.bpm = providedBpm;
    f.tempoConfidence = providedBpm > 0 ? 1.0f : 0.0f;
    double squares = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
        const auto x = samples[i];
        squares += x * x;
        const auto bucket = std::min<size_t>(wavePoints - 1, i * wavePoints / samples.size());
        f.wave[bucket] = std::max(f.wave[bucket], std::abs(x));
    }
    f.rms = static_cast<float>(std::sqrt(squares / samples.size()));
    const auto peak = *std::max_element(f.wave.begin(), f.wave.end());
    if (peak > 0.001f) {
        auto attack = std::find_if(f.wave.begin(), f.wave.end(), [peak](float x) { return x > peak * .68f; });
        f.tone[3] = juce::jlimit(0.f, 1.f, float(attack - f.wave.begin()) / wavePoints * 2);
        for (auto& x : f.wave) x /= peak;
    }
    if (f.rms < 0.00008f) return f;

    constexpr int hop = 128;
    constexpr int matchHop = analysisRate / matchFramesPerSecond;
    constexpr double envelopeRate = static_cast<double>(analysisRate) / hop;
    const auto frames = samples.size() / hop;
    f.timeline.resize((samples.size() + matchHop - 1) / matchHop);
    std::vector<std::array<float, 3>> bandEnergy(f.timeline.size());
    std::vector<std::array<float, 12>> localChroma(f.timeline.size());
    std::vector<float> onsets(frames);
    float preceding = 0, low = 0, mid = 0;
    for (size_t frame = 0; frame < frames; ++frame) {
        float power = 0, edge = 0, bassPower = 0, midPower = 0, highPower = 0;
        const auto start = frame * hop;
        for (size_t i = start; i < start + hop; ++i) {
            const auto x = samples[i];
            power += x * x;
            if (i) edge += std::abs(x - samples[i-1]);
            low += .105f * (x - low);
            mid += .44f * (x - mid);
            bassPower += low * low;
            midPower += (mid - low) * (mid - low);
            highPower += (x - mid) * (x - mid);
        }
        auto& bands = bandEnergy[start / matchHop];
        bands[0] += bassPower; bands[1] += midPower; bands[2] += highPower;
        const auto level = std::log1p(40 * std::sqrt(power / hop) + 10 * edge / hop);
        onsets[frame] = std::max(0.f, level - preceding - .044f);
        preceding = level;
    }
    const auto onsetMax = onsets.empty() ? 0.f : *std::max_element(onsets.begin(), onsets.end());
    int attacks = 0;
    for (size_t i = 1; i + 1 < frames; ++i)
        if (onsets[i] > std::max(.06f, onsetMax * .13f) &&
            onsets[i] >= onsets[i - 1] && onsets[i] > onsets[i + 1]) ++attacks;
    if (frames >= 52 && attacks >= 3 && !f.bpm) {
        std::array<float, 94> corr{};
        for (size_t lag = 12; lag < corr.size(); ++lag) {
            if (lag * 2 + 1 >= frames) break;
            float cross = 0, a2 = 0, b2 = 0;
            for (size_t i = lag + 1; i < frames; ++i) {
                const auto a = onsets[i], b = std::max({onsets[i - lag],
                    onsets[i - lag - 1] * .69f, onsets[i - lag + 1] * .69f});
                cross += a * b;
                a2 += a * a;
                b2 += b * b;
            }
            corr[lag] = cross / std::max(.000001f, std::sqrt(a2 * b2));
        }
        int best = 0;
        float score = 0;
        const auto duration = samples.size() / double(analysisRate);
        for (int lag = 16; lag < 72; ++lag) {
            const auto candidate = 60 * envelopeRate / lag;
            const auto prefer = 1 - .16f * std::abs(std::log2(float(candidate / 114)));
            const auto bars = duration * candidate / (60. * std::max(.5, barBeats));
            const auto closure = duration >= 1.4 && bars >= .94 &&
                std::abs(bars - std::round(bars)) < std::min(.2, .035 * bars) ? .075f : 0.f;
            const auto value = prefer * (corr[lag] + (lag * 2 < 94 ? .18f * corr[lag * 2] : 0.f)) +
                closure * corr[lag];
            if (value > score) { score = value; best = lag; }
        }
        if (score > (frames >= 240 ? .27f : .45f) && best > 0) {
            const auto left = corr[best - 1], middle = corr[best], right = corr[best + 1];
            const auto curve = left - 2 * middle + right;
            const auto adjustment = std::abs(curve) > .0001f ? std::clamp(.5f * (left - right) / curve, -.5f, .5f) : 0.f;
            const auto measured = 60 * envelopeRate / (best + adjustment);
            const auto beats = duration * measured / 60.;
            const auto alignedBeats = std::round(beats / std::max(.5, barBeats)) * barBeats;
            const auto exactGrid = alignedBeats * 60. / duration;
            f.bpm = alignedBeats >= std::max(.5, barBeats) && std::abs(exactGrid - measured) / measured < .016
                ? std::round(exactGrid * 10) / 10. : std::round(measured * 10) / 10.;
            f.tempoConfidence = std::min(1.0f, score * .82f);
        }
    }
    const auto seconds = static_cast<double>(samples.size()) / analysisRate;
    if (f.bpm > 0) f.beats = seconds * f.bpm / 60;
    if (frames > 2) {
        for (size_t i = 1; i + 1 < frames; ++i) {
            if (onsets[i] < std::max(.06f, onsetMax * .10f) ||
                onsets[i] < onsets[i-1] || onsets[i] <= onsets[i+1]) continue;
            f.density += 1;
            auto& attack = f.timeline[i * hop / matchHop].onset;
            attack = std::max(attack, static_cast<uint8_t>(std::lround(255 * std::sqrt(onsets[i] / onsetMax))));
            if (f.bpm > 0) {
                const auto beat = i / envelopeRate * f.bpm / 60;
                const auto bin = static_cast<int>(std::lround(beat * 16 / std::max(1.0, barBeats))) % 16;
                f.rhythm[bin] += std::min(1.0f, onsets[i]);
            }
        }
        f.density /= static_cast<float>(std::max(.3, seconds));
        normalise(f.rhythm);
    }

    juce::dsp::FFT fft(12);
    std::array<float, fftSize * 2> data{};
    std::array<float, fftSize> window{};
    for (int i = 0; i < fftSize; ++i) window[i] = static_cast<float>(.5 - .5 * std::cos(2 * pi * i / (fftSize - 1)));
    std::array<float, 128> fundamentals{};
    std::array<float, 12> bass{};
    int active = 0, spectra = 0;
    // Short notes and fast attacks spread tonal energy into adjacent bins.
    const int peakRadius = seconds <= shortPitchSeconds ? 2 : 0;
    for (size_t start = 0; start < samples.size(); start += matchHop) {
        if (start && start + fftSize > samples.size()) break;
        data.fill(0);
        const auto length = std::min<size_t>(fftSize, samples.size() - start);
        for (size_t i = 0; i < length; ++i)
            data[i] = samples[start + i] * window[i * (fftSize - 1) / std::max<size_t>(1, length - 1)];
        fft.performFrequencyOnlyForwardTransform(data.data(), true);
        const auto strongest = *std::max_element(data.begin() + 12, data.begin() + 900);
        if (strongest < .035f) continue;
        float total = 0, pitchPower = 0, weightedHz = 0, brightness = 0, sumMagnitude = 0, logMagnitude = 0;
        int fundamental = -1, bassNote = -1, lastPitchBin = 11;
        std::array<float, 12> frame{};
        for (int k = 12; k < 900; ++k) {
            const auto value = data[k];
            total += value * value;
            weightedHz += 2 * k * value;
            if (k >= 330) brightness += value;
            sumMagnitude += value;
            logMagnitude += std::log(std::max(.00001f, value));
            if (value < strongest * .115f || value <= data[k-1] || value < data[k+1]) continue;
            const auto left = std::log(std::max(.00001f, data[k - 1]));
            const auto middle = std::log(std::max(.00001f, value));
            const auto right = std::log(std::max(.00001f, data[k + 1]));
            const auto curve = left - 2 * middle + right;
            const auto offset = std::abs(curve) > .00001f ? std::clamp(.5f * (left - right) / curve, -.5f, .5f) : 0.f;
            const auto hz = (k + offset) * 2;
            const auto note = 69 + 12 * std::log2(hz / 440);
            const int nearest = static_cast<int>(std::lround(note));
            if (std::abs(note - nearest) > .32f) continue;
            const auto pitch = pitchClass(nearest);
            if (bassNote < 0 && value > strongest * .25f) bassNote = pitch;
            if (fundamental < 0 && value > strongest * .45f && nearest >= 0 && nearest < 128 &&
                length * hz >= analysisRate * 5.0) fundamental = nearest;
            frame[pitch] += std::pow(value / strongest, 1.45f) * std::min(1.49f, std::sqrt(235 / hz));
            const auto peakEnd = std::min(k + peakRadius, 899);
            for (int bin = std::max(lastPitchBin + 1, k - peakRadius); bin <= peakEnd; ++bin)
                pitchPower += data[bin] * data[bin];
            lastPitchBin = peakEnd;
        }
        if (sumMagnitude > 0) {
            f.tone[0] += weightedHz / sumMagnitude / 1798.f;
            f.tone[1] += brightness / sumMagnitude;
            f.tone[2] += std::min(1.f, std::exp(logMagnitude / 880.f) * 880.f / sumMagnitude);
            ++spectra;
        }
        if (pitchPower < total * .23f) continue;
        normalise(frame);
        const auto centre = start + length / 2;
        const auto w = std::min<size_t>(chromaWindows - 1, centre * chromaWindows / samples.size());
        auto& current = localChroma[centre / matchHop];
        for (int k = 0; k < 12; ++k) {
            f.chroma[k] += frame[k];
            f.windows[w][k] += frame[k];
            current[k] += frame[k];
        }
        if (bassNote >= 0) bass[bassNote] += 1;
        if (fundamental >= 0) fundamentals[fundamental] += 1;
        ++active;
    }
    if (spectra) for (size_t i = 0; i < 3; ++i) f.tone[i] /= spectra;
    if (f.timeline.size() > 2 && samples.size() >= fftSize) {
        localChroma.front() = localChroma[1] = localChroma[2];
        const auto lastCentre = (samples.size() - fftSize) / matchHop + fftSize / (2 * matchHop);
        std::fill(localChroma.begin() + lastCentre + 1, localChroma.end(), localChroma[lastCentre]);
    }
    float peakBandEnergy = 0.f;
    for (const auto& bands : bandEnergy) peakBandEnergy = std::max(peakBandEnergy, std::accumulate(bands.begin(), bands.end(), 0.f));
    for (size_t i = 0; i < f.timeline.size(); ++i) {
        auto& chroma = localChroma[i];
        normalise(chroma);
        for (size_t note = 0; note < chroma.size(); ++note)
            f.timeline[i].chroma[note] = static_cast<uint8_t>(std::lround(255 * chroma[note]));
        if (peakBandEnergy > 0)
            for (size_t band = 0; band < bandEnergy[i].size(); ++band)
                f.timeline[i].bands[band] = static_cast<uint8_t>(std::lround(255 * std::sqrt(bandEnergy[i][band] / peakBandEnergy)));
    }
    normalise(f.chroma);
    for (auto& w : f.windows) normalise(w);
    const auto dominant = std::max_element(fundamentals.begin(), fundamentals.end());
    if (active > 0 && active * 3 >= spectra && *dominant >= .62f * active)
        f.dominantMidi = static_cast<int>(dominant - fundamentals.begin());
    if (active > 0 && active * 3 >= spectra) f.key = harmonicKey(f, bass, active);
    return f;
}

Key estimateKey(const Features& f) { return harmonicKey(f, {}, 0); }

namespace {
Key harmonicKey(const Features& f, const std::array<float, 12>& bass, int active) {
    const auto strongest = *std::max_element(f.chroma.begin(), f.chroma.end());
    if (strongest < .14f) return {};
    const auto distinct = std::count_if(f.chroma.begin(), f.chroma.end(), [](float x) { return x > .052f; });
    if (distinct < 3) {
        if (strongest < .44f) return {};
        const auto root = f.dominantMidi >= 0 ? pitchClass(f.dominantMidi) :
            static_cast<int>(std::max_element(f.chroma.begin(), f.chroma.end()) - f.chroma.begin());
        return {root, false, .34f, false};
    }
    float best = -2, second = -2;
    int key = -1;
    bool keyMinor = false;
    std::array<float, 12> cadence{};
    for (const int w : {0, 1, chromaWindows - 2, chromaWindows - 1})
        for (int i = 0; i < 12; ++i) cadence[i] += f.windows[w][i];
    normalise(cadence);
    for (int root = 0; root < 12; ++root) for (const bool minor : {false, true}) {
        const auto& model = minor ? minorProfile : majorProfile;
        const auto third = pitchClass(root + (minor ? 3 : 4));
        const auto otherThird = pitchClass(root + (minor ? 4 : 3));
        const auto fifth = pitchClass(root + 7);
        const auto anchors = 1.2f * cadence[root] + .82f * cadence[third] + .26f * cadence[fifth] - .65f * cadence[otherThird];
        const auto weight = profileScore(f.chroma, model, root) + .21f * bass[root] / std::max(1, active)
            + .26f * (f.chroma[root] + f.chroma[third] + .5f * f.chroma[fifth]) + .42f * anchors;
        if (weight > best) { second = best; best = weight; key = root; keyMinor = minor; }
        else second = std::max(second, weight);
    }
    if (best < .46f) return {};
    return {key, keyMinor, std::clamp((best - second) * 3.8f + .27f, .27f, .93f)};
}
}

std::vector<float> monoAtAnalysisRate(juce::AudioFormatReader& reader, double maxSeconds) {
    const auto limit = std::min<juce::int64>(reader.lengthInSamples,
        static_cast<juce::int64>(reader.sampleRate * maxSeconds));
    if (limit < 1 || reader.sampleRate < 1000 || reader.sampleRate > 768000) return {};
    const auto channels = juce::jlimit(1, 2, static_cast<int>(reader.numChannels));
    juce::AudioBuffer<float> block(channels, 8192);
    std::vector<float> output;
    output.reserve(static_cast<size_t>(limit * analysisRate / reader.sampleRate + 1));
    double phase = 0, sum = 0;
    int count = 0;
    for (juce::int64 offset = 0; offset < limit; offset += block.getNumSamples()) {
        const auto n = static_cast<int>(std::min<juce::int64>(block.getNumSamples(), limit - offset));
        if (!reader.read(&block, 0, n, offset, true, channels == 2)) return {};
        for (int i = 0; i < n; ++i) {
            const auto input = channels == 2 ? .5f * (block.getSample(0, i) + block.getSample(1, i)) : block.getSample(0, i);
            sum += std::isfinite(input) ? std::clamp(input, -4.f, 4.f) : 0;
            ++count;
            phase += analysisRate;
            if (phase >= reader.sampleRate) {
                const auto x = static_cast<float>(sum / count);
                do { output.push_back(x); phase -= reader.sampleRate; } while (phase >= reader.sampleRate);
                sum = 0;
                count = 0;
            }
        }
    }
    return output;
}

std::array<float, wavePoints> thumbnail(juce::AudioFormatReader& reader) {
    std::array<float, wavePoints> values{};
    juce::AudioBuffer<float> snippet(2, 384);
    for (int i = 0; i < wavePoints; ++i) {
        const auto start = (reader.lengthInSamples * i) / wavePoints;
        const auto n = static_cast<int>(std::min<juce::int64>(384, (reader.lengthInSamples - start) / 2 + 1));
        if (!reader.read(&snippet, 0, n, start, true, true)) continue;
        values[i] = std::max(snippet.getMagnitude(0, 0, n), snippet.getMagnitude(1, 0, n));
    }
    auto peak = std::max(.006f, *std::max_element(values.begin(), values.end()));
    for (auto& x : values) x = std::isfinite(x) ? std::clamp(x / peak, 0.f, 1.f) : 0;
    return values;
}

juce::String pitchName(int note) {
    using juce::String;
    static const juce::StringArray names { "C", String::fromUTF8("C♯"), "D", String::fromUTF8("E♭"), "E", "F",
        String::fromUTF8("F♯"), "G", String::fromUTF8("A♭"), "A", String::fromUTF8("B♭"), "B" };
    return note >= 0 ? names[pitchClass(note)] : juce::String{};
}
juce::String keyName(Key key, bool english) {
    if (!key.valid()) return juce::String::fromUTF8(english ? "Key unclear" : "Тональность неясна");
    if (!key.modeKnown) return pitchName(key.root);
    return pitchName(key.root) + juce::String::fromUTF8(english ? (key.minor ? " minor" : " major") : (key.minor ? " минор" : " мажор"));
}
double bpmInName(const juce::String& name) {
    static const std::regex expr(R"((?:^|[-_\s(\[])(?:(\d{2,3}(?:\.\d+)?)\s*bpm|bpm[-_\s:]*(\d{2,3}(?:\.\d+)?))(?=$|[-_\s).\]]))", std::regex::icase);
    const auto text = name.toStdString();
    std::smatch m;
    if (!std::regex_search(text, m, expr)) return 0;
    const auto value = std::stod(m[m[1].matched ? 1 : 2].str());
    return value >= 30 && value <= 300 ? value : 0;
}
namespace {
std::string normalisedNoteName(const juce::String& name) {
    const auto suffix = name.fromLastOccurrenceOf(".", false, false).toLowerCase();
    const auto base = juce::StringArray{"wav", "wave", "aif", "aiff", "flac", "ogg", "mp3", "mid", "midi"}.contains(suffix)
        ? name.upToLastOccurrenceOf(".", false, false) : name;
    return base.replace(juce::String::fromUTF8("♯"), "#").replace(juce::String::fromUTF8("♭"), "b").toStdString();
}

int namedPitch(const std::ssub_match& note, const std::ssub_match& accidental, const juce::String& spelled = {}) {
    constexpr std::array<int, 7> roots{ 9, 11, 0, 2, 4, 5, 7 };
    const auto index = std::toupper(note.str()[0]) - 'A';
    const bool sharp = accidental.str() == "#" || spelled == "sharp";
    const bool flat = !sharp && (accidental.matched && accidental.length() > 0 || spelled == "flat");
    return pitchClass(roots[index] + (sharp ? 1 : flat ? -1 : 0));
}

Key explicitKeyInName(const std::string& text) {
    static const std::regex explicitKey(
        R"((?:^|[_ -])([A-G])([#b]?)(?:[_ -]+(sharp|flat))?[_ -]*(major|minor|maj|min|m)(?:$|[_ -]))", std::regex::icase);
    std::smatch m;
    if (std::regex_search(text, m, explicitKey)) {
        const auto mode = juce::String(m[4].str()).toLowerCase();
        return {namedPitch(m[1], m[2], juce::String(m[3].str()).toLowerCase()), mode == "m" || mode.startsWith("min"), .82f};
    }
    return {};
}

int midiInName(const std::string& text) {
    static const std::regex noteWithOctave(R"((?:^|[_ -])([A-G])([#b]?)(-?[0-8])(?:$|[_ -]))", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(text, m, noteWithOctave)) return -1;
    return std::clamp((std::stoi(m[3].str()) + 1) * 12 + namedPitch(m[1], m[2]), 0, 127);
}
}

Key keyInName(const juce::String& name, int* midi) {
    static const std::regex afterTempo(R"(bpm[_ -]+([A-G])([#b]?)(?:$|[_ -]))", std::regex::icase);
    const auto text = normalisedNoteName(name);
    if (const auto key = explicitKeyInName(text); key.valid()) return key;
    std::smatch m;
    if (std::regex_search(text, m, afterTempo)) return {namedPitch(m[1], m[2]), false, .82f, false};
    if (midi) *midi = midiInName(text);
    return {};
}

SampleNameMetadata metadataInSampleName(const juce::String& name) {
    static const std::regex pitchBeforeTempo(
        R"((?:^|[_ -])([A-G])([#b]?)(?:[_ -]*(?:major|minor|maj|min|m))?[_ -]+(\d{2,3}(?:\.\d+)?)(?:\s*bpm)?(?:$|[_ -]))", std::regex::icase);
    static const std::regex pitchAfterTempo(
        R"((?:^|[_ -])(\d{2,3}(?:\.\d+)?)(?:\s*bpm)?[_ -]+([A-G])([#b]?)(?:[_ -]*(?:major|minor|maj|min|m))?(?:$|[_ -]))", std::regex::icase);
    static const std::regex finalPitch(R"((?:\s-\s+([A-G])([#b]?)|(?:^|[_ -])([A-G])([#b]))\s*$)");
    const auto text = normalisedNoteName(name);
    SampleNameMetadata result;
    result.bpm = bpmInName(name);
    result.key = explicitKeyInName(text);
    if (!result.key.valid()) result.rootMidi = midiInName(text);

    auto applyPair = [&](const std::smatch& pair, int tempo, int note, int accidental) {
        const auto bpm = std::stod(pair[tempo].str());
        if (bpm < 30 || bpm > 300) return false;
        if (result.bpm <= 0) {
            result.bpm = bpm;
            result.usesPositionalMetadata = true;
        }
        if (!result.key.valid() && result.rootMidi < 0) {
            result.key = {namedPitch(pair[note], pair[accidental]), false, .82f, false};
            result.usesPositionalMetadata = true;
        }
        return true;
    };
    std::smatch m;
    const auto found = std::regex_search(text, m, pitchBeforeTempo) && applyPair(m, 3, 1, 2);
    if (!found && std::regex_search(text, m, pitchAfterTempo)) applyPair(m, 1, 2, 3);
    if (!result.key.valid() && result.rootMidi < 0 && std::regex_search(text, m, finalPitch)) {
        const auto note = m[1].matched ? 1 : 3;
        result.key = {namedPitch(m[note], m[note + 1]), false, .82f, false};
        result.usesPositionalMetadata = true;
    }
    return result;
}

juce::var encodeFeatures(const Features& f) {
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty("wave", arrayValue(f.wave));
    object->setProperty("chroma", arrayValue(f.chroma));
    object->setProperty("rhythm", arrayValue(f.rhythm));
    object->setProperty("tone", arrayValue(f.tone));
    juce::Array<juce::var> windows;
    for (const auto& w : f.windows) windows.add(arrayValue(w));
    object->setProperty("windows", windows);
    if (!f.timeline.empty()) {
        static_assert(sizeof(MatchFrame) == 16);
        object->setProperty("timeline", juce::Base64::toBase64(f.timeline.data(), f.timeline.size() * sizeof(MatchFrame)));
    }
    object->setProperty("key", f.key.root);
    object->setProperty("minor", f.key.minor);
    object->setProperty("modeKnown", f.key.modeKnown);
    object->setProperty("certainty", f.key.certainty);
    object->setProperty("dominantMidi", f.dominantMidi);
    object->setProperty("bpm", f.bpm);
    object->setProperty("bpmConfidence", f.tempoConfidence);
    object->setProperty("beats", f.beats);
    if (f.timelineBeat != 0.) object->setProperty("timelineBeat", f.timelineBeat);
    if (f.meter.valid()) object->setProperty("meter", f.meter.label());
    object->setProperty("density", f.density);
    object->setProperty("rms", f.rms);
    return juce::var(object.release());
}
Features decodeFeatures(const juce::var& v) {
    Features f;
    if (!v.isObject()) return f;
    f.key = {static_cast<int>(v.getProperty("key", -1)), static_cast<bool>(v.getProperty("minor", false)),
        static_cast<float>(static_cast<double>(v.getProperty("certainty", 0.0))),
        static_cast<bool>(v.getProperty("modeKnown", true))};
    f.dominantMidi = std::clamp(static_cast<int>(v.getProperty("dominantMidi", -1)), -1, 127);
    f.bpm = static_cast<double>(v.getProperty("bpm", 0.0));
    f.beats = static_cast<double>(v.getProperty("beats", 0.0));
    f.timelineBeat = static_cast<double>(v.getProperty("timelineBeat", 0.0));
    f.meter = meterFromLabel(v["meter"].toString());
    f.density = static_cast<float>(static_cast<double>(v.getProperty("density", 0.0)));
    f.rms = static_cast<float>(static_cast<double>(v.getProperty("rms", 0.0)));
    f.tempoConfidence = static_cast<float>(static_cast<double>(v.getProperty("bpmConfidence", 0.0)));
    readArray(v["wave"], f.wave); readArray(v["chroma"], f.chroma);
    readArray(v["rhythm"], f.rhythm); readArray(v["tone"], f.tone);
    const auto windows = v["windows"];
    if (const auto* a = windows.getArray())
        for (int w = 0; w < std::min(a->size(), chromaWindows); ++w) readArray((*a)[w], f.windows[w]);
    const auto timeline = v["timeline"].toString();
    constexpr int maxFrames = 60 * matchFramesPerSecond;
    if (timeline.isNotEmpty() && timeline.length() <= (maxFrames * sizeof(MatchFrame) + 2) / 3 * 4) {
        juce::MemoryOutputStream bytes;
        if (juce::Base64::convertFromBase64(bytes, timeline) && bytes.getDataSize() % sizeof(MatchFrame) == 0) {
            f.timeline.resize(bytes.getDataSize() / sizeof(MatchFrame));
            if (!f.timeline.empty()) std::memcpy(f.timeline.data(), bytes.getData(), bytes.getDataSize());
        }
    }
    return f;
}

juce::String guessCategory(const juce::String& name) {
    using juce::String;
    const auto text = name.toLowerCase();
    const auto tags = juce::StringArray::fromTokens(text, " \t_-/\\.,()[]+", "");
    const auto hasWord = [&](std::initializer_list<const char*> terms) {
        return std::any_of(terms.begin(), terms.end(), [&](const char* word) { return tags.contains(String::fromUTF8(word)); });
    };
    const auto hasStem = [&](std::initializer_list<const char*> terms) {
        return std::any_of(terms.begin(), terms.end(), [&](const char* word) { return text.contains(String::fromUTF8(word)); });
    };
    if (hasWord({"fx", "sfx", "impact", "impacts", "riser", "risers", "transition", "transitions", "sweep", "sweeps"}) ||
        hasStem({"эффект"})) return "fx";
    if (hasWord({"kick", "kicks", "snare", "snares", "clap", "claps", "drum", "drums", "tom", "toms", "hat",
        "hats", "hihat", "hihats", "perc", "percussion", "cymbal", "cymbals"}) ||
        hasStem({"удар", "барабан", "бочка", "бочки", "хэт"})) return "drums";
    if (hasWord({"bass", "basses", "sub", "subbass", "808"}) || hasStem({"бас"})) return "bass";
    if (hasWord({"texture", "textures", "drone", "drones", "ambience", "ambiences", "atmo"}) ||
        hasStem({"текстур", "атмосфер"})) return "texture";
    return "melody";
}

juce::String drumRole(const Sample& sample) {
    if (sample.category != "drums") return {};
    if (sample.loop()) return "groove";
    const auto text = (sample.name + " " + sample.tags).toLowerCase();
    const auto has = [&](std::initializer_list<const char*> terms) {
        return std::any_of(terms.begin(), terms.end(), [&](const char* term) {
            return text.contains(juce::String::fromUTF8(term));
        });
    };
    if (has({"kick", "бочк", "кик"})) return "kick";
    if (has({"snare", "rimshot", "снейр", "малый барабан"})) return "snare";
    if (has({"clap", "клэп", "хлоп"})) return "clap";
    if (has({"hi hat", "hi-hat", "hihat", "hat", "хэт", "хет"})) return "hat";
    return "perc";
}

bool matchesInstrument(const Sample& s, const juce::String& instrument) {
    if (instrument.isEmpty()) return true;
    if (instrument == "drums" || instrument == "bass" || instrument == "fx" || instrument == "melody" || instrument == "texture")
        return s.category == instrument;
    if (instrument == "percussion") return drumRole(s) == "perc";
    const auto text = (s.name + " " + s.tags).toLowerCase();
    const auto words = juce::StringArray::fromTokens(text, " \t_-/.,()", "");
    const auto has = [&](std::initializer_list<const char*> names) {
        return std::any_of(names.begin(), names.end(), [&](const char* name) { return words.contains(juce::String::fromUTF8(name)); });
    };
    if (instrument == "keys") return has({"piano", "steinway", "keys", "rhodes", "organ", "clav", "harpsichord",
        "wurlitzer", "keyboard", "пианино", "клавиши", "фортепиано"});
    if (instrument == "guitars") return has({"guitar", "guitars", "gtr", "ukulele", "guitarra", "гитара", "гитары"}) && s.category != "fx";
    if (instrument == "strings") return has({"strings", "orchestral", "violin", "viola", "cello", "contrabass", "fiddle",
        "harp", "струнные", "скрипка", "виолончель"});
    if (instrument == "synths") return (s.category == "melody" || s.category == "bass" || s.category == "texture") &&
        has({"synth", "synths", "synthesizer", "organ", "arp", "pluck", "acid", "синтезатор", "синт"});
    if (instrument == "vocals") return has({"vocals", "vocal", "voice", "choir", "spoken", "adlib", "chant", "a cappella",
        "вокал", "голос", "хор"});
    if (instrument == "mallets") return has({"mallet", "mallets", "kalimba", "marimba", "glockenspiel", "vibraphone",
        "xylophone", "bell", "bells", "калимба", "маримба", "колокольчик"});
    return false;
}

std::span<const GenreDefinition> genreDefinitions() {
    static const GenreDefinition catalog[] {
        {"Hip Hop", "Hip Hop & R&B", "", {"hip hop", "hiphop", "boom bap", "boombap", "хип хоп", "рэп", "rap"}},
        {"Boom Bap", "Hip Hop & R&B", "Hip Hop", {"boom bap", "boombap"}},
        {"Trap", "Hip Hop & R&B", "", {"trap", "трэп", "трап"}},
        {"Drill", "Hip Hop & R&B", "", {"drill", "uk drill", "дрилл"}},
        {"Phonk", "Hip Hop & R&B", "", {"phonk", "фонк"}},
        {"R&B", "Hip Hop & R&B", "", {"rnb", "r b", "r and b", "rhythm and blues", "neo soul"}},
        {"Neo Soul", "Hip Hop & R&B", "R&B", {"neo soul", "neosoul"}},
        {"Lo-Fi", "Hip Hop & R&B", "", {"lofi", "lo fi", "лофай", "ло фай"}},
        {"Drum & Bass", "Bass & Breaks", "", {"drum and bass", "drum bass", "dnb", "d n b", "drum n bass", "днб", "драм энд бейс"}},
        {"Liquid Drum & Bass", "Bass & Breaks", "Drum & Bass", {"liquid dnb", "liquid drum and bass", "liquid funk"}},
        {"Neurofunk", "Bass & Breaks", "Drum & Bass", {"neurofunk", "neuro funk"}},
        {"Jump Up", "Bass & Breaks", "Drum & Bass", {"jump up dnb", "jump up drum and bass", "jumpup"}},
        {"Jungle", "Bass & Breaks", "", {"jungle", "ragga jungle", "джангл"}},
        {"Breakbeat", "Bass & Breaks", "", {"breakbeat", "breaks", "брейкбит"}},
        {"Bass Music", "Bass & Breaks", "", {"bass music", "uk bass", "future bass", "tearout", "riddim"}},
        {"Future Bass", "Bass & Breaks", "Bass Music", {"future bass"}},
        {"Dubstep", "Bass & Breaks", "", {"dubstep", "дабстеп", "riddim", "tearout"}},
        {"Riddim", "Bass & Breaks", "Dubstep", {"riddim", "riddim dubstep"}},
        {"House", "House & Garage", "", {"house", "хаус"}},
        {"Deep House", "House & Garage", "House", {"deep house", "deephouse"}},
        {"Tech House", "House & Garage", "House", {"tech house", "techhouse"}},
        {"Progressive House", "House & Garage", "House", {"progressive house", "prog house"}},
        {"Afro House", "House & Garage", "House", {"afro house", "afrohouse"}},
        {"UK Garage", "House & Garage", "", {"ukg", "uk garage", "speed garage", "2 step", "2step", "геридж"}},
        {"Speed Garage", "House & Garage", "UK Garage", {"speed garage"}},
        {"Techno", "Techno & Trance", "", {"techno", "техно"}},
        {"Melodic Techno", "Techno & Trance", "Techno", {"melodic techno"}},
        {"Hard Techno", "Techno & Trance", "Techno", {"hard techno", "industrial techno", "hardtechno"}},
        {"Trance", "Techno & Trance", "", {"trance", "транс"}},
        {"Psytrance", "Techno & Trance", "Trance", {"psytrance", "psy trance"}},
        {"EDM", "Techno & Trance", "", {"edm", "electro dance", "big room", "festival"}},
        {"Hardstyle", "Techno & Trance", "", {"hardstyle", "rawstyle", "hardcore techno"}},
        {"Pop", "Pop & Global", "", {"pop", "поп"}},
        {"Synthpop", "Pop & Global", "Pop", {"synthpop", "synth pop"}},
        {"Hyperpop", "Pop & Global", "Pop", {"hyperpop", "hyper pop"}},
        {"Reggaeton", "Pop & Global", "", {"reggaeton", "reggaetón", "dembow"}},
        {"Afrobeats", "Pop & Global", "", {"afrobeats", "afro beats", "afrobeat"}},
        {"Dancehall", "Pop & Global", "", {"dancehall", "dance hall"}},
        {"Soul", "Acoustic & Live", "", {"soul", "соул"}},
        {"Funk", "Acoustic & Live", "", {"funk", "фанк"}},
        {"Disco", "Acoustic & Live", "", {"disco", "nu disco", "диско"}},
        {"Jazz", "Acoustic & Live", "", {"jazz", "джаз"}},
        {"Rock", "Acoustic & Live", "", {"rock", "рок"}},
        {"Indie Rock", "Acoustic & Live", "Rock", {"indie rock", "indie-rock"}},
        {"Metal", "Acoustic & Live", "Rock", {"heavy metal", "death metal", "thrash metal", "metalcore"}},
        {"Blues", "Acoustic & Live", "", {"blues", "блюз"}},
        {"Ambient", "Ambient & Cinematic", "", {"ambient", "эмбиент", "drone music"}},
        {"Downtempo", "Ambient & Cinematic", "", {"downtempo", "down tempo", "chillout", "trip hop"}},
        {"Cinematic", "Ambient & Cinematic", "", {"cinematic", "orchestral", "soundtrack", "саундтрек"}}
    };
    return catalog;
}

GenreTags genresFor(const Sample& s) {
    using juce::String;
    GenreTags result;
    // Producer Space vocal titles often quote a lyric. Use the published pack metadata for genre.
    const auto name = s.source == "Open Catalog" && s.author == "Producer Space" ? String{} : s.name;
    const auto text = (name + " " + s.tags + " " + s.folderTags).toLowerCase()
        .replaceCharacters("_-/\\.,&+()[]", "            ");
    const auto words = juce::StringArray::fromTokens(text, " \t", "").joinIntoString(" ");
    const auto padded = " " + words + " ";
    const auto has = [&](std::initializer_list<const char*> aliases) {
        return std::any_of(aliases.begin(), aliases.end(), [&](const char* alias) {
            return padded.contains(" " + String::fromUTF8(alias) + " ");
        });
    };
    const bool fieldRecording = has({"field recording", "fieldrecording", "foley", "nature"});
    static const juce::StringArray ambiguous{"House", "Rock", "Drill", "Trap", "Pop", "Jungle"};
    for (const auto& genre : genreDefinitions()) {
        if (fieldRecording && ambiguous.contains(genre.label)) continue;
        if (has(genre.aliases)) result.labels.add(genre.label);
    }
    if (!result.labels.isEmpty()) {
        for (const auto& genre : genreDefinitions())
            if (*genre.parent && result.labels.contains(genre.label)) result.labels.removeString(genre.parent);
        if (result.labels.contains("Neo Soul")) result.labels.removeString("Soul");
        if (result.labels.contains("Riddim")) result.labels.removeString("Bass Music");
        return result;
    }

    const auto bpm = [&] {
        if (s.loop() && s.duration > 1.) {
            const auto suffix = s.name.fromLastOccurrenceOf("_", false, false);
            if (suffix.length() >= 2 && suffix.length() <= 3 && suffix.containsOnly("0123456789")) {
                const auto tempo = suffix.getIntValue();
                const auto bars = s.duration * tempo / 240.;
                if (tempo >= 65 && tempo <= 210 && bars >= .98 && std::abs(bars - std::round(bars)) <= .025) return double(tempo);
            }
        }
        return s.bpmOrigin == "grid" ? 0. : s.features.bpm;
    }();
    const auto beats = std::max(s.features.beats, s.duration * bpm / 60.);
    if (s.loop() && bpm > 0 && beats >= 4) {
        const auto attacksPerBeat = s.features.density * 60 / bpm;
        const auto& rhythm = s.features.rhythm;
        const auto onBeat = rhythm[0] + rhythm[4] + rhythm[8] + rhythm[12];
        const auto offbeatEighths = rhythm[2] + rhythm[6] + rhythm[10] + rhythm[14];
        const bool drums = s.category == "drums";
        const bool bass = s.category == "bass";
        const bool pitched = bass || s.category == "melody";
        const bool labeledTempo = s.bpmOrigin == "filename" || s.bpmOrigin == "manifest" || bpm != s.features.bpm;
        const auto& tone = s.features.tone;
        if (bpm >= 162 && bpm <= 186 &&
            ((drums && attacksPerBeat >= 1.05 && onBeat < .72) ||
             (pitched && labeledTempo && beats >= 8 && (bass || has({"drop", "reese", "neuro"}) ||
                (attacksPerBeat >= .45 && onBeat < .74 && tone[1] >= .25f && tone[1] <= .72f)))))
            result.labels.add("Drum & Bass");
        else if (drums && bpm >= 72 && bpm <= 105 && attacksPerBeat >= 1.4 && onBeat < .65)
            result.labels.add("Hip Hop");
        else if (drums && bpm >= 125 && bpm < 162 && attacksPerBeat >= .65 && attacksPerBeat <= 1.65 && onBeat < .57)
            result.labels.add("Trap");
        else if (drums && bpm >= 115 && bpm <= 133 && onBeat >= .64 && (offbeatEighths >= .10 || bpm < 127))
            result.labels.add("House");
        else if (drums && bpm >= 127 && bpm <= 151 && onBeat >= .68)
            result.labels.add("Techno");
        else if (bass && bpm >= 130 && bpm <= 157 && attacksPerBeat >= 1.15 && onBeat < .60)
            result.labels.add("Bass Music");
        else if (pitched && bpm >= 70 && bpm <= 101 && attacksPerBeat >= .40 && tone[0] < .32f && tone[1] < .32f &&
                 s.features.key.valid() && (offbeatEighths >= .21 || onBeat < .57))
            result.labels.add("Lo-Fi");
        else if (drums && bpm >= 124 && bpm <= 145 && attacksPerBeat >= 1.8 && onBeat < .48 && offbeatEighths >= .21)
            result.labels.add("UK Garage");
        else if (drums && bpm >= 95 && bpm <= 150 && attacksPerBeat >= 1.8 && onBeat < .44 && offbeatEighths >= .15)
            result.labels.add("Breakbeat");
    }
    result.inferred = !result.labels.isEmpty();
    return result;
}

namespace {
juce::String genrePack(const Sample& sample) {
    using juce::String;
    if (sample.source == "Freesound" && sample.group.startsWith("freesound-pack:")) return sample.group;
    if (sample.source == "Open Catalog" && sample.author.isNotEmpty() && sample.group.isNotEmpty())
        return "open:" + sample.author + "|" + sample.group;
    if (sample.source != "Imported" || sample.catalogRoot.isEmpty()) return {};
    static const std::regex prefix(R"(^([A-Za-z][A-Za-z0-9]{2,23}_[A-Za-z][A-Za-z0-9]*[0-9][A-Za-z0-9]*)_)");
    const auto name = sample.name.toStdString();
    std::smatch match;
    if (std::regex_search(name, match, prefix))
        return sample.catalogRoot + "|" + String(match[1].str()).toLowerCase();
    const auto folder = sample.group.toLowerCase();
    if (folder.containsWholeWord("pack") || folder.containsWholeWord("collection") || folder.containsWholeWord("volume"))
        return sample.catalogRoot + "|" + folder;
    return {};
}
}

std::vector<GenreTags> classifyGenres(std::span<const Sample> samples) {
    struct Evidence {
        int samples = 0;
        std::map<juce::String, int> votes;
    };
    std::map<juce::String, Evidence> packs;
    std::vector<GenreTags> result;
    std::vector<juce::String> keys;
    result.reserve(samples.size());
    keys.reserve(samples.size());
    for (const auto& sample : samples) {
        auto tags = genresFor(sample);
        keys.push_back(genrePack(sample));
        if (keys.back().isNotEmpty() && tags.labels.size() == 1) {
            auto& pack = packs[keys.back()];
            ++pack.samples;
            pack.votes[tags.labels[0]] += tags.inferred ? 1 : 3;
        }
        result.push_back(std::move(tags));
    }
    for (std::size_t i = 0; i < samples.size(); ++i) {
        auto& current = result[i];
        if (!current.labels.isEmpty()) continue;
        const auto it = packs.find(keys[i]);
        if (it == packs.end() || it->second.samples < 4) continue;
        const auto& votes = it->second.votes;
        const auto best = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        const auto total = std::accumulate(votes.begin(), votes.end(), 0, [](int count, const auto& vote) { return count + vote.second; });
        if (best->second >= 5 && best->second >= .76 * total) {
            current.labels.add(best->first);
            current.inferred = current.fromPack = true;
        }
    }
    return result;
}

bool Fit::operator==(const Fit& other) const {
    return std::abs(tempoRatio - other.tempoRatio) < 1.e-7 && std::abs(projectBeats - other.projectBeats) < 1.e-7 &&
        std::abs(targetBpm - other.targetBpm) < 1.e-6 && std::abs(phaseAnchor - other.phaseAnchor) < 1.e-6 && semitones == other.semitones &&
        tempoApplied == other.tempoApplied && keyApplied == other.keyApplied && excessive == other.excessive && meter == other.meter;
}

Key keyForFit(const Sample& sample) {
    auto tagged = sample.features.key;
    if (!tagged.valid() && sample.rootMidi < 0 && sample.category != "drums") {
        tagged = estimateKey(sample.features);
        if (!tagged.valid() || (tagged.certainty < .42f && sample.features.dominantMidi >= 0))
            return sample.features.dominantMidi >= 0
                ? Key{pitchClass(sample.features.dominantMidi), false, .55f, false} : Key{};
        if (tagged.certainty < .42f) return {};
    }
    if (sample.keyOrigin == "audio" && tagged.certainty < .40f) tagged.modeKnown = false;
    if (!tagged.valid() || tagged.modeKnown || !sample.loop()) return tagged;

    // A filename note can mark the first note of a phrase. Require clear tonal evidence to use a scale.
    const auto& chroma = sample.features.chroma;
    const auto detected = estimateKey(sample.features);
    if (!detected.valid() || detected.certainty < .59f) return tagged;
    if (sample.keyOrigin == "filename" && detected.root != tagged.root) {
        // A filename can identify the tonic more reliably than an isolated phrase emphasizing another chord.
        const auto minorThird = chroma[pitchClass(tagged.root + 3)];
        const auto majorThird = chroma[pitchClass(tagged.root + 4)];
        if (chroma[tagged.root] >= .11f && std::max(minorThird, majorThird) >= .12f &&
            std::abs(minorThird - majorThird) >= .075f)
            return {tagged.root, minorThird > majorThird, .65f};
        return tagged;
    }
    const auto third = chroma[pitchClass(detected.root + (detected.minor ? 3 : 4))];
    const auto oppositeThird = chroma[pitchClass(detected.root + (detected.minor ? 4 : 3))];
    if (chroma[detected.root] < .11f || third < .08f || third - oppositeThird < .04f) return tagged;
    return detected;
}

namespace {
Fit fitWithKey(const Sample& s, const Project& p, bool tempo, bool pitch, Key sourceKey) {
    Fit fit;
    fit.meter = s.features.meter.valid() ? s.features.meter : p.features.meter;
    if (tempo && (s.loop() || s.bpmOrigin != "grid") && p.bpm > 0 && s.features.bpm > 0) {
        if (!fit.meter.valid() && std::abs(p.barBeats - 4.) < .01) fit.meter = {4,4};
        auto sourceBeats = s.features.beats > 0 ? s.features.beats : s.duration * s.features.bpm / 60.;
        const auto barLength = fit.meter.valid() ? fit.meter.quarterNotes() : std::max(.5, p.barBeats);
        const auto rounded = std::round(sourceBeats / barLength) * barLength;
        if (s.loop() && rounded > 0 && std::abs(sourceBeats - rounded) <= std::min(.32, .075 + .014 * rounded))
            sourceBeats = rounded;
        double quality = 100;
        auto gridDistance = [&](double beats) {
            if (beats <= 0) return 1.0;
            const auto bars = beats / barLength;
            if (bars < .95) return 1.0;
            return std::abs(bars - std::round(bars)) + (bars > 8.02 ? .18 : 0.);
        };
        for (const auto subdivision : {1., .5, 2.}) {
            const auto beatCount = sourceBeats * subdivision;
            const auto estimatedTempo = s.bpmOrigin == "audio" || s.bpmOrigin == "grid";
            if (subdivision != 1 && (!estimatedTempo || s.features.meter.valid() || sourceBeats < barLength - .1 || gridDistance(beatCount) > .08 ||
                s.features.density * 60 / s.features.bpm * subdivision > 9.0)) continue;
            const auto ratio = p.bpm / (s.features.bpm * subdivision);
            const auto distance = std::abs(std::log2(ratio)) + (subdivision == 1 ? 0. : .095) + .2 * gridDistance(beatCount);
            if (distance < quality) {
                quality = distance;
                fit.tempoRatio = ratio;
                fit.projectBeats = beatCount;
            }
        }
        fit.targetBpm = p.bpm;
        if (quality == 100 || fit.tempoRatio < .25 || fit.tempoRatio > 4.0) {
            fit.excessive = true; fit.tempoRatio = 1; fit.projectBeats = 0;
        } else {
            fit.tempoApplied = true;
            fit.excessive = fit.tempoRatio < .70 || fit.tempoRatio > 1.42;
        }
    }
    if (pitch && p.key.valid() && s.category != "drums") {
        if (sourceKey.valid()) {
            fit.semitones = signedInterval(p.key.root - sourceKey.root);
        } else if (s.rootMidi >= 0) fit.semitones = signedInterval(p.key.root - s.rootMidi);
        fit.excessive = fit.excessive || std::abs(fit.semitones) > 4;
        fit.keyApplied = fit.semitones != 0;
    }
    return fit;
}
}

Fit fitFor(const Sample& s, const Project& p, bool tempo, bool pitch) {
    const auto sourceKey = pitch && p.key.valid() ? keyForFit(s) : Key{};
    return fitWithKey(s, p, tempo, pitch, sourceKey);
}

int directProjectMatch(const Sample& sample, const Project& project) {
    const auto key = keyForFit(sample);
    const bool sameKey = key.valid() && key.modeKnown && project.key.valid() && project.key.modeKnown &&
        key.root == project.key.root && key.minor == project.key.minor &&
        (sample.keyOrigin != "audio" || key.certainty >= .55f);
    const bool sameBpm = sample.loop() && project.bpm > 0 && sample.features.bpm > 0 &&
        sample.bpmOrigin != "grid" && (sample.bpmOrigin != "audio" || sample.features.tempoConfidence >= .5f) &&
        std::abs(sample.features.bpm - project.bpm) <= 1.;
    if (sameBpm && (sample.category == "drums" || !project.key.valid())) return 2;
    if (sample.category == "drums") return 0;
    if (sameBpm && sameKey) return 3;
    if (!sample.loop() && sameKey) return 1;
    return 0;
}

namespace {
ProjectPlacement placementWithKey(const Sample& sample, const Project& project, const Fit& fit, Key sourceKey) {
    ProjectPlacement placement;
    if (project.bpm > 0 && sample.features.bpm > 0 && sample.bpmOrigin != "grid" &&
        (sample.bpmOrigin != "audio" || sample.features.tempoConfidence >= .4f))
        placement.bpmDistance = std::abs(sample.features.bpm - project.bpm);
    if (!project.key.valid() || sample.category == "drums") return placement;
    if (!sourceKey.valid() && sample.rootMidi < 0) {
        if ((sample.category != "fx" && sample.category != "texture") || matchesInstrument(sample, "vocals"))
            placement.keyMatch = ProjectPlacement::unknown;
        return placement;
    }
    auto key = sourceKey;
    if (key.valid()) key.root = pitchClass(key.root + fit.semitones);
    else {
        const auto note = std::clamp(sample.rootMidi + fit.semitones, 0, 127);
        placement.midi = note;
        key = {pitchClass(note), false, 1.f, false};
    }
    placement.fittedKey = key;
    const bool noteOnly = !sample.loop() && !key.modeKnown;
    const bool sameMode = !project.key.modeKnown || noteOnly || (key.modeKnown && key.minor == project.key.minor);
    if (key.root != project.key.root || !sameMode) placement.keyMatch = ProjectPlacement::different;
    else placement.keyMatch = fit.semitones == 0 ? ProjectPlacement::exact : ProjectPlacement::fitted;
    return placement;
}
}

ProjectPlacement projectPlacement(const Sample& sample, const Project& project, const Fit& fit) {
    return placementWithKey(sample, project, fit, project.key.valid() ? keyForFit(sample) : Key{});
}

bool hasProjectAudio(const Project& p) {
    return p.features.rms >= .00008f && (p.features.beats >= 2. ||
        std::count_if(p.features.windows.begin(), p.features.windows.end(), [](const auto& chord) {
            return *std::max_element(chord.begin(), chord.end()) >= .16f;
        }) >= 3);
}

namespace {
float chordAgreement(const std::array<float, 12>& sample, const std::array<float, 12>& project, int shift) {
    float result = 0;
    const auto peak = *std::max_element(project.begin(), project.end());
    for (int note = 0; note < 12; ++note) {
        const auto pitch = pitchClass(note + shift);
        const auto weight = [&](int interval) { return project[pitchClass(pitch + interval)] / peak; };
        const auto consonance = std::max({weight(0), .76f * weight(7), .68f * weight(5),
            .63f * std::max({weight(3), weight(4), weight(8), weight(9)})});
        const auto clash = std::max({weight(-1), weight(1), .65f * weight(6)});
        result += sample[note] * std::clamp(.24f + .70f * consonance - .49f * clash * (1 - weight(0)), 0.f, 1.f);
    }
    return result;
}

struct AlignedAudio {
    std::optional<float> harmony, groove, space;
};

AlignedAudio compareAlignedAudio(const Sample& sample, const Project& project, const Fit& fit, bool tonal) {
    const auto& source = sample.features.timeline;
    const auto& target = project.features.timeline;
    if (source.empty() || target.empty() || project.bpm <= 0.) return {};
    const auto projectFramesPerBeat = matchFramesPerSecond * 60. / project.bpm;
    const auto loopBeats = fit.projectBeats > 0. ? fit.projectBeats : sample.duration * project.bpm / 60.;
    // Export fits a complete loop to an exact number of beats, which can differ slightly from the raw BPM ratio.
    const auto ratio = loopBeats > 0. && sample.loop() && sample.duration > 0.
        ? sample.duration * project.bpm / (60. * loopBeats) : fit.tempoRatio;
    std::array<float, 3> occupied{}, activity{};
    float chordSum = 0.f, chordWeight = 0.f, severeClash = 0.f;
    float cross = 0.f, sourceHits = 0.f, projectHits = 0.f;
    for (size_t i = 0; i < target.size(); ++i) {
        const auto beat = (i + .5) / projectFramesPerBeat;
        const auto clipBeat = sample.loop() && loopBeats > 0. ? std::fmod(beat, loopBeats) : beat;
        const auto position = static_cast<size_t>(clipBeat * projectFramesPerBeat * ratio);
        if (position >= source.size()) continue;
        const auto& a = source[position];
        const auto& b = target[i];
        const auto firstHit = a.onset / 255.f;
        const auto next = i + 1 < target.size() ? target[i + 1].onset : 0;
        const auto previous = i > 0 ? target[i - 1].onset : 0;
        const auto secondHit = std::max(float(b.onset), .48f * std::max(previous, next)) / 255.f;
        cross += firstHit * secondHit;
        sourceHits += firstHit * firstHit;
        projectHits += secondHit * secondHit;
        for (size_t band = 0; band < occupied.size(); ++band) {
            const auto energy = a.bands[band] / 255.f;
            activity[band] += energy;
            occupied[band] += energy * std::min(1.f, b.bands[band] / 180.f);
        }
        if (!tonal || *std::max_element(a.chroma.begin(), a.chroma.end()) < 36 ||
            *std::max_element(b.chroma.begin(), b.chroma.end()) < 35) continue;
        std::array<float, 12> notes{}, context{};
        for (size_t n = 0; n < notes.size(); ++n) {
            notes[n] = a.chroma[n] / 255.f;
            context[n] = b.chroma[n] / 255.f;
        }
        const auto weight = .4f + .6f * (*std::max_element(a.bands.begin(), a.bands.end()) / 255.f);
        const auto agreement = chordAgreement(notes, context, fit.semitones);
        chordSum += agreement * weight;
        severeClash += std::max(0.f, .42f - agreement) * weight;
        chordWeight += weight;
    }
    AlignedAudio result;
    if (chordWeight >= (sample.loop() ? 4.5f : 1.5f))
        result.harmony = std::clamp((chordSum - .65f * severeClash) / chordWeight, 0.f, 1.f);
    if (sourceHits >= .75f && projectHits >= .75f)
        result.groove = std::clamp(cross / std::sqrt(sourceHits * projectHits), 0.f, 1.f);
    constexpr std::array<float, 3> bandImportance{1.45f, 1.f, .8f};
    const auto collision = std::inner_product(occupied.begin(), occupied.end(), bandImportance.begin(), 0.f);
    const auto total = std::inner_product(activity.begin(), activity.end(), bandImportance.begin(), 0.f);
    if (total >= 1.f) result.space = 1.f - std::clamp(collision / total, 0.f, 1.f);
    return result;
}

std::optional<float> chordSequenceFit(const Sample& sample, const Project& p, const Fit& fit) {
    constexpr int steps = 24;
    std::array<float, steps> agreement{};
    int count = 0;
    const auto projectBeats = p.features.beats;
    const auto analysedFraction = sample.duration > 22. ? 22. / sample.duration : 1.;
    const auto sampleBeats = fit.projectBeats > 0. ? fit.projectBeats : sample.duration * p.bpm / 60.;
    const auto coverage = sampleBeats * analysedFraction;
    for (int step = 0; step < steps; ++step) {
        const auto progress = (step + .5) / steps;
        auto position = progress;
        if (projectBeats > 0. && coverage > 0.) {
            const auto time = projectBeats * progress;
            const auto inSample = sample.loop() ? std::fmod(time, sampleBeats) : time;
            if (inSample >= coverage) continue;
            position = inSample / coverage;
        }
        const auto& a = sample.features.windows[std::min(chromaWindows - 1, int(position * chromaWindows))];
        const auto& b = p.features.windows[std::min(chromaWindows - 1, int(progress * chromaWindows))];
        if (*std::max_element(a.begin(), a.end()) < .16f || *std::max_element(b.begin(), b.end()) < .16f) continue;
        agreement[count++] = chordAgreement(a, b, fit.semitones);
    }
    if (count < (sample.loop() ? 9 : 3)) return {};
    std::sort(agreement.begin(), agreement.begin() + count);
    const auto mean = std::accumulate(agreement.begin(), agreement.begin() + count, 0.f) / count;
    return std::clamp(.72f * mean + .28f * agreement[count / 5], 0.f, 1.f);
}
}

ProjectCompatibility projectCompatibility(const Sample& s, const Project& p, const Fit& fit) {
    if (!hasProjectAudio(p) || s.features.rms < .00008f) return {};
    const auto& a = s.features;
    const auto& b = p.features;
    const auto loop = s.loop();
    const auto percussion = s.category == "drums";
    const auto tonal = !percussion && ((s.category != "fx" && s.category != "texture") ||
        keyForFit(s).valid() || matchesInstrument(s, "vocals"));
    const auto aligned = compareAlignedAudio(s, p, fit, tonal);
    const auto harmony = aligned.harmony ? aligned.harmony : tonal ? chordSequenceFit(s, p, fit) : std::optional<float>{};
    const bool dependableTempo = p.bpm > 0 && fit.tempoApplied && s.bpmOrigin != "grid" &&
        (s.bpmOrigin != "audio" || a.tempoConfidence >= .38f);
    const auto phase = dependableTempo && b.bpm > 0 && std::abs(b.bpm - p.bpm) < 1. &&
        std::accumulate(a.rhythm.begin(), a.rhythm.end(), 0.f) > .5f &&
        std::accumulate(b.rhythm.begin(), b.rhythm.end(), 0.f) > .5f;
    const auto subdivision = dependableTempo && a.bpm > 0 ? p.bpm / (fit.tempoRatio * a.bpm) : 1.;
    const auto sourceBar = a.meter.valid() ? a.meter.quarterNotes() : 4.;
    const auto sameGrid = phase && std::abs(subdivision - 1.) < .1 && std::abs(p.barBeats - sourceBar) < .1;
    const auto foldedRhythm = sameGrid
        ? std::optional<float>{cosine(a.rhythm, b.rhythm)} : std::optional<float>{};
    auto rhythm = dependableTempo ? aligned.groove : std::optional<float>{};
    if (foldedRhythm) rhythm = rhythm ? .72f * *rhythm + .28f * *foldedRhythm : foldedRhythm;
    const auto groove = rhythm ? .48f + .52f * *rhythm : .48f;
    const auto aDensity = a.density / (a.bpm > 0 ? float(a.bpm / 60.) : 2.f);
    const auto bDensity = b.density / (b.bpm > 0 ? float(b.bpm / 60.) : 2.f);
    const auto crowding = std::clamp((aDensity + bDensity - 3.2f) / 4.f, 0.f, 1.f);
    const auto distance = 1.4f * std::abs(a.tone[0] - b.tone[0]) + std::abs(a.tone[1] - b.tone[1]);
    const auto overlap = std::exp(-5.f * distance);
    const auto spectralSpace = 1.f - (.60f + .40f * overlap) * crowding;
    const auto space = aligned.space ? .42f * spectralSpace + .58f * *aligned.space : spectralSpace;
    const auto strain = fit.tempoApplied ? float(std::abs(std::log2(fit.tempoRatio))) : .65f;
    auto score = .53f * harmony.value_or(tonal ? .31f : .45f) + .25f * groove + .22f * space;
    if (percussion) score = .23f + .38f * groove + .33f * space;
    if (!loop) score = .81f * score - .05f;
    if (loop) score -= .19f * strain;
    score -= .011f * std::abs(fit.semitones);
    const auto goodGroove = rhythm && *rhythm >= .44f && space >= .47f;
    const auto fillsRhythmicSpace = percussion && aligned.space && *aligned.space >= .65f && rhythm && *rhythm >= .18f;
    const auto goodHarmony = harmony && *harmony >= .64f;
    const int label = !loop || !dependableTempo || fit.excessive || strain > .4f ? 0 :
        goodHarmony && goodGroove ? 6 : goodHarmony ? 4 : percussion && (goodGroove || fillsRhythmicSpace) ? 5 : 0;
    return {std::clamp(score, 0.f, 1.f), label, true};
}

bool strongProjectFit(const Sample& sample, const Project& p, const Fit& fit,
                      const ProjectPlacement& placement, const ProjectCompatibility& compatibility) {
    const bool drums = sample.category == "drums";
    const bool key = drums || (p.key.valid() && placement.keyMatch <= ProjectPlacement::fitted);
    const auto sourceMeter = sample.features.meter;
    const bool meter = !sourceMeter.valid() || !p.features.meter.valid() || sourceMeter == p.features.meter;
    const auto strongEvidence = drums ? compatibility.label == 5 :
        compatibility.label == 6 || (compatibility.label == 4 && compatibility.score >= .64f);
    return key && meter && strongEvidence && compatibility.score >= .58f &&
        fit.tempoApplied && !fit.excessive && sample.bpmOrigin != "grid";
}

std::vector<Match> rank(std::vector<Sample> samples, const Project& p, const Sample* target, bool pitch, std::optional<int> manualTranspose) {
    std::vector<Match> matches;
    const auto contextual = !target && hasProjectAudio(p);
    for (auto& s : samples) {
        if (s.missing || (target && s.hash == target->hash)) continue;
        const auto sourceKey = p.key.valid() ? keyForFit(s) : Key{};
        auto fit = fitWithKey(s, p, true, pitch && !manualTranspose, sourceKey);
        if (manualTranspose) {
            fit.semitones = *manualTranspose;
            fit.keyApplied = fit.semitones != 0;
        }
        float score = 0;
        auto reason = Match::neutral;
        if (target) {
            const auto& a = s.features.tone;
            const auto& b = target->features.tone;
            const auto distance = 1.5f * std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) +
                .65f * std::abs(a[2] - b[2]) + .50f * std::abs(a[3] - b[3]);
            score = 0.60f * std::exp(-distance) + (s.category == target->category ? .20f : 0) +
                (s.kind == target->kind ? .12f : 0) + .08f * std::exp(-std::abs(std::log((.1 + s.duration) / (.1 + target->duration))));
            if (const auto role = drumRole(*target); role.isNotEmpty() && drumRole(s) == role) score += .14f;
            reason = Match::similar;
        } else if (s.category == "drums") {
            if (s.loop()) {
                const auto closeness = !p.bpm ? .56f : fit.tempoApplied ?
                    static_cast<float>(1 - std::min(.75, 2.1 * std::abs(std::log2(fit.tempoRatio)))) : .16f;
                const auto rhythm = std::max(.37f, cosine(s.features.rhythm, p.features.rhythm));
                const auto density = p.features.density > .5f ?
                    std::exp(-.10f * std::abs(p.features.density - s.features.density)) : .65f;
                score = .62f * closeness + .22f * rhythm + .16f * density;
                reason = std::abs(fit.tempoRatio - 1) < .045 && fit.tempoApplied ? Match::tempo : Match::rhythm;
            } else {
                const auto brightness = p.features.rms > 0 ? 1 - std::abs(.75f - p.features.tone[1] - s.features.tone[1]) :
                    1 - std::abs(.5f - s.features.tone[1]);
                score = .56f + .12f * (1 - s.features.tone[3]) + .12f * brightness;
                reason = Match::drumRole;
            }
        } else if (s.category == "bass" || s.category == "melody") {
            float harmony = .56f;
            if (p.key.valid()) {
                if (sourceKey.valid()) {
                    const auto interval = pitchClass(sourceKey.root - p.key.root);
                    if (!sourceKey.modeKnown || !p.key.modeKnown) {
                        harmony = .87f - .065f * std::abs(fit.semitones);
                    } else if (sourceKey.minor == p.key.minor) {
                        harmony = interval == 0 ? 1.f : fit.keyApplied ? .88f - .074f * std::abs(fit.semitones)
                            : (interval == 5 || interval == 7) ? .65f : .26f;
                    } else {
                        harmony = interval == (p.key.minor ? 3 : 9) ? .87f :
                            fit.keyApplied ? .78f - .065f * std::abs(fit.semitones) : .28f;
                    }
                    if (s.loop()) harmony = .80f * harmony + .20f * harmonicWindows(s.features, p.features, fit.semitones);
                } else if (s.rootMidi >= 0) {
                    const auto note = pitchClass(s.rootMidi + fit.semitones - p.key.root);
                    const auto& scale = p.key.minor ? minorScale : majorScale;
                    harmony = note == 0 ? .98f : note == 7 || note == (p.key.minor ? 3 : 4) ? .81f :
                        std::find(scale.begin(), scale.end(), note) != scale.end() ? .65f : .18f;
                    harmony -= .06f * std::abs(fit.semitones);
                } else harmony = .36f;
                harmony = .56f + (.60f + .40f * p.key.certainty) * (harmony - .56f);
            }
            const auto time = !p.bpm || !s.loop() ? .72f : fit.tempoApplied ?
                static_cast<float>(1 - std::min(.82, 2.2 * std::abs(std::log2(fit.tempoRatio)))) : .16f;
            score = (p.key.valid() ? .65f : .34f) * harmony + (p.key.valid() ? .35f : .66f) * time;
            if (s.loop() && !p.key.valid() && p.bpm) reason = fit.tempoApplied && std::abs(fit.tempoRatio - 1) < .04 ? Match::tempo : Match::rhythm;
            else if (fit.keyApplied) reason = Match::transpose;
            else if (p.key.valid() && harmony >= .73f) reason = Match::key;
        } else {
            score = .56f + .14f * (1 - std::min(1.f, s.features.density / (4 + p.features.density))) +
                .08f * (1 - std::abs(s.features.tone[1] - p.features.tone[1]));
        }
        if (!target) {
            if (fit.excessive) score -= .08f;
            else if (p.bpm > 0 && s.loop() && fit.tempoApplied) score += .105f;
            else if (p.bpm > 0 && !s.loop() && (s.category == "melody" || s.category == "bass")) score -= .035f;
        }
        const auto direct = target ? 0 : directProjectMatch(s, p);
        const auto placement = !target ? placementWithKey(s, p, fit, sourceKey) : ProjectPlacement{};
        const auto lacksKeyMatch = placement.keyMatch >= ProjectPlacement::different;
        const auto audioFit = contextual ? projectCompatibility(s, p, fit) : ProjectCompatibility{};
        if (contextual) score = .23f * score + .77f * (audioFit.measured ? audioFit.score : .22f);
        const auto tight = strongProjectFit(s, p, fit, placement, audioFit);
        matches.push_back({std::move(s), fit, score, reason, lacksKeyMatch ? 0 : direct,
            lacksKeyMatch ? 0 : audioFit.label, placement, tight});
    }
    std::stable_sort(matches.begin(), matches.end(), [contextual](const auto& a, const auto& b) {
        const auto aOutside = a.placement.keyMatch >= ProjectPlacement::different;
        const auto bOutside = b.placement.keyMatch >= ProjectPlacement::different;
        if (aOutside != bOutside) return !aOutside;
        if (a.tightFit != b.tightFit) return a.tightFit;
        if (!contextual && a.direct != b.direct) return a.direct > b.direct;
        return std::abs(a.score - b.score) > .00001f ? a.score > b.score : a.sample.name.compareNatural(b.sample.name) < 0;
    });
    if (target) return matches;
    std::unordered_map<std::string, int> groups, sources;
    const auto diversifyEnd = std::min<size_t>(matches.size(), 24);
    for (size_t i = 0; i < diversifyEnd; ++i) {
        auto adjusted = [&](const Match& match) {
            const auto byPack = match.sample.group.isNotEmpty() ? groups[match.sample.group.toStdString()] : 0;
            return match.score - (contextual ? .016f : .061f) * byPack - .010f * sources[match.sample.source.toStdString()];
        };
        size_t selected = i;
        const auto outside = matches[i].placement.keyMatch >= ProjectPlacement::different;
        for (size_t j = i + 1; j < std::min(matches.size(), i + 22); ++j) {
            if ((matches[j].placement.keyMatch >= ProjectPlacement::different) != outside ||
                matches[j].tightFit != matches[i].tightFit ||
                (!contextual && matches[j].direct != matches[i].direct)) break;
            if (adjusted(matches[j]) > adjusted(matches[selected])) selected = j;
        }
        std::rotate(matches.begin() + i, matches.begin() + selected, matches.begin() + selected + 1);
        ++groups[matches[i].sample.group.toStdString()];
        ++sources[matches[i].sample.source.toStdString()];
    }
    return matches;
}
}
