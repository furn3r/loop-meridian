#include "Freesound.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

namespace vt {
namespace {
constexpr int pageSize = 40;
constexpr int previewLimit = 8 * 1024 * 1024;

bool validPreview(const juce::String& url) {
    return url.startsWith("https://cdn.freesound.org/previews/") ||
        url.startsWith("https://freesound.org/data/previews/");
}

juce::String previewUrl(const juce::var& previews, const char* hq, const char* lq) {
    for (const auto* field : {hq, lq}) {
        const auto url = previews[field].toString();
        if (validPreview(url)) return url;
    }
    return {};
}

using juce::String;
struct Facet { const char* name; const char* filter; };
constexpr Facet instruments[] {
    {"g:drums", "tag:(drum OR drums OR kick OR snare OR percussion OR \"drum-loop\")"},
    {"Kick", "tag:(kick OR kickdrum OR \"kick-drum\")"},
    {"Snare", "tag:(snare OR \"snare-drum\" OR rimshot)"},
    {"Clap", "tag:(clap OR claps OR handclap)"},
    {"Hi-Hat", "tag:(hihat OR \"hi-hat\" OR hats)"},
    {"Drum Loops", "tag:(drum OR drums OR percussion OR breakbeat) tag:(loop OR \"drum-loop\" OR \"percussion-loop\" OR breakbeat)"},
    {"Percussion", "tag:(percussion OR shaker OR conga OR tambourine)"},
    {"g:melody", "tag:(melody OR melodic OR chord OR guitar OR piano OR strings OR keys OR kalimba)"},
    {"Guitars", "tag:(guitar OR guitars OR \"electric-guitar\" OR \"acoustic-guitar\" OR ukulele)"},
    {"Keys", "tag:(piano OR keys OR rhodes OR organ OR keyboard)"},
    {"Strings", "tag:(strings OR violin OR viola OR cello OR harp OR fiddle)"},
    {"Mallets", "tag:(mallets OR kalimba OR marimba OR glockenspiel OR vibraphone OR xylophone)"},
    {"g:bass", "tag:(bass OR synth OR 808 OR subbass OR synthesizer)"},
    {"Synths", "tag:(synth OR synthesizer OR synths)"},
    {"Bass", "tag:(bass OR subbass OR \"sub-bass\" OR 808 OR \"bass-guitar\")"},
    {"g:fx", "tag:(vocals OR vocal OR choir OR fx OR sfx OR texture OR soundscape OR drone)"},
    {"Vocals", "tag:(vocal OR vocals OR singing OR choir OR acapella OR \"a-cappella\")"},
    {"Textures", "tag:(texture OR drone OR soundscape OR ambience)"},
    {"FX", "tag:(fx OR sfx OR riser OR impact OR sweep OR \"sound-effect\")"}
};

String searchGenreFilter(const String& selected) {
    if (selected.isEmpty()) return {};
    juce::StringArray aliases;
    for (const auto& genre : genreDefinitions()) {
        if (selected != genre.label && selected != genre.parent && selected != "family:" + String(genre.family)) continue;
        for (const auto* alias : genre.aliases)
            aliases.addIfNotAlreadyThere("\"" + String::fromUTF8(alias).replaceCharacter(' ', '-') + "\"");
    }
    return aliases.isEmpty() ? String{} : "tag:(" + aliases.joinIntoString(" OR ") + ")";
}

String searchKeyFilter(const String& key) {
    if (!key.containsChar(':')) return {};
    const auto mode = key.upToFirstOccurrenceOf(":", false, false);
    auto note = key.fromFirstOccurrenceOf(":", false, false);
    if (note == "Eb") note = "D#";
    if (note == "Ab") note = "G#";
    if (note == "Bb") note = "A#";
    const juce::StringArray notes{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    const auto pitch = notes.indexOf(note);
    if (pitch < 0) return {};
    if (mode == "major" || mode == "minor") return "tonality:\"" + note + " " + mode + "\" tonality_confidence:[0.5 TO *]";
    if (mode != "note") return {};
    juce::StringArray pitches;
    for (int midi = pitch; midi <= 127; midi += 12) pitches.add(String(midi));
    return "note_midi:(" + pitches.joinIntoString(" OR ") + ") note_confidence:[0.6 TO *]";
}
}

bool isCC0(juce::String license) {
    license = license.trim().toLowerCase().trimCharactersAtEnd("/");
    return license == "creative commons 0" ||
        license == "https://creativecommons.org/publicdomain/zero/1.0" ||
        license == "http://creativecommons.org/publicdomain/zero/1.0";
}

std::vector<FreeSoundEntry> cc0Sounds(const juce::var& reply) {
    std::vector<FreeSoundEntry> output;
    const auto list = reply["results"];
    if (const auto* results = list.getArray()) {
        for (const auto& entry : *results) {
            const auto id = static_cast<juce::int64>(entry["id"]);
            if (id > 0 && isCC0(entry["license"].toString()) && output.size() < pageSize) {
                const auto previews = entry["previews"];
                juce::StringArray tags;
                const auto tagList = entry["tags"];
                if (const auto* raw = tagList.getArray())
                    for (int i = 0; i < std::min(raw->size(), 20); ++i) tags.add((*raw)[i].toString().substring(0, 40));
                const auto tempo = static_cast<double>(entry["bpm"]);
                const bool taggedLoop = tags.contains("loop", true) || tags.contains("drum-loop", true);
                const bool single = static_cast<bool>(entry["single_event"]);
                const auto note = static_cast<int>(entry.getProperty("note_midi", -1));
                output.push_back({id, entry["name"].toString().substring(0, 100), entry["username"].toString().substring(0, 60),
                    previewUrl(previews, "preview-hq-mp3", "preview-lq-mp3"), previewUrl(previews, "preview-hq-ogg", "preview-lq-ogg"),
                    tags.joinIntoString(" "), static_cast<double>(entry["tonality_confidence"]) >= .50
                        ? entry["tonality"].toString().substring(0, 20) : juce::String{},
                    static_cast<double>(entry["duration"]), tempo >= 30 && tempo <= 300 &&
                        static_cast<double>(entry["bpm_confidence"]) >= .45 ? tempo : 0,
                    taggedLoop || (static_cast<bool>(entry["loopable"]) && !single),
                    entry["category_code"].toString().substring(0, 16), previewUrl(previews, "preview-lq-ogg", "preview-hq-ogg"),
                    entry["pack"].toString().substring(0, 240),
                    note >= 0 && note <= 127 && static_cast<double>(entry["note_confidence"]) >= .60 ? note : -1, single});
            }
        }
    }
    return output;
}

FreeSoundResult searchFreesound(const juce::String& text, const juce::String& token, int page, double projectBpm,
                                const FreeSoundFilters& selected) {
    if (token.length() < 8 || token.length() > 160 ||
        !token.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_."))
        return {{}, FreeSoundResult::auth};
    String filter = "license:\"Creative Commons 0\"";
    int low = 30, high = 300;
    const bool manualTempo = selected.minBpm >= 30 && selected.minBpm <= selected.maxBpm && selected.maxBpm <= 300;
    const bool matching = selected.sort == "match" || selected.sort == "project_bpm" || selected.sort == "project_key";
    const bool hasProjectTempo = std::isfinite(projectBpm) && projectBpm >= 30 && projectBpm <= 300;
    const bool nearTempo = hasProjectTempo && !matching;
    if (manualTempo) { low = selected.minBpm; high = selected.maxBpm; }
    if (nearTempo) {
        low = std::max(low, juce::roundToInt(projectBpm * .92));
        high = std::min(high, juce::roundToInt(projectBpm * 1.08));
    }
    if (low > high) return {};
    if (manualTempo || nearTempo) filter += " bpm:[" + String(low) + " TO " + String(high) + "] bpm_confidence:[0.45 TO *]";
    for (const auto& facet : instruments) if (selected.instrument == facet.name) { filter += " " + String(facet.filter); break; }
    if (const auto genre = searchGenreFilter(selected.genre); genre.isNotEmpty()) filter += " " + genre;
    if (selected.minDuration > 0 || selected.maxDuration > 0) {
        const auto min = String(juce::jlimit(0, 120, selected.minDuration));
        const auto max = selected.maxDuration > 0 ? String(juce::jlimit(1, 120, selected.maxDuration)) : "*";
        filter += " duration:[" + min + " TO " + max + "]";
    }
    if (selected.kind == "loop") filter += " tag:(loop OR \"drum-loop\" OR \"seamless-loop\" OR \"percussion-loop\" OR \"music-loop\")";
    if (selected.kind == "shot") filter += " single_event:true";
    if (selected.kind == "texture") filter += " tag:(texture OR drone OR soundscape OR ambience)";
    if (const auto key = searchKeyFilter(selected.key); key.isNotEmpty()) filter += " " + key;
    String sort = "score";
    if (selected.sort == "popular") sort = "downloads_desc";
    else if (selected.sort == "newest") sort = "created_desc";
    else if (selected.sort == "duration_asc" || selected.sort == "duration_desc") sort = selected.sort;
    else if (selected.sort == "bpm_asc") sort = "bpm:30";
    else if (selected.sort == "bpm_desc") sort = "bpm:300";
    else if (matching && hasProjectTempo) sort = "bpm:" + String(projectBpm, 1);
    const auto fetchPage = [&](const String& queryFilter, int number) -> FreeSoundResult {
        using Clock = std::chrono::steady_clock;
        static std::mutex requestGate;
        static Clock::time_point nextRequest;
        {
            std::lock_guard lock(requestGate);
            std::this_thread::sleep_until(nextRequest);
            nextRequest = Clock::now() + std::chrono::milliseconds(1100);
        }
        const auto endpoint = juce::URL("https://freesound.org/apiv2/search/")
            .withParameter("query", text.substring(0, 100)).withParameter("filter", queryFilter)
            .withParameter("fields", "id,name,username,license,previews,duration,tags,bpm,bpm_confidence,tonality,tonality_confidence,category_code,note_midi,note_confidence,loopable,single_event,pack")
            .withParameter("sort", sort).withParameter("page", String(number)).withParameter("page_size", String(pageSize));
        int status = 0;
        const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withExtraHeaders("Authorization: Token " + token + "\r\nAccept: application/json\r\n")
            .withConnectionTimeoutMs(5000).withNumRedirectsToFollow(0).withStatusCode(&status);
        auto stream = endpoint.createInputStream(options);
        if (status == 401 || status == 403) return {{}, FreeSoundResult::auth};
        if (status == 429) return {{}, FreeSoundResult::slow};
        if (!stream || status < 200 || status >= 300) return {{}, FreeSoundResult::connection};
        juce::MemoryBlock body;
        stream->readIntoMemoryBlock(body, 256 * 1024);
        if (body.getSize() >= 256 * 1024) return {{}, FreeSoundResult::connection};
        const auto document = juce::JSON::parse(body.toString());
        if (!document.isObject() || !document["results"].isArray()) return {{}, FreeSoundResult::connection};
        return {cc0Sounds(document), FreeSoundResult::none, static_cast<int>(document["count"]),
            document["next"].toString().startsWith("https://")};
    };

    return fetchPage(filter, juce::jlimit(1, 100000, page));
}

juce::MemoryBlock downloadFreesoundPreview(const juce::String& url) {
    if (!validPreview(url)) return {};
    int status = 0;
    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withConnectionTimeoutMs(5000).withNumRedirectsToFollow(0).withStatusCode(&status);
    auto stream = juce::URL(url).createInputStream(options);
    if (!stream || status != 200 || stream->getTotalLength() > previewLimit) return {};
    juce::MemoryBlock bytes;
    stream->readIntoMemoryBlock(bytes, previewLimit);
    if (bytes.getSize() >= previewLimit) return {};
    return bytes;
}

Sample freesoundMetadata(const FreeSoundEntry& sound, const Features& measured) {
    Sample sample;
    sample.name = sound.name;
    sample.source = "Freesound";
    if (sound.pack.isNotEmpty()) sample.group = "freesound-pack:" + sound.pack;
    sample.tags = sound.tags;
    sample.duration = sound.duration;
    sample.category = guessCategory(sample.name + " " + sample.tags);
    const bool taggedInstrument = matchesInstrument(sample, "guitars") || matchesInstrument(sample, "keys") ||
        matchesInstrument(sample, "strings") || matchesInstrument(sample, "mallets") ||
        matchesInstrument(sample, "synths") || matchesInstrument(sample, "vocals");
    if (sample.category == "melody" && !taggedInstrument) {
        if (sound.categoryCode == "m-sp" || sound.categoryCode == "is-p") sample.category = "drums";
        else if (sound.categoryCode.startsWith("fx-")) sample.category = "fx";
        else if (sound.categoryCode.startsWith("ss-")) sample.category = "texture";
        else if (sound.categoryCode == "is-k") sample.tags += " keyboard";
        else if (sound.categoryCode == "is-s") sample.tags += " strings";
        else if (sound.categoryCode == "is-e") sample.tags += " synth";
    }
    const auto name = metadataInSampleName(sample.name);
    sample.features = measured;
    if (!sample.features.meter.valid()) sample.features.meter = meterInName(sample.name + " " + sound.tags);
    const bool audioTempo = measured.bpm > 0 && measured.tempoConfidence >= .40f;
    const bool namedLoop = (sample.name + " " + sample.tags).containsWholeWordIgnoreCase("loop");
    if (sample.category == "texture") sample.kind = "texture";
    else if (sound.loop || namedLoop ||
            (!sound.singleEvent && sample.duration >= 1.4 && (name.bpm > 0 || sound.bpm > 0 || audioTempo)))
        sample.kind = "loop";
    else if (sound.singleEvent || measured.rms > 0 || (sample.duration > 0 && sample.duration < 1.4)) sample.kind = "shot";
    if (bpmInName(sample.name) > 0) { sample.features.bpm = name.bpm; sample.bpmOrigin = "filename"; }
    else if (sound.bpm > 0 && (sample.kind != "shot" || name.bpm > 0)) { sample.features.bpm = sound.bpm; sample.bpmOrigin = "freesound"; }
    else if (name.bpm > 0) { sample.features.bpm = name.bpm; sample.bpmOrigin = "filename"; }
    else if (sample.loop() && audioTempo) sample.bpmOrigin = "audio";
    else sample.features.bpm = 0;
    sample.features.beats = sample.duration * sample.features.bpm / 60;

    sample.features.key = {};
    auto key = keyInName(sound.tonality);
    if (!key.valid() && sound.tonality.isNotEmpty())
        key = metadataInSampleName("Audio - " + sound.tonality.trim()).key;
    if (key.valid() && sample.kind != "shot") {
        sample.features.key = key;
        sample.keyOrigin = "freesound";
    } else if (sound.noteMidi >= 0 && (sample.kind == "shot" || !name.key.valid())) {
        sample.rootMidi = sound.noteMidi;
        sample.keyOrigin = "freesound";
    } else if (name.key.valid() || name.rootMidi >= 0) {
        sample.features.key = name.key;
        sample.rootMidi = name.rootMidi;
        sample.keyOrigin = "filename";
    } else {
        if (measured.dominantMidi >= 0) {
            sample.rootMidi = measured.dominantMidi;
            sample.keyOrigin = "audio";
        } else if (measured.key.valid() && measured.key.certainty >= .5f && sample.kind != "shot") {
            sample.features.key = measured.key;
            sample.keyOrigin = "audio";
        }
    }
    return sample;
}

std::optional<Sample> analyseFreesoundPreview(const FreeSoundEntry& sound) {
    const auto bytes = downloadFreesoundPreview(sound.analysisOgg.isEmpty() ? sound.ogg : sound.analysisOgg);
    if (auto sample = analyseFreesoundPreview(sound, bytes)) return sample;
    return analyseFreesoundPreview(sound, downloadFreesoundPreview(sound.preview), true);
}

std::optional<Sample> analyseFreesoundPreview(const FreeSoundEntry& sound, const juce::MemoryBlock& bytes, bool mp3) {
    if (bytes.isEmpty()) return {};
    juce::OggVorbisAudioFormat vorbis;
    std::unique_ptr<juce::AudioFormatReader> reader;
    if (!mp3) reader.reset(vorbis.createReaderFor(new juce::MemoryInputStream(bytes, false), true));
#if JUCE_USE_WINDOWS_MEDIA_FORMAT
    else {
        juce::WindowsMediaAudioFormat media;
        reader.reset(media.createReaderFor(new juce::MemoryInputStream(bytes, false), true));
    }
#endif
    if (!reader || reader->numChannels < 1 || reader->numChannels > 2 || reader->sampleRate < 8000 || reader->sampleRate > 192000)
        return {};
    const auto mono = monoAtAnalysisRate(*reader, 22);
    if (mono.empty()) return {};
    const auto metadata = freesoundMetadata(sound);
    auto sample = freesoundMetadata(sound, analyse(mono, metadata.features.bpm, metadata.features.meter.quarterNotes()));
    sample.duration = reader->lengthInSamples / reader->sampleRate;
    sample.features.beats = sample.duration * sample.features.bpm / 60.;
    if (sample.loop() && sample.features.bpm <= 0.) {
        sample.features.bpm = gridBpm(sample.duration, true, sample.features.beats);
        sample.bpmOrigin = "grid";
    }
    return sample;
}

bool saveFreesoundSample(const FreeSoundEntry& sound, const juce::File& directory) {
    using namespace juce;
    if (sound.id <= 0 || sound.ogg.isEmpty() || sound.duration > 120 || directory.createDirectory().failed()) return false;
    const auto target = directory.getChildFile(String(sound.id) + ".wav");
    const auto sidecar = target.withFileExtension("json");
    if (target.getSize() > 44 && sidecar.existsAsFile()) return true;
    const auto bytes = downloadFreesoundPreview(sound.ogg);
    if (bytes.isEmpty()) return false;
    OggVorbisAudioFormat vorbis;
    std::unique_ptr<AudioFormatReader> reader(vorbis.createReaderFor(new MemoryInputStream(bytes, false), true));
    if (!reader || reader->sampleRate < 8000 || reader->sampleRate > 192000 || reader->numChannels < 1 ||
        reader->numChannels > 2 || reader->lengthInSamples <= 0 || reader->lengthInSamples > reader->sampleRate * 120) return false;
    TemporaryFile work(target);
    std::unique_ptr<OutputStream> stream = work.getFile().createOutputStream();
    WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream, AudioFormatWriterOptions{}.withSampleRate(reader->sampleRate)
        .withNumChannels(reader->numChannels).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioReader(*reader, 0, reader->lengthInSamples)) return false;
    writer.reset();
    auto metadata = std::make_unique<DynamicObject>();
    metadata->setProperty("source", "Freesound");
    metadata->setProperty("name", sound.name);
    metadata->setProperty("author", sound.uploader);
    metadata->setProperty("tags", sound.tags);
    if (sound.pack.isNotEmpty()) metadata->setProperty("group", "freesound-pack:" + sound.pack);
    metadata->setProperty("sourceUrl", "https://freesound.org/s/" + String(sound.id) + "/");
    metadata->setProperty("license", "CC0-1.0");
    metadata->setProperty("licenseUrl", "https://creativecommons.org/publicdomain/zero/1.0/");
    if (sound.loop) metadata->setProperty("kind", "loop");
    return sidecar.replaceWithText(JSON::toString(var(metadata.release()), true)) && work.overwriteTargetFileWithTemporary();
}
}
