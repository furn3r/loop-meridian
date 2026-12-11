#include "../src/Processor.h"
#include "../src/Freesound.h"
#include "../src/OpenCatalog.h"
#include <juce_cryptography/juce_cryptography.h>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
using namespace vt;
using namespace juce;
const double rate = 44100;
constexpr auto tau = 2 * std::numbers::pi_v<double>;

void check(bool good, const char* name) {
    if (!good) throw std::runtime_error(name);
    std::cout << "PASS  " << name << '\n';
}
template<class Fn> bool until(Fn test, int timeoutMs = 9000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (test()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return test();
}

class Fixture : public AudioPlayHead {
public:
    Optional<PositionInfo> getPosition() const override {
        PositionInfo pos;
        if (sendBpm) pos.setBpm(bpm);
        if (sendPhase) pos.setPpqPosition(ppq);
        if (sendSeconds) pos.setTimeInSeconds(ppq * 60. / bpm);
        pos.setTimeSignature(TimeSignature{numerator, denominator});
        pos.setIsPlaying(playing);
        if (looping) {
            pos.setIsLooping(true);
            pos.setLoopPoints(LoopPoints{loopStart, loopEnd});
        }
        return pos;
    }
    double bpm = 140, ppq = 0, loopStart = 0, loopEnd = 8;
    bool playing = true, sendPhase = true, sendSeconds = false, sendBpm = true, looping = false;
    int numerator = 4, denominator = 4;
};

float chordSample(double seconds, double bpm, int tonic, bool minor) {
    const auto beat = seconds * bpm / 60;
    const auto chordTile = (static_cast<int>(beat) / 4) % 4;
    const auto change = std::array<int, 4>{0, 5, 7, 0}[chordTile];
    const auto third = (chordTile == 0 || chordTile == 3) && minor ? 3 : 4;
    const auto notes = std::array<int, 4>{45 + tonic + change, 57 + tonic + change, 57 + tonic + change + third, 57 + tonic + change + 7};
    double value = 0;
    for (const auto n : notes) {
        const auto freq = 440.0 * std::exp2((n - 69.) / 12.);
        value += (.099 + (n == notes[0] ? .062 : 0)) * std::sin(tau * freq * seconds);
    }
    const auto h = beat - std::floor(beat);
    return static_cast<float>(std::min(1.0, h * 80) * (.8 + .2 * std::exp(-4 * h)) * value);
}

void makeWave(const File& target, int frames, double frequency, bool musical = false) {
    target.getParentDirectory().createDirectory();
    auto stream = std::unique_ptr<OutputStream>(target.createOutputStream());
    if (!stream) throw std::runtime_error("makeWave stream");
    std::unique_ptr<AudioFormat> format;
    if (target.hasFileExtension("aiff")) format = std::make_unique<AiffAudioFormat>();
    else if (target.hasFileExtension("flac")) format = std::make_unique<FlacAudioFormat>();
    else format = std::make_unique<WavAudioFormat>();
    auto writer = format->createWriterFor(stream, AudioFormatWriterOptions{}.withBitsPerSample(24).withSampleRate(rate).withNumChannels(2));
    if (!writer) throw std::runtime_error("makeWave writer");
    AudioBuffer<float> data(2, frames);
    for (int i = 0; i < frames; ++i) {
        const auto time = i / rate;
        auto value = static_cast<float>(.45 * std::sin(tau * frequency * time) * (.72 + .26 * std::cos(tau * time * .3846)));
        if (musical) value = chordSample(time, 140, frequency == 6 ? 9 : 3, frequency == 6);
        data.setSample(0, i, value);
        data.setSample(1, i, value * .81f);
    }
    if (!writer->writeFromAudioSampleBuffer(data, 0, frames)) throw std::runtime_error("makeWave write");
}

CaptureState feed(Processor& processor, Fixture& transport, int root, bool minor, bool percussion, bool silence) {
    MidiBuffer midi;
    AudioBuffer<float> block(2, 256);
    const auto length = roundToInt(rate * 8 * (transport.numerator * 4.0 / transport.denominator) * 60 / transport.bpm) + 1000;
    std::mt19937 noise{413116};
    const auto initialBeat = transport.ppq;
    for (int base = 0; base < length; base += 256) {
        transport.ppq = initialBeat + base / rate * transport.bpm / 60;
        for (int i = 0; i < 256; ++i) {
            const auto time = (base + i) / rate;
            const auto beat = time * transport.bpm / 60;
            const auto envelope = std::exp(-23 * (beat - std::floor(beat)));
            auto sample = percussion ? static_cast<float>((noise() / 2147483648. - 1.) * envelope * .55) :
                chordSample(time, transport.bpm, (root + 3) % 12, minor);
            if (silence) sample = 0;
            block.setSample(0, i, sample);
            block.setSample(1, i, sample);
        }
        processor.processBlock(block, midi);
    }
    until([&] {
        const auto s = processor.captureStatus();
        return s != CaptureState::waiting && s != CaptureState::capturing && s != CaptureState::ready && s != CaptureState::analysing;
    });
    return processor.captureStatus();
}

int run(const File& bank) {
    if (!bank.isDirectory()) throw std::runtime_error("Bank folder missing");
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("vtakt-checks-", "", false);
    if (scratch.createDirectory().failed()) throw std::runtime_error("scratch");
    struct Scratch { File path; ~Scratch() { path.deleteRecursively(); } } cleanup{scratch};
    const auto bankManifest = JSON::parse(bank.getChildFile("manifest.json"));
    const auto samples = bankManifest["samples"];
    check(samples.isArray() && samples.getArray()->size() >= 120 && samples.getArray()->size() <= 210, "Licensed starter files in the requested range");
    const auto sampleCount = static_cast<size_t>(samples.getArray()->size());
    StringArray categories, sources;
    bool provenanceComplete = true;
    for (const auto& entry : *samples.getArray()) {
        categories.addIfNotAlreadyThere(entry["category"].toString());
        sources.addIfNotAlreadyThere(entry["source"].toString());
        provenanceComplete = provenanceComplete && entry["license"].toString() == "CC0-1.0" &&
            entry["author"].toString().isNotEmpty() && entry["licenseUrl"].toString().isNotEmpty() &&
            entry["sha256"].toString().length() == 64;
    }
    check(provenanceComplete, "Each bank entry has an author, CC0 reference and SHA-256");
    check(categories.size() == 5 && sources.size() >= 5 && !sources.contains("V Takt Synthesis"), "All categories and at least five published sources");
    const auto online = cc0Sounds(JSON::parse(R"({"results":[
      {"id":311,"name":"A","license":"https://creativecommons.org/publicdomain/zero/1.0/",
       "previews":{"preview-hq-mp3":"https://cdn.freesound.org/previews/0/test-hq.mp3","preview-lq-ogg":"https://cdn.freesound.org/previews/0/test-lq.ogg"}},
      {"id":312,"license":"http://creativecommons.org/licenses/by/4.0/"},{"id":313},
      {"id":314,"license":"Creative Commons 0","previews":{"preview-hq-mp3":"https://example.com/preview.mp3"}}]})"));
    check(online.size() == 2 && online[0].id == 311 && online[1].id == 314, "Freesound validates license of each returned file");
    check(online[0].preview.endsWith("-hq.mp3") && online[0].ogg.endsWith("-lq.ogg") && online[1].preview.isEmpty(),
        "Freesound accepts the documented preview fields and checks their origin");

    Sample genre;
    genre.name = "Bass drop loop"; genre.category = "bass"; genre.kind = "loop";
    genre.bpmOrigin = "filename"; genre.features.bpm = 175; genre.features.beats = 32;
    check(genresFor(genre).labels.contains("Drum & Bass") && genresFor(genre).inferred, "Inferred audio genre is marked as an estimate");
    genre.folderTags = "Packs/Jazz/Basses";
    check(genresFor(genre).labels.contains("Jazz") && !genresFor(genre).inferred, "Genre tags from a parent folder take precedence");
    std::vector<Sample> pack(6);
    for (size_t i = 0; i < pack.size(); ++i) {
        pack[i].name = "ARTIST_KIT1_" + String(i);
        pack[i].source = "Imported";
        pack[i].catalogRoot = i == 5 ? "other library" : "same library";
        pack[i].kind = "shot";
        if (i < 4) pack[i].tags = "liquid-dnb";
    }
    const auto classified = classifyGenres(pack);
    check(classified[0].labels == StringArray{"Liquid Drum & Bass"} &&
          classified[4].labels == StringArray{"Liquid Drum & Bass"} && classified[4].fromPack && classified[5].labels.isEmpty(),
          "Specific genre inherits only inside a consistent sample pack");
    pack[2].tags = pack[3].tags = "Techno";
    check(classifyGenres(pack)[4].labels.isEmpty(), "Mixed packs do not invent a genre for an unlabelled one-shot");
    Sample phrase;
    phrase.source = "Open Catalog";
    phrase.author = "Producer Space";
    phrase.name = "Rock Your Body";
    phrase.tags = "Dance Vocal Shouts";
    phrase.kind = "shot";
    check(genresFor(phrase).labels.isEmpty(), "Words in a spoken phrase do not label an explicitly multi-genre pack");
    phrase.tags = "Dance Vocal Shouts 2 EDM Funk";
    check(genresFor(phrase).labels.contains("Funk") && !genresFor(phrase).labels.contains("Rock"),
        "Published pack genres take precedence over a lyric in an open catalog title");
    check(bpmInName("Amen Break G (165 BPM)") == 165 && bpmInName("Break [97.5 BPM]") == 97.5,
        "Recognises the author's explicitly parenthesized or bracketed tempo");
    check(bpmInName("Bass BPM_175.wav") == 175 && meterInName("Brushes meter 6-8") == Meter{6,8} &&
        !meterInName("Fill 06-08").valid(), "Meter annotations are distinguished from take numbers");
    Project projectMatch{124, 4, {7, true, 1.f}, {}, "fixture"};
    Sample ready;
    ready.name = "Ready chord loop";
    ready.category = "melody";
    ready.kind = "loop";
    ready.features.bpm = 124;
    ready.features.key = projectMatch.key;
    ready.bpmOrigin = "filename";
    ready.keyOrigin = "filename";
    auto other = ready;
    other.name = "Another chord loop";
    other.features.key.root = 9;
    other.features.bpm = 120;
    const auto fitOrder = rank({other, ready}, projectMatch);
    check(fitOrder.front().sample.name == ready.name && fitOrder.front().direct == 3 && fitOrder.back().direct == 0,
          "Known project tempo and key correctly rank a matching loop before an adjusted candidate");
    auto inContext = projectMatch;
    inContext.features.bpm = 124;
    inContext.features.beats = 16;
    inContext.features.rms = .18f;
    inContext.features.rhythm[0] = 1.f;
    auto wrongChanges = ready;
    wrongChanges.name = "Exact tags, conflicting chords";
    auto rightChanges = ready;
    rightChanges.name = "Transposed loop follows the chords";
    rightChanges.features.key.root = 5;
    for (auto* candidate : {&rightChanges, &wrongChanges}) {
        candidate->duration = 16. * 60 / 124;
        candidate->features.beats = 16;
        candidate->features.rms = .12f;
        candidate->features.rhythm[0] = 1.f;
    }
    for (int w = 0; w < chromaWindows; ++w) {
        const auto pitch = std::array{7, 0, 10, 2}[w / 2];
        inContext.features.windows[w][pitch] = 1.f;
        rightChanges.features.windows[w][(pitch + 10) % 12] = 1.f;
        wrongChanges.features.windows[w][(pitch + 1) % 12] = 1.f;
    }
    const auto contextOrder = rank({wrongChanges, rightChanges}, inContext);
    check(contextOrder.front().sample.name == rightChanges.name && contextOrder.front().projectFit >= 4 &&
          contextOrder.back().direct == 3 && !contextOrder.back().projectFit,
          "A fitted loop following the chord progression outranks exact metadata over conflicting chords");
    auto relativeLoop = ready;
    relativeLoop.name = "Relative major";
    relativeLoop.features.key = {10, false, 1.f};
    auto percussion = relativeLoop;
    percussion.name = "Untuned priority drums";
    percussion.category = "drums";
    percussion.features.key.root = 3;
    const auto keyOrder = rank({relativeLoop, percussion, ready, rightChanges}, inContext);
    check(keyOrder.back().sample.name == relativeLoop.name && keyOrder.back().placement.keyMatch == ProjectPlacement::different &&
        !keyOrder.back().projectFit && projectPlacement(percussion, inContext, fitFor(percussion, inContext, true, true)).keyMatch == ProjectPlacement::exempt &&
        !fitFor(percussion, inContext, true, true).keyApplied &&
        projectPlacement(rightChanges, inContext, fitFor(rightChanges, inContext, true, true)).keyMatch == ProjectPlacement::fitted,
        "Exact project key takes priority, relative modes do not pass and drums are exempt from auto pitch");

    const auto progression = [](double bpm, int shift, int offset, bool chords) {
        constexpr std::array<std::array<int, 3>, 4> notes{{{60,64,67}, {57,60,64}, {53,57,60}, {55,59,62}}};
        const auto barSeconds = 240. / bpm;
        std::vector<float> signal(roundToInt(4 * barSeconds * analysisRate));
        for (size_t i = 0; i < signal.size(); ++i) {
            const auto time = double(i) / analysisRate;
            const auto bar = std::min(3, int(time / barSeconds));
            const auto localTime = time - bar * barSeconds;
            const auto envelope = float(std::min(1., localTime / .020) *
                std::min(1., (barSeconds - localTime) / .025));
            for (int n = 0; n < (chords ? 3 : 1); ++n) {
                const auto pitch = notes[(bar + offset) % 4][n] + shift - (chords ? 0 : 12);
                const auto hz = 440. * std::exp2((pitch - 69) / 12.);
                signal[i] += .15f * envelope * float(std::sin(tau * hz * time));
            }
        }
        return analyse(signal, bpm);
    };
    Project mix{120,4,{0,false,1.f}, progression(120,0,0,true), "fixture"};
    Sample bass = ready;
    bass.name = "Bass that follows the chords";
    bass.category = "bass";
    bass.duration = 16. * 60 / 112;
    bass.features = decodeFeatures(encodeFeatures(progression(112,-2,0,false)));
    bass.features.key = {10,false,1.f};
    auto shiftedBars = bass;
    shiftedBars.name = "Same key and BPM, chords two bars late";
    shiftedBars.features = progression(112,-2,2,false);
    shiftedBars.features.key = bass.features.key;
    const auto alignedOrder = rank({shiftedBars, bass}, mix);
    std::cout << "      Phase-aware rank: " << alignedOrder.front().sample.name << " " << alignedOrder.front().score
              << ", " << alignedOrder.back().sample.name << " " << alignedOrder.back().score << '\n';
    check(bass.features.timeline.size() > 60 && alignedOrder.front().sample.name == bass.name &&
        alignedOrder.front().score > alignedOrder.back().score + .08f &&
        alignedOrder.front().fit.semitones == 2 && alignedOrder.front().fit.tempoApplied,
        "Real audio ranking follows the chord changes after tempo and pitch fitting");

    Library library(scratch.getChildFile("Library"), bank);
    check(until([&] { return library.search({}).size() == sampleCount; }, 26000), "Fresh SQLite + FTS5 bank available offline");
    const auto indexedBank = library.search({});
    check(std::all_of(indexedBank.begin(), indexedBank.end(), [](const Sample& s) { return s.features.bpm > 0; }),
        "Every bank sample has a declared, detected or grid-based BPM");
    const auto downloaded = library.freesoundDirectory().getChildFile("77101.wav");
    const auto unrelated = library.freesoundDirectory().getChildFile("77102.wav");
    makeWave(downloaded, 9011, 396);
    makeWave(unrelated, 9011, 403);
    check(downloaded.withFileExtension("json").replaceWithText(R"({"source":"Freesound","name":"Fixture download","sourceUrl":"https://freesound.org/s/77101/","license":"CC0-1.0"})"),
          "Write a managed download in the isolated test library");
    library.rescan();
    Query downloads; downloads.source = "Freesound"; downloads.availableOnly = true;
    check(until([&] { return library.search(downloads).size() == 1; }) &&
          library.downloadId(library.search(downloads).front()) == 77101,
          "Recognize a managed download by its source, path and identifier");
    const auto downloadHash = library.search(downloads).front().hash;
    library.removeDownload(77102, {});
    library.setFavorite(downloadHash, true);
    auto likedDownloads = downloads;
    likedDownloads.favorites = true;
    check(until([&] { return library.search(likedDownloads).size() == 1; }) && unrelated.existsAsFile(),
          "Deletion preserves a plain audio file in the same folder");
    library.removeDownload(77101, {});
    auto indexedDownloads = downloads;
    indexedDownloads.availableOnly = false;
    check(until([&] {
        const auto entries = library.search(indexedDownloads);
        return entries.size() == 1 && entries.front().missing;
    }) && !downloaded.exists() && library.search(likedDownloads).empty() && unrelated.existsAsFile(),
          "Removing a managed download removes its WAV and updates the catalog");
    const auto openDownload = library.openCatalogDirectory().getChildFile("77103.wav");
    makeWave(openDownload, 9411, 415);
    check(openDownload.withFileExtension("json").replaceWithText(R"({"source":"Open Catalog","name":"Open sample","sourceUrl":"https://archive.org/details/producer-space-cc0-sample-library","downloadId":"-77103","license":"CC0-1.0"})"),
          "Write a managed CC0 original in the isolated test library");
    library.rescan();
    Query openDownloads;
    openDownloads.source = "Open Catalog";
    check(until([&] { return library.search(openDownloads).size() == 1; }) &&
          library.downloadId(library.search(openDownloads).front()) == -77103,
          "Identify an open catalog download separately from Freesound");
    library.removeDownload(-77103, {});
    check(until([&] {
        const auto entries = library.search(openDownloads);
        return entries.size() == 1 && entries.front().missing;
    }) && !openDownload.exists() && unrelated.existsAsFile(),
          "Removing an open catalog original leaves other downloads intact");
    Query query; query.text = "kenya kalimba f";
    check(library.search(query).size() == 1, "FTS5 token search");
    const auto userFolder = scratch.getChildFile(String::fromUTF8("Сэмплы"));
    const auto distinct = userFolder.getChildFile(String::fromUTF8("Мой loop 100bpm Cm.wav"));
    makeWave(distinct, roundToInt(8 * 60 / 100. * rate), 261.63);
    check(distinct.copyFileTo(userFolder.getChildFile("duplicate.wav")), "Duplicate fixture copy");
    userFolder.getChildFile("A damaged file.wav").replaceWithText("bad");
    const auto revision = library.revision();
    library.addFolder(userFolder);
    check(until([&] { const auto report = library.scanStatus(); return library.revision() > revision && !report.running && report.total == 3; }),
        "Background import with a Cyrillic folder");
    const auto stats = library.scanStatus();
    check(stats.skipped == 1 && stats.examples.contains("A damaged file.wav"), "Corrupt WAV reported");
    Query imported; imported.source = "Imported";
    auto results = library.search(imported);
    check(results.size() == 1 && results[0].license.isEmpty(), "Exact duplicates grouped and unknown license retained");
    Query cyrillic; cyrillic.text = String::fromUTF8("Мой");
    check(library.search(cyrillic).size() == 1, "Cyrillic FTS5");
    library.setFavorite(results[0].hash, true);
    imported.favorites = true;
    check(until([&] { return library.search(imported).size() == 1; }), "Favorites shared by content hash");
    const auto duplicate = userFolder.getChildFile("duplicate.wav");
    const auto safeFolder = scratch.getChildFile("moved");
    safeFolder.createDirectory();
    check(duplicate.moveFileTo(safeFolder.getChildFile("duplicate.wav")) && distinct.moveFileTo(safeFolder.getChildFile(distinct.getFileName())),
        "Move the fixture files");
    library.rescan();
    check(until([&] { const auto r = library.search(imported); return !r.empty() && r[0].missing; }), "Missing-file state after rescan");
    library.addFolder(safeFolder);
    check(until([&] { const auto r = library.search(imported); return !r.empty() && !r[0].missing; }), "Relink via a new folder");
    const auto moreFormats = scratch.getChildFile("formats");
    makeWave(moreFormats.getChildFile("AIFF Note E4.aiff"), 22050, 329.63);
    makeWave(moreFormats.getChildFile("FLAC Note A4.flac"), 22050, 440);
    makeWave(moreFormats.getChildFile("Unlabelled sustain.wav"), 5000, 440);
    library.addFolder(moreFormats);
    check(until([&] {
        Query aiff; aiff.text = "aiff note";
        Query flac; flac.text = "flac note";
        return library.search(aiff).size() == 1 && library.search(flac).size() == 1;
    }), "User AIFF and FLAC indexing");
    Query unlabelled; unlabelled.text = "unlabelled sustain";
    check(until([&] { return library.search(unlabelled).size() == 1; }), "Unlabeled short tone is indexed");
    const auto tone = library.search(unlabelled).front();
    const auto toneFit = fitFor(tone, {138, 4, {0, false, .34f}}, true, true);
    if (tone.rootMidi != 69 || toneFit.semitones != 3 || toneFit.tempoApplied || tone.bpmOrigin != "grid")
        std::cout << "      A4 detected MIDI " << tone.rootMidi << ", BPM " << tone.features.bpm << " (" << tone.bpmOrigin
                  << "), fitted shift " << toneFit.semitones << ", tempo fit " << toneFit.tempoApplied << '\n';
    check(tone.rootMidi == 69 && tone.features.bpm > 0 && tone.bpmOrigin == "grid" &&
          toneFit.semitones == 3 && !toneFit.tempoApplied,
          "Unlabeled short A4 gets a note, a marked grid BPM and automatic pitch fitting");

    std::vector<float> rhythmic(analysisRate * 2);
    for (size_t i = 0; i < rhythmic.size(); ++i) {
        const auto at = static_cast<double>(i) / analysisRate;
        const auto sinceBeat = std::fmod(at, .5);
        rhythmic[i] = static_cast<float>(std::sin(tau * 220 * at) * std::exp(-45 * sinceBeat));
    }
    const auto shortLoop = analyse(rhythmic);
    if (std::abs(shortLoop.bpm - 120) > 3 || shortLoop.dominantMidi != 57)
        std::cout << "      Pulse loop detected " << shortLoop.bpm << " BPM, MIDI " << shortLoop.dominantMidi << '\n';
    check(std::abs(shortLoop.bpm - 120) <= 3 && shortLoop.dominantMidi == 57,
        "A short unlabeled two-second tonal loop yields BPM and note");

    Processor plugin(&library), second(&library);
    Fixture host;
    plugin.setPlayHead(&host);
    plugin.prepareToPlay(rate, 1024);
    MidiBuffer midi;
    AudioBuffer<float> buffer(2, 1024);
    buffer.clear(); buffer.setSample(0, 8, .237f);
    host.playing = false;
    plugin.processBlock(buffer, midi);
    check(buffer.getSample(0, 8) == .237f && plugin.project().bpm == 140, "Host BPM and transparent pass-through");
    plugin.startCapture();
    plugin.processBlock(buffer, midi);
    check(plugin.captureStatus() == CaptureState::waiting, "Waiting on stopped transport");
    plugin.cancelCapture();
    check(until([&] { return plugin.captureStatus() == CaptureState::cancelled; }), "Cancel capture");

    host.playing = true;
    host.ppq = 0;
    plugin.startCapture();
    check(feed(plugin, host, 6, true, false, false) == CaptureState::complete &&
        std::abs(plugin.project().features.beats - 32.) < .01, "Capture eight bars on the input");
    auto minor = plugin.project();
    std::cout << "      minor estimated " << minor.key.root << " confidence " << minor.key.certainty << '\n';
    check(minor.key.valid() && minor.key.root == 6 && minor.key.minor, "F-sharp minor detection");
    host.ppq = 0;
    plugin.startCapture();
    check(feed(plugin, host, 0, false, false, false) == CaptureState::complete, "Capture second fragment");
    const auto major = plugin.project();
    std::cout << "      major estimated " << major.key.root << " confidence " << major.key.certainty << '\n';
    check(major.key.valid() && major.key.root == 0 && !major.key.minor, "C major detection");
    const auto spelledKey = keyInName("Demo F sharp minor 140bpm");
    check(spelledKey.root == 6 && spelledKey.minor && !keyInName("Demo F recording").valid(), "WAV title distinguishes explicit key from an isolated letter");
    const auto ref = scratch.getChildFile("Demo F sharp minor 140bpm.wav");
    makeWave(ref, roundToInt(rate * 32 * 60 / 140), 6, true);
    plugin.analyseReference(ref);
    check(until([&] { return plugin.captureStatus() == CaptureState::complete; }) &&
        plugin.project().key.root == 6 && plugin.project().key.minor, "Analyse a real eight-bar WAV reference in F-sharp minor");
    Query melodic; melodic.category = "melody"; melodic.kind = "loop";
    const auto melodies = library.search(melodic);
    Query darkKick; darkKick.text = String::fromUTF8("найди тёмный кик"); darkKick.describe = true;
    const auto kicks = library.search(darkKick);
    check(kicks.size() > 2 && std::all_of(kicks.begin(), kicks.end(), [](const auto& s) { return drumRole(s) == "kick"; }) &&
        kicks.front().features.tone[1] <= kicks.back().features.tone[1], "Russian description filters and orders kick sounds by brightness");
    Query describedLoop; describedLoop.text = String::fromUTF8("луп 132 BPM в C минор"); describedLoop.describe = true;
    const auto describedLoops = library.search(describedLoop);
    check(!describedLoops.empty() && std::all_of(describedLoops.begin(), describedLoops.end(), [](const auto& s) {
        return s.loop() && std::abs(s.features.bpm - 132) <= 2 && s.features.key.root == 0 && s.features.key.minor;
    }), "Text description understands loop kind, tempo and key together");
    Query guitar; guitar.instrument = "guitars"; guitar.kind = "loop"; guitar.minBpm = 73; guitar.maxBpm = 76;
    const auto guitarLoops = library.search(guitar);
    check(!guitarLoops.empty() && std::all_of(guitarLoops.begin(), guitarLoops.end(), [](const auto& s) {
        return s.loop() && s.name.containsIgnoreCase("guitar") && s.features.bpm >= 73 && s.features.bpm <= 76;
    }), "Instrument, type and tempo combine in one search");
    Query keys; keys.instrument = "keys"; keys.source = "VCSL"; keys.key = {4, false, 1}; keys.eitherMode = true;
    const auto filteredKeys = library.search(keys);
    check(!filteredKeys.empty() && std::all_of(filteredKeys.begin(), filteredKeys.end(), [](const auto& s) {
        return s.name.contains("Steinway") && s.rootMidi % 12 == 4;
    }), "Keys filter combines with source and tonic for rooted one-shots");
    Query modeOnly; modeOnly.minorOnly = true;
    const auto minorKeys = library.search(modeOnly);
    check(!minorKeys.empty() && std::all_of(minorKeys.begin(), minorKeys.end(), [](const auto& s) {
        return s.features.key.valid() && s.features.key.minor;
    }), "Minor can be filtered without choosing a tonic");
    plugin.setDrumPad(2, kicks.front().hash);
    check(library.findSample(kicks.front().hash)->file == kicks.front().file, "Kit resolves a content hash to a catalog file");
    const auto rankMinor = rank(melodies, minor);
    const auto rankMajor = rank(melodies, major);
    check(rankMinor.size() > 5 && rankMajor.size() > 5, "Both keys have at least five melodic recommendations");
    int changedPositions = 0;
    for (size_t i = 0; i < 5; ++i) {
        std::cout << "      rank " << i + 1 << " " << rankMinor[i].sample.name << " / " << rankMajor[i].sample.name << '\n';
        changedPositions += rankMinor[i].sample.hash != rankMajor[i].sample.hash;
    }
    check(changedPositions >= 2, "Top-five melodic recommendations change with harmony");
    host.ppq = 0;
    plugin.startCapture();
    check(feed(plugin, host, 0, false, true, false) == CaptureState::complete && !plugin.project().key.valid(), "Percussion leaves key uncertain");
    host.ppq = 0;
    plugin.startCapture();
    check(feed(plugin, host, 0, false, false, true) == CaptureState::silence, "Silent input result");
    host.ppq = 0;
    plugin.startCapture();
    for (int base = 0; base < roundToInt(rate * 1.35); base += buffer.getNumSamples()) {
        for (int i = 0; i < buffer.getNumSamples(); ++i) {
            const auto time = (base + i) / rate;
            const auto value = static_cast<float>(.2 * std::sin(tau * 220 * time));
            buffer.setSample(0, i, value);
            buffer.setSample(1, i, value);
        }
        plugin.processBlock(buffer, midi);
    }
    host.playing = false;
    plugin.processBlock(buffer, midi);
    check(until([&] { return plugin.captureStatus() == CaptureState::complete; }) &&
        plugin.project().key.root == 9 && plugin.project().bpm == 140,
        "Stopped transport uses the captured short phrase and exact host BPM");
    host.playing = true;
    plugin.startCapture();
    plugin.processBlock(buffer, midi);
    host.playing = false;
    plugin.processBlock(buffer, midi);
    check(plugin.captureStatus() == CaptureState::interrupted, "Transport interrupt");

    Preferences prefs; prefs.bpm = 112; prefs.key = {3, true, 1}; prefs.meter = {7,8};
    plugin.setPreferences(prefs);
    check(plugin.project().bpm == 112 && plugin.project().key.root == 3 && !second.project().key.valid(),
        "Manual override and independent instances");
    MemoryBlock state;
    plugin.getStateInformation(state);
    second.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(second.project().bpm == 112 && second.project().key.root == 3 && second.drumKit()[2] == kicks.front().hash &&
        second.project().features.meter == Meter{7,8} && std::abs(second.project().barBeats-3.5) < .001,
        "VST project state and kit assignment round-trip");
    second.setPreferences({});
    check(plugin.project().bpm == 112 && second.project().bpm != 112, "Changing second instance preserves first");

    const auto loop = scratch.getChildFile("Test loop 100bpm Cmaj.wav");
    makeWave(loop, roundToInt(8 * .6 * rate), 261.63);
    Sample test;
    test.file = loop; test.name = "Fixture tone"; test.hash = SHA256(loop).toHexString();
    test.category = "melody"; test.kind = "loop"; test.features.bpm = 100; test.features.beats = 8;
    test.features.key = {0, false, 1};
    test.duration = 4.8;
    auto wide = test;
    wide.features.density = 40;
    const auto wider = fitFor(wide, {160, 4, {6, false, 1}}, true, true);
    check(wider.tempoApplied && std::abs(wider.tempoRatio - 1.6) < .00001 && wider.keyApplied &&
        std::abs(wider.semitones) == 6, "Automatic fit handles a wider tempo range and the nearest six-semitone shift");
    const auto relative = fitFor(test, {100, 4, {11, true, 1}}, true, true);
    check(relative.keyApplied && relative.semitones == -1 &&
        projectPlacement(test, {100, 4, {11, true, 1}}, relative).keyMatch == ProjectPlacement::different,
        "Cross-mode automatic pitch matches the tonic while reporting the actual major mode");
    auto fast = test;
    fast.bpmOrigin = "filename";
    fast.features.bpm = 200;
    fast.duration = 8. * 60 / 200;
    fast.features.density = 0;
    const auto slowFit = fitFor(fast, {100, 4, {0, false, 1}}, true, true);
    check(slowFit.projectBeats == 8. && slowFit.tempoRatio == .5 && slowFit.targetBpm == 100.,
        "A known 200 BPM loop keeps its eight beats when aligned to 100 BPM");
    const auto noKey = fitFor(test, {112, 4, {}}, true, true);
    check(noKey.tempoApplied && !noKey.keyApplied, "Unknown project key leaves pitch unchanged");
    auto startingNote = test;
    startingNote.features.key = {8, false, .82f, false};
    startingNote.features.chroma = {.002f, .302f, 0, .064f, .384f, .026f, .074f, 0, .108f, 0, .006f, .033f};
    startingNote.features.windows.fill(startingNote.features.chroma);
    const auto harmonic = keyForFit(startingNote);
    check(harmonic.root == 1 && harmonic.minor && fitFor(startingNote, {112, 4, {1, true, 1}}, true, true).semitones == 0 &&
          fitFor(startingNote, {112, 4, {6, true, 1}}, true, true).semitones == 5,
          "A loop marked with its opening note fits by the harmonic key of the whole loop");
    prefs.bpm = 112; prefs.key = {2, false, 1}; prefs.volume = .60f; prefs.meter = {4,4};
    plugin.setPreferences(prefs);
    host.bpm = 112; host.playing = true; host.ppq = 2;
    plugin.play(test);
    check(until([&] { return !plugin.playback().busy; }, 24000), "Background Signalsmith fit preparation");
    const auto prepared = plugin.playback();
    check(prepared.fitted.existsAsFile() && prepared.fit.tempoApplied && prepared.fit.semitones == 2,
        "Fitted WAV and pitch shift are available");
    auto reader = Library::readerFor(prepared.fitted);
    check(reader && reader->lengthInSamples == roundToInt(8 * 60 / 112. * rate),
        "Fitted WAV contains exact beat length");
    check(reader->metadataValues[WavAudioFormat::acidBeats].getIntValue() == 8 &&
        std::abs(reader->metadataValues[WavAudioFormat::acidTempo].getDoubleValue() - 112) < .001,
        "Fitted WAV includes ACID beat count and BPM");
    {
        Processor odd(&library);
        odd.prepareToPlay(rate, 512);
        Preferences settings; settings.bpm = 140; settings.key = {2,false,1}; settings.meter = {7,8};
        odd.setPreferences(settings);
        auto oddLoop = test;
        oddLoop.file = scratch.getChildFile("Odd fixture.wav");
        oddLoop.features.meter = {7,8};
        oddLoop.features.beats = 3.5;
        oddLoop.duration = 2.1;
        makeWave(oddLoop.file, roundToInt(rate * oddLoop.duration), 261.63);
        oddLoop.hash = SHA256(oddLoop.file).toHexString();
        odd.play(oddLoop);
        check(until([&] { return !odd.playback().busy; }, 12000), "Odd-meter format preview is prepared");
        const auto result = Library::readerFor(odd.playback().fitted);
        check(result && wavMeter(*result) == Meter{7,8} && result->lengthInSamples == 66150 &&
            odd.playback().fit.semitones == 2, "A 7/8 loop retains meter and pitch fit at the exact requested BPM");
    }
    {
        Processor reopened(&library);
        reopened.prepareToPlay(rate, 512);
        reopened.setPreferences(prefs);
        check(reopened.exportFile(test, false) == prepared.fitted &&
            reopened.exportFile(test, true) == prepared.original, "Drag payload reuses the fitted WAV from disk");
    }
    AudioBuffer<float> exported(2, static_cast<int>(reader->lengthInSamples));
    reader->read(&exported, 0, exported.getNumSamples(), 0, true, true);
    int crossings = 0;
    for (int frame = roundToInt(rate * .8); frame < roundToInt(rate * 1.8); ++frame)
        if (exported.getSample(0, frame - 1) < 0 && exported.getSample(0, frame) >= 0) ++crossings;
    check(std::abs(crossings - 294) < 5, "Independent change of pitch to D at 112 BPM");
    auto assertPhase = [&](double position, const char* title) {
        host.ppq = position;
        buffer.clear();
        plugin.processBlock(buffer, midi);
        double diff = 0, power = 0;
        for (int i = 410; i < 1024; ++i) {
            auto beat = position + host.bpm * i / (rate * 60);
            if (host.looping && beat >= host.loopEnd) beat = host.loopStart + std::fmod(beat - host.loopStart, host.loopEnd - host.loopStart);
            const auto frame = static_cast<int>(exported.getNumSamples() * std::fmod(beat, 8.) / 8.);
            const auto wanted = .60f * exported.getSample(0, frame);
            const auto sample = buffer.getSample(0, i);
            diff += (sample - wanted) * (sample - wanted);
            power += wanted * wanted;
        }
        check(plugin.phaseActive() && power > .01 && std::sqrt(diff / power) < .002, title);
    };
    assertPhase(2.0, "Start preview mid-bar and match the actual fitted WAV");
    assertPhase(5.5, "Transport seek keeps project phase");
    host.sendPhase = false;
    host.sendSeconds = true;
    assertPhase(2.25, "Host time keeps the preview on-grid when musical position is missing");
    host.sendPhase = true;
    host.sendSeconds = false;
    host.looping = true;
    host.loopStart = 1.0;
    host.loopEnd = 4.0;
    assertPhase(3.977, "Playlist repeat wraps inside the audio block");
    plugin.setNonRealtime(true);
    buffer.clear(); buffer.setSample(0, 8, .237f);
    plugin.processBlock(buffer, midi);
    check(buffer.getSample(0, 8) == .237f && std::abs(buffer.getMagnitude(0, 1024) - .237f) < .000001f &&
        buffer.getMagnitude(1, 0, 1024) == 0, "Host-marked offline block excludes preview");
    plugin.setNonRealtime(false);
    plugin.stop();
    buffer.clear(); plugin.processBlock(buffer, midi);
    buffer.clear(); plugin.processBlock(buffer, midi);
    check(buffer.getMagnitude(0, 1024) == 0, "Preview stop with fade reaches silence");
    plugin.exportSample(test, true);
    check(until([&] { return plugin.exportFile(test, true).existsAsFile(); }), "Original WAV export");
    check(SHA256(plugin.exportFile(test, true)).toHexString() == test.hash, "Original WAV is byte-for-byte identical");
    check(prepared.fitted.isAChildOf(library.exportDirectory()) && !prepared.fitted.isAChildOf(library.indexFile()) &&
        Library::readerFor(prepared.fitted) != nullptr, "Export is stable and separate from the catalog");
    prefs.speedStep = 1; prefs.manualTranspose = true; prefs.transpose = -3;
    plugin.setPreferences(prefs);
    plugin.play(test);
    check(until([&] { return !plugin.playback().busy; }, 24000), "Prepare a manual speed and pitch variation");
    const auto variation = plugin.playback();
    const auto variantReader = Library::readerFor(variation.fitted);
    check(variantReader && variation.fit.semitones == -3 && variation.fit.projectBeats == 4 &&
        variantReader->lengthInSamples == roundToInt(4 * 60 / 112. * rate),
        "Double-speed fitted variant retains grid and uses manual semitones");
    buffer.clear(); plugin.processBlock(buffer, midi);
    plugin.exportSample(kicks.front(), true);
    check(until([&] { return plugin.exportFile(kicks.front(), true).existsAsFile(); }) && plugin.playback().hash == test.hash &&
        plugin.playback().active, "Preparing another original WAV leaves the active preview running");

    Processor browser(&library);
    auto endpoint = std::make_unique<Processor>(&library);
    Fixture bridgeTransport;
    bridgeTransport.playing = false;
    endpoint->setPlayHead(&bridgeTransport);
    endpoint->prepareToPlay(rate, 1024);
    endpoint->updateTrackProperties({String("Fixture mixer"), std::nullopt});
    buffer.clear(); endpoint->processBlock(buffer, midi);
    const auto bridgeDirectory = scratch.getChildFile("bridge");
    endpoint->enableHostBridge(bridgeDirectory);
    browser.enableDesktopBridge(bridgeDirectory);
    check(browser.bridgeAvailable() && until([&] { return browser.bridgeConnected() && endpoint->bridgeConnected(); }),
        "Desktop and mixer negotiate the localhost session");
    check(browser.trackName() == "Fixture mixer" && browser.bridgeEndpoints().size() == 1 && browser.project().bpm == 140,
        "Desktop receives the mixer name and BPM");
    auto stale = browser.preferences();
    stale.bpm = 112; stale.key = {3, true, 1}; stale.sync = stale.pitch = false;
    stale.speedStep = -1; stale.manualTranspose = true; stale.transpose = -4;
    browser.setPreferences(stale);
    endpoint->setPreferences(stale);
    browser.startProjectAnalysis();
    check(until([&] { return browser.captureStatus() == CaptureState::waiting; }), "Desktop can arm the mixer's live capture");
    bridgeTransport.playing = true;
    bridgeTransport.ppq = 2.;
    buffer.clear(); endpoint->processBlock(buffer, midi);
    check(endpoint->captureStatus() == CaptureState::waiting, "Project capture skips the incomplete first bar");
    bridgeTransport.ppq = 4.;
    check(feed(*endpoint, bridgeTransport, 6, true, false, false) == CaptureState::complete &&
        until([&] { return browser.captureStatus() == CaptureState::complete; }) && browser.project().key.root == 6 &&
        std::abs(browser.project().features.timelineBeat - 4.) < .001,
        "Eight-bar capture and harmonic features return from the mixer");
    check(browser.preferences().sync && browser.preferences().pitch && !browser.preferences().manualTranspose &&
        browser.preferences().speedStep == 0 && endpoint->preferences().bpm == 0 && browser.project().bpm == 140,
        "Project analysis restores automatic fit and replaces saved manual values");
    browser.play(kicks.front());
    check(until([&] { return endpoint->playback().hash == kicks.front().hash && !endpoint->playback().busy; }),
        "A desktop preview command resolves the same sample on the mixer");
    buffer.clear(); endpoint->processBlock(buffer, midi);
    check(buffer.getMagnitude(0, buffer.getNumSamples()) > .005f &&
        until([&] { return browser.playback().active && browser.exportFile(kicks.front(), true).existsAsFile(); }),
        "Preview audio is on the mixer output and the desktop sees the same file");
    browser.stop();
    check(until([&] { return !browser.playback().active; }), "Desktop stop is forwarded to the mixer");
    auto onlineSample = describedLoops.front();
    onlineSample.hash = String::repeatedString("a3", 32);
    onlineSample.file = library.onlinePreviewDirectory().getChildFile(onlineSample.hash + ".wav");
    makeWave(onlineSample.file, roundToInt(rate * onlineSample.duration), 330.);
    check(onlineSample.file.existsAsFile(), "Fixture provides a transient online sound outside the library");
    const auto onlineFit = browser.previewFit(onlineSample);
    check(onlineFit.tempoApplied && std::abs(onlineFit.phaseAnchor - 4.) < .001 && browser.canPlayOnline() &&
        browser.playOnline(onlineSample) && until([&] { return endpoint->playback().hash == onlineSample.hash && !endpoint->playback().busy; }),
        "Online preview uses the same fit and project origin through the bridge");
    bridgeTransport.ppq = onlineFit.phaseAnchor + onlineFit.projectBeats * .37;
    buffer.clear(); endpoint->processBlock(buffer, midi);
    check(endpoint->phaseActive() && std::abs(endpoint->previewProgress() - .37f) < .02f &&
        buffer.getMagnitude(0, buffer.getNumSamples()) > .001f && !endpoint->playback().fitted.existsAsFile(),
        "Online loop starts at transport phase and keeps preview output out of the library");
    browser.pausePreview(onlineSample.hash, true);
    check(until([&] { return endpoint->playback().paused; }), "Pause passes from the catalog player to the mixer");
    buffer.clear(); endpoint->processBlock(buffer, midi);
    check(buffer.getMagnitude(0, buffer.getNumSamples()) == 0.f &&
        until([&] { return browser.playback().paused; }), "A paused preview makes no sound");
    browser.seekPreview(onlineSample.hash, .61);
    check(until([&] { buffer.clear(); endpoint->processBlock(buffer, midi); return std::abs(endpoint->previewProgress() - .61f) < .005f; }),
        "The online playhead seeks while paused");
    browser.pausePreview(onlineSample.hash, false);
    check(until([&] { return !endpoint->playback().paused; }), "Resume keeps the prepared audio and seek position");
    buffer.clear(); endpoint->processBlock(buffer, midi);
    check(std::abs(endpoint->previewProgress() - .61f) < .02f && buffer.getMagnitude(0, buffer.getNumSamples()) > .001f,
        "Resumed online preview is audible at the requested position");
    browser.stop();
    endpoint.reset();
    check(until([&] { return !browser.bridgeConnected(); }), "Closing the mixer falls back to local use");
    plugin.setPreferences({});
    plugin.generateVariations(describedLoops.front());
    Query created; created.source = "Created";
    check(until([&] { return plugin.variationsStatus().count == 5 && library.search(created).size() == 5; }, 30000),
        "Five distinct local variations are saved and indexed");
    const auto variants = library.search(created);
    check(std::all_of(variants.begin(), variants.end(), [&](const auto& variant) {
        return variant.license == "CC0-1.0" && variant.author == describedLoops.front().author && variant.file.existsAsFile();
    }), "Variation provenance and CC0 license persist in the library");
    return 0;
}

int sampleImport() {
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("vtakt-import-", "", false);
    check(scratch.createDirectory().wasOk(), "Automatic import test folder");
    struct Scratch { File path; ~Scratch() { path.deleteRecursively(); } } cleanup{scratch};
    const auto samples = scratch.getChildFile("My Samples");
    const auto kick = samples.getChildFile("Pack/Drums/Kicks/Hit 1.wav");
    const auto guitar = samples.getChildFile("New Bank/Guitars/Electric/Phrase loop 128bpm Am.wav");
    const auto midiFile = samples.getChildFile("New Bank/MIDI/Chords.midi");
    makeWave(kick, roundToInt(rate * .4), 110);
    check(guitar.getParentDirectory().createDirectory().wasOk(), "Instrument folders exist");
    const auto index = scratch.getChildFile("Index");
    {
        Library previous(index, {});
        previous.addFolder(samples);
        check(until([&] { return previous.search({}).size() == 1; }), "Seed catalog from a previously connected folder");
    }
    check(index.getChildFile("existing-banks-v1.json").deleteFile(), "Simulate an index created before bank grouping");
    Library library(index, {}, samples);
    library.startSampleImport();

    Query kicks, guitars;
    kicks.instrument = "drums"; kicks.drumRole = "kick";
    guitars.instrument = "guitars";
    guitars.minBpm = 127; guitars.maxBpm = 129;
    guitars.key = {9, true, 1};
    const auto started = Time::getMillisecondCounterHiRes();
    int step = 0;
    String guitarHash;
    std::exception_ptr issue;
    std::function<void()> tick;
    tick = [&] {
        try {
            if (Time::getMillisecondCounterHiRes() - started > 24000)
                throw std::runtime_error("Automatic import timed out at step " + std::to_string(step));
            const auto hits = library.search(kicks);
            if (step == 0 && !hits.empty()) {
                check(hits.size() == 1 && hits.front().file == kick && !hits.front().missing,
                    "Initial import assigns drum roles from parent folders");
                check(!library.isNewBank(samples, samples.getChildFile("Pack")) &&
                      library.isNewBank(samples, samples.getChildFile("New Bank")),
                    "Only freshly added whole folders are grouped after migrating an existing library");
                makeWave(guitar, roundToInt(rate * 3.75), 9, true);
                check(midiFile.getParentDirectory().createDirectory().wasOk(), "MIDI fixture folder");
                MidiMessageSequence notes;
                notes.addEvent(MidiMessage::tempoMetaEvent(500000));
                notes.addEvent(MidiMessage::keySignatureMetaEvent(2, false));
                notes.addEvent(MidiMessage::timeSignatureMetaEvent(6, 8));
                notes.addEvent(MidiMessage::noteOn(1, 62, static_cast<uint8>(100)), 0);
                notes.addEvent(MidiMessage::noteOff(1, 62), 480);
                MidiFile midi;
                midi.setTicksPerQuarterNote(480);
                midi.addTrack(notes);
                FileOutputStream output(midiFile);
                check(output.openedOk() && midi.writeTo(output), "Create a mixed audio and MIDI bank");
                ++step;
            } else if (step == 1) {
                const auto found = library.search(guitars);
                const auto importedMidi = library.importedMidi();
                if (!found.empty() && !importedMidi.empty()) {
                    check(found.size() == 1 && found.front().file == guitar && found.front().loop() &&
                        !found.front().missing, "New file imports automatically with instrument, BPM and key");
                    check(importedMidi.size() == 1 && importedMidi[0].file == midiFile &&
                        importedMidi[0].bank == "New Bank" && importedMidi[0].folder == "MIDI" &&
                        std::abs(importedMidi[0].bpm - 120) < .001 && importedMidi[0].key.root == 2 &&
                        importedMidi[0].pattern.startsWith("M") && importedMidi[0].meter == Meter{6,8},
                        "MIDI in a mixed-format bank is indexed with its nested folder, tempo and key");
                    FileInputStream stream(midiFile);
                    const auto preview = inspectMidi(stream);
                    check(preview.totalNotes == 1 && preview.notes.front().pitch == 62 &&
                        std::abs(preview.notes.front().duration - .5) < .001,
                        "MIDI preview preserves note position, duration and pitch");
                    guitarHash = found.front().hash;
                    check(guitar.deleteFile(), "Removing an imported test file from the folder");
                    check(midiFile.deleteFile(), "Remove MIDI from the isolated input folder");
                    ++step;
                }
            } else if (step == 2) {
                const auto entry = library.findSample(guitarHash);
                if (entry && entry->missing && library.importedMidi().empty()) {
                    check(kick.existsAsFile() && hits.size() == 1 && !hits.front().missing,
                        "Removing a file updates the catalog and leaves other samples in place");
                    MessageManager::getInstance()->stopDispatchLoop();
                    return;
                }
            }
            Timer::callAfterDelay(100, tick);
        } catch (...) {
            issue = std::current_exception();
            MessageManager::getInstance()->stopDispatchLoop();
        }
    };
    Timer::callAfterDelay(100, tick);
    MessageManager::getInstance()->runDispatchLoop();
    if (issue) std::rethrow_exception(issue);
    return 0;
}

int snapshots(const File& bank, const File& out) {
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("vtakt-ui-", "", false);
    if (scratch.createDirectory().failed() || out.createDirectory().failed()) throw std::runtime_error("screenshot folders");
    struct Scratch { File path; ~Scratch() { path.deleteRecursively(); } } cleanup{scratch};
    Library library(scratch, bank);
    const auto count = static_cast<size_t>(JSON::parse(bank.getChildFile("manifest.json"))["samples"].size());
    if (!until([&] { return count && library.search({}).size() == count; }, 25000))
        throw std::runtime_error("preview bank");
    Processor plugin(&library);
    plugin.enableDesktopBridge(scratch);
    plugin.prepareToPlay(rate, 512);
    std::unique_ptr<AudioProcessorEditor> editor(plugin.createEditorIfNeeded());
    if (!editor) throw std::runtime_error("editor");
    editor->setVisible(true);
    auto* list = dynamic_cast<ListBox*>(editor->findChildWithID("sample-list"));
    auto* search = dynamic_cast<TextEditor*>(editor->findChildWithID("sample-search"));
    auto* play = dynamic_cast<Button*>(editor->findChildWithID("sample-preview"));
    auto* empty = dynamic_cast<TextButton*>(editor->findChildWithID("empty-action"));
    check(list && search && play && empty, "UI controls are discoverable");
    const auto rowButton = [list](const String& id) {
        auto* row = list->getComponentForRowNumber(0);
        return row ? dynamic_cast<Button*>(row->findChildWithID(id)) : nullptr;
    };
    const auto findButton = [](Component& parent, const String& label, auto&& recurse) -> TextButton* {
        for (auto* child : parent.getChildren()) {
            if (auto* button = dynamic_cast<TextButton*>(child); button && button->getButtonText() == label && child->isVisible())
                return button;
            if (auto* nested = recurse(*child, label, recurse)) return nested;
        }
        return nullptr;
    };
    PNGImageFormat png;
    auto save = [&](const String& name, float scale = 1.f) {
        const auto bounds = editor->getLocalBounds();
        const auto file = out.getChildFile(name);
        auto stream = file.createOutputStream();
        if (!stream || !stream->setPosition(0) || stream->truncate().failed() ||
            !png.writeImageToStream(editor->createComponentSnapshot(bounds, true, scale), *stream))
            throw std::runtime_error("screenshot");
    };

    int step = 0;
    std::exception_ptr issue;
    AudioBuffer<float> block(2, 512);
    MidiBuffer midi;
    const auto started = Time::getMillisecondCounterHiRes();
    String savedName;
    auto pump = Timer::callAfterDelay;
    std::function<void()> tick;
    tick = [&] {
        try {
            if (Time::getMillisecondCounterHiRes() - started > 28000.) {
                const auto p = plugin.playback();
                throw std::runtime_error("UI state " + std::to_string(step) + " timed out, preview=" + p.name.toStdString()
                    + ", error=" + p.error.toStdString() + ", active=" + std::to_string(p.active) + ", busy=" +
                    std::to_string(p.busy) + ", selected=" + std::to_string(list->getSelectedRow()) + ", button=" +
                    play->getTitle().toStdString());
            }
            const auto rows = static_cast<size_t>(list->getModel()->getNumRows());
            if (step == 0 && rows == count && play->isEnabled()) {
                check(rowButton("transfer-fitted") && rowButton("row-favorite") && !empty->isVisible(),
                    "A first-time user can see preview, favorite and transfer");
                check(search->getX() == list->getX(), "Search and catalog share their left alignment");
                check(findButton(*editor, String::fromUTF8("Анализ проекта"), findButton) &&
                    editor->findChildWithID("project-analysis") && editor->findChildWithID("connection"),
                    "One project analysis action is visible");
                for (const auto scale : {1.f, 1.25f, 1.5f})
                    save("ui-" + String(roundToInt(100 * scale)) + ".png", scale);
                play->triggerClick();
                ++step;
            } else if (step == 1) {
                block.clear(); plugin.processBlock(block, midi);
                if (plugin.playback().active && play->getTitle() == String::fromUTF8("Остановить")) {
                    check(block.getMagnitude(0, block.getNumSamples()) > 0, "The preview action plays the selected sample");
                    play->triggerClick();
                    ++step;
                }
            } else if (step == 2 && !plugin.playback().active && !plugin.playback().busy) {
                check(play->getTitle() == String::fromUTF8("Остановить") || play->getTitle() == String::fromUTF8("Прослушать"),
                    "The selected sample can be stopped");
                search->setText("Kenya Kalimba", true);
                ++step;
            } else if (step == 3 && rows > 0 && rows < count) {
                auto* like = rowButton("row-favorite");
                check(play->isEnabled() && like && !empty->isVisible(), "A search keeps matching sample actions available");
                savedName = list->getComponentForRowNumber(0)->getTitle();
                like->triggerClick();
                ++step;
            } else if (step == 4 && rowButton("row-favorite") && rowButton("row-favorite")->getToggleState()) {
                check(!plugin.playback().active && !plugin.playback().busy, "Saving a sample does not start playback");
                search->setText("zzzzzzz-no-such-sample", true);
                ++step;
            } else if (step == 5 && rows == 0 && empty->isVisible()) {
                check(!play->isEnabled(), "Empty search offers recovery and disables playback");
                check(editor->getComponentAt(empty->getBounds().getCentre()) == empty,
                    "The reset control receives clicks above the empty list");
                save("ui-empty.png");
                empty->triggerClick();
                ++step;
            } else if (step == 6 && rows == count && play->isEnabled()) {
                check(search->getText().isEmpty() && !empty->isVisible(), "Clear search returns to the catalog");
                editor->setSize(928, 624);
                list->scrollToEnsureRowIsOnscreen(0);
                auto* transfer = rowButton("transfer-fitted");
                check(transfer != nullptr, "Transfer is available at minimum window size");
                const auto transferBounds = editor->getLocalArea(transfer, transfer->getLocalBounds());
                check(list->getBounds().contains(transferBounds) && !transferBounds.intersects(play->getBounds()),
                    "Sample actions fit at minimum window size");
                save("ui-compact.png");
                auto prefs = plugin.preferences();
                prefs.english = true; plugin.setPreferences(prefs);
                ++step;
            } else if (step == 7 && play->getTitle() == "Play") {
                editor->setSize(1088, 704);
                save("ui-en.png");
                auto* keyFilter = findButton(*editor, "Key", findButton);
                check(keyFilter != nullptr, "Key is a filter in the catalog");
                keyFilter->triggerClick();
                ++step;
            } else if (step == 8) {
                if (auto* minor = findButton(*editor, "Minor", findButton)) {
                    minor->triggerClick();
                    ++step;
                }
            } else if (step == 9) {
                if (auto* apply = findButton(*editor, "Apply", findButton)) {
                    save("ui-key-filter.png");
                    apply->triggerClick();
                    ++step;
                }
            } else if (step == 10 && rows > 0 && rows < count && findButton(*editor, "Minor", findButton)) {
                search->setText("Kenya", true);
                findButton(*editor, "Favorites", findButton)->triggerClick();
                ++step;
            } else if (step == 11 && rows == 1 && rowButton("row-favorite") && rowButton("row-favorite")->getToggleState()
                && list->getComponentForRowNumber(0)->getTitle() == savedName) {
                check(search->getText().isEmpty() && findButton(*editor, "Key", findButton) != nullptr &&
                    findButton(*editor, "BPM", findButton) != nullptr, "Favorites has its own filters");
                save("ui-favorites.png");
                findButton(*editor, "Instruments", findButton)->triggerClick();
                ++step;
            } else if (step == 12 && !list->isVisible()) {
                check(findButton(*editor, "Back to samples", findButton) != nullptr, "The instrument browser has a way back");
                auto* drums = findButton(*editor, "All Drums", findButton);
                check(drums != nullptr, "The instrument browser offers real filters");
                save("ui-instruments.png");
                drums->triggerClick();
                ++step;
            } else if (step == 13 && list->isVisible() && rows == 0 && empty->isVisible()) {
                check(findButton(*editor, "Drums", findButton) != nullptr, "An instrument filter narrows the favorites list");
                empty->triggerClick();
                ++step;
            } else if (step == 14 && rows == 1 && rowButton("row-favorite")) {
                check(list->getComponentForRowNumber(0)->getTitle() == savedName, "Reset returns to saved sounds");
                rowButton("row-favorite")->triggerClick();
                ++step;
            } else if (step == 15 && rows == 0 && empty->isVisible()) {
                check(library.search(Query{.favorites = true}).empty(), "Removing a heart persists in the library");
                MessageManager::getInstance()->stopDispatchLoop();
                return;
            }
            pump(60, tick);
        } catch (...) {
            issue = std::current_exception();
            MessageManager::getInstance()->stopDispatchLoop();
        }
    };
    pump(60, tick);
    MessageManager::getInstance()->runDispatchLoop();
    if (issue) std::rethrow_exception(issue);
    return 0;
}

int blindAudition(const File& bank, const File& out) {
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("vtakt-audition-", "", false);
    if (scratch.createDirectory().failed() || out.createDirectory().failed()) throw std::runtime_error("audition folders");
    struct Scratch { File path; ~Scratch() { path.deleteRecursively(); } } cleanup{scratch};
    Library library(scratch, bank);
    const auto count = static_cast<size_t>(JSON::parse(bank.getChildFile("manifest.json"))["samples"].size());
    if (!until([&] { return count && library.search({}).size() == count; }, 25000))
        throw std::runtime_error("audition bank");
    WavAudioFormat format;
    auto save = [&](const String& name, const AudioBuffer<float>& playback) {
        std::unique_ptr<OutputStream> file = out.getChildFile(name).createOutputStream();
        if (!file) throw std::runtime_error("audition file");
        auto writer = format.createWriterFor(file, AudioFormatWriterOptions{}.withBitsPerSample(16).withSampleRate(16000).withNumChannels(1));
        if (!writer || !writer->writeFromAudioSampleBuffer(playback, 0, playback.getNumSamples())) throw std::runtime_error("audition writer");
    };
    Processor plugin(&library);
    Fixture host;
    plugin.setPlayHead(&host);
    plugin.prepareToPlay(rate, 1024);
    const auto mixRate = 16000.;
    const int section = roundToInt(4 * 60. / 140 * mixRate), gap = roundToInt(.26 * mixRate);
    const auto total = (section + gap) * 6;
    for (const bool minor : {true,false}) {
        plugin.startCapture();
        host.ppq = 0;
        if (feed(plugin, host, minor ? 6 : 0, minor, false, false) != CaptureState::complete)
            throw std::runtime_error("audition capture");
        const auto p = plugin.project();
        Query q; q.category = "melody"; q.kind = "loop";
        const auto offers = rank(library.search(q), p);
        AudioBuffer<float> mix(1, total);
        mix.clear();
        for (int i = 0; i < section; ++i) {
            const auto time = i / mixRate;
            const auto lead = chordSample(time, 140, minor ? 9 : 3, minor);
            mix.setSample(0, i, 1.15f * lead);
        }
        for (int s = 0; s < 5; ++s) {
            auto sample = offers[s].sample;
            plugin.play(sample);
            if (!until([&] { return !plugin.playback().busy; }, 15000)) throw std::runtime_error("audition prepare");
            auto file = Library::readerFor(plugin.playback().fitted);
            if (!file) throw std::runtime_error("audition fitted file");
            const int length = std::min(static_cast<int>(file->lengthInSamples), roundToInt(file->sampleRate * section / mixRate));
            AudioBuffer<float> source(2, length);
            file->read(&source, 0, length, 0, true, true);
            for (int i = 0; i < section; ++i) {
                const int at = std::min(length - 1, static_cast<int>(i * file->sampleRate / mixRate));
                const auto time = i / mixRate;
                const auto lead = chordSample(time, 140, minor ? 9 : 3, minor);
                const auto layer = .5f * (source.getSample(0, at) + source.getSample(1, at));
                const auto fade = std::min({1.f, float(i) / 160, float(section - i) / 180.f});
                mix.setSample(0, (s + 1) * (section + gap) + i, fade * (1.15f * lead + .52f * layer));
            }
        }
        save(minor ? "blind-A.wav" : "blind-B.wav", mix);
    }
    const std::array<String, 7> excerpts{"Jazz Kick Tight", "Snare Center", "Punch Kick", "Bass Note A1",
        "Glockenspiel C5", "Polar Air", "Air Sweep"};
    AudioBuffer<float> all(1, 20000 * static_cast<int>(excerpts.size()));
    all.clear();
    int item = 0;
    for (const auto& name : excerpts) {
        Query q; q.text = name;
        const auto matches = library.search(q);
        if (matches.empty()) throw std::runtime_error(("audition sample " + name).toStdString());
        auto reader = Library::readerFor(matches.front().file);
        const auto length = std::min(static_cast<int>(reader->sampleRate * 1.04), static_cast<int>(reader->lengthInSamples));
        AudioBuffer<float> source(2, length);
        reader->read(&source, 0, length, 0, true, true);
        auto level = std::max(.08f, source.getMagnitude(0, length));
        for (int i = 0; i < 16760; ++i) {
            const auto at = static_cast<int>(i * reader->sampleRate / mixRate);
            if (at >= length) break;
            const auto fade = std::min(1.f, float(length - at) / float(reader->sampleRate * .034));
            all.setSample(0, item * 20000 + i, .67f * fade * .5f * (source.getSample(0, at) + source.getSample(1, at)) / level);
        }
        ++item;
    }
    save("categories.wav", all);
    return 0;
}
}

int main(int argc, char** argv) {
    try {
        const juce::ScopedJuceInitialiser_GUI juceRuntime;
        if (argc == 2 && std::string(argv[1]) == "--sample-import") return sampleImport();
        if (argc == 3 && (std::string(argv[1]) == "--prime" || std::string(argv[1]) == "--ensure-bank-cache")) {
            const auto directory = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[2]));
            if (std::string(argv[1]) == "--ensure-bank-cache" && vt::Library::hasCurrentBankFeatureCache(directory)) return 0;
            const auto content = vt::Library::bankFeatureCache(directory);
            if (!directory.getChildFile("features.json").replaceWithText(juce::JSON::toString(content, true))) return 2;
            std::cout << "Verified every bank SHA-256 and wrote feature cache.\n";
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--fixtures") {
            const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[2]));
            const int length = juce::roundToInt(8 * 4 * 60. / 140. * rate);
            makeWave(dir.getChildFile("Demo C major 140bpm.wav"), length, 0, true);
            makeWave(dir.getChildFile("Demo F sharp minor 140bpm.wav"), length, 6, true);
            std::cout << "Wrote FL Studio fixtures.\n";
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--snapshots") {
            const auto directory = juce::File::getCurrentWorkingDirectory();
            return snapshots(directory.getChildFile(juce::String::fromUTF8(argv[2])),
                directory.getChildFile(juce::String::fromUTF8(argv[3])));
        }
        if (argc == 4 && std::string(argv[1]) == "--audition") {
            const auto directory = juce::File::getCurrentWorkingDirectory();
            return blindAudition(directory.getChildFile(juce::String::fromUTF8(argv[2])),
                directory.getChildFile(juce::String::fromUTF8(argv[3])));
        }
        const auto bank = juce::File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? juce::String::fromUTF8(argv[1]) : "Bank");
        return run(bank);
    } catch (const std::exception& e) {
        std::cerr << "FAIL  " << e.what() << '\n';
        return 1;
    }
}
