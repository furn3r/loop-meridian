#include "OpenCatalog.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

namespace vt {
namespace {
using namespace juce;
constexpr auto archiveId = "producer-space-cc0-sample-library";
constexpr auto archivePage = "https://archive.org/details/producer-space-cc0-sample-library";
constexpr auto archiveAudio = "https://archive.org/download/producer-space-cc0-sample-library/";
constexpr auto stargateCommit = "dbfd6ec52d4ed53b60bdbea5fc6adf295127c027";
constexpr auto license = "https://creativecommons.org/publicdomain/zero/1.0/";
constexpr auto audioLimit = 12 * 1024 * 1024;
constexpr auto pageSize = 40;

MemoryBlock fetch(const String& url, int limit) {
    int status = 0;
    auto stream = URL(url).createInputStream(URL::InputStreamOptions(URL::ParameterHandling::inAddress)
        .withConnectionTimeoutMs(8000).withNumRedirectsToFollow(4).withStatusCode(&status)
        .withExtraHeaders("User-Agent: Loop Meridian\r\n"));
    MemoryBlock data;
    if (stream == nullptr || status != 200 || stream->getTotalLength() > limit) return data;
    const auto length = stream->getTotalLength();
    stream->readIntoMemoryBlock(data, limit + 1);
    if (data.getSize() > static_cast<size_t>(limit) ||
        (length > 0 && data.getSize() != static_cast<size_t>(length))) data.reset();
    return data;
}

var metadata(const String& url, int limit) {
    const auto bytes = fetch(url, limit);
    return bytes.isEmpty() ? var{} : JSON::parse(String::fromUTF8(
        static_cast<const char*>(bytes.getData()), static_cast<int>(bytes.getSize())));
}

String encodedPath(const String& path) {
    auto parts = StringArray::fromTokens(path, "/", "");
    for (auto& part : parts) {
        if (part.isEmpty() || part == "." || part == ".." || part.containsChar('\\')) return {};
        part = URL::addEscapeChars(part, false);
    }
    return parts.joinIntoString("/");
}

int64 soundId(const String& url) {
    return -1 - static_cast<int64>(static_cast<uint64>(url.hashCode64()) & 0x0000ffffffffffffULL);
}

Sample describe(const String& name, const String& tags, const String& kind, double duration) {
    Sample sound;
    sound.name = name;
    sound.source = "Open Catalog";
    sound.tags = tags;
    sound.category = guessCategory(tags + " " + name);
    sound.kind = kind;
    sound.duration = duration;
    const auto fromTitle = metadataInSampleName(name + " " + tags);
    sound.features.bpm = fromTitle.bpm;
    sound.features.key = fromTitle.key;
    sound.features.meter = meterInName(name + " " + tags);
    sound.rootMidi = fromTitle.rootMidi;
    if (fromTitle.bpm > 0) sound.bpmOrigin = "filename";
    if (fromTitle.key.valid() || fromTitle.rootMidi >= 0) sound.keyOrigin = "filename";
    return sound;
}

std::vector<OpenSound> producerSpace(const Array<var>& entries) {
    std::set<String> hashes;
    std::vector<OpenSound> result;
    for (const auto& file : entries) {
        const auto path = file["name"].toString();
        const auto parts = StringArray::fromTokens(path, "/", "");
        const auto bytes = file["size"].toString().getLargeIntValue();
        if (!path.startsWith("Producer Space/Packs/") || parts.size() < 4 || bytes <= 44 ||
            bytes > audioLimit || !path.endsWithIgnoreCase(".wav") || file["source"].toString() != "original") continue;
        const auto& pack = parts[2];
        if (!pack.containsWholeWord("Vocals") && !pack.startsWith("Dance Vocal Shouts") && pack != "Vocal Percussion FX") continue;
        const auto encoded = encodedPath(path);
        const auto hash = file["sha1"].toString();
        if (encoded.isEmpty() || (hash.isNotEmpty() && !hashes.insert(hash).second)) continue;
        const auto duration = file["length"].toString().getDoubleValue();
        const auto title = parts[parts.size() - 1].upToLastOccurrenceOf(".", false, false);
        auto tags = "vocals " + pack + (parts.size() > 4 ? " " + parts[3] : String{});
        if (pack == "Dance Vocal Shouts 2") tags += " EDM Funk";
        auto sound = describe(title, tags, duration >= 3 && (pack.contains("Vocals") || title.containsIgnoreCase("loop")) ?
                              "loop" : "shot", duration);
        sound.category = "fx";
        sound.author = "Producer Space";
        sound.group = pack;
        const auto url = archiveAudio + encoded;
        result.push_back({soundId(url), archivePage, url, bytes, std::move(sound)});
    }
    return result;
}

std::vector<CatalogMidi> producerMidi(const Array<var>& entries) {
    std::vector<CatalogMidi> result;
    for (const auto& file : entries) {
        const auto path = file["name"].toString();
        const auto parts = StringArray::fromTokens(path, "/", "");
        const auto bytes = file["size"].toString().getLargeIntValue();
        if (!path.startsWith("Producer Space/Packs/") || parts.size() < 5 || bytes < 14 || bytes > 256 * 1024 ||
            !(path.endsWithIgnoreCase(".mid") || path.endsWithIgnoreCase(".midi")) ||
            file["source"].toString() != "original") continue;
        const auto encoded = encodedPath(path);
        if (encoded.isEmpty()) continue;
        const auto name = parts[parts.size() - 1].upToLastOccurrenceOf(".", false, false);
        String kit;
        for (int i = 3; i < parts.size() - 1; ++i) {
            if (parts[i].containsIgnoreCase(" BPM")) kit = parts[i];
            else if (kit.isEmpty() && parts[i].startsWith("MIDI Files - ")) kit = parts[i].substring(13);
        }
        auto musical = metadataInSampleName(name);
        if (musical.bpm <= 0 && !musical.key.valid()) musical = metadataInSampleName(kit);
        const auto url = archiveAudio + encoded;
        Sample parsed;
        parsed.name = name + " " + kit;
        parsed.tags = parts[2];
        const auto genre = genresFor(parsed).labels.joinIntoString(" / ");
        result.push_back({soundId(url), name, parts[2], kit, url,
            musical.key.valid() ? keyName(musical.key, true) : String{}, musical.bpm, bytes, genre,
            midiInstrument(MidiFile{}, parsed.name + " " + parsed.tags), meterInName(parsed.name + " " + parsed.tags),
            file["length"].toString().getDoubleValue()});
    }
    return result;
}

std::vector<OpenSound> stargate() {
    const auto data = metadata("https://api.github.com/repos/stargatedaw/stargate-sample-pack/git/trees/" +
                               String(stargateCommit) + "?recursive=1", 1024 * 1024);
    if (data["sha"].toString() != stargateCommit || static_cast<bool>(data["truncated"])) return {};
    const auto files = data["tree"];
    const auto* entries = files.getArray();
    if (!entries) return {};
    const String root = "stargate-sample-pack/";
    const String repo = "/stargatedaw/stargate-sample-pack/";
    const String revision = String(stargateCommit) + "/";
    const StringArray artists{"fugue-state-audio", "karoryfer", "microlag", "sgossner", "stargate"};
    std::set<String> hashes;
    std::vector<OpenSound> result;
    for (const auto& file : *entries) {
        const auto path = file["path"].toString();
        const auto parts = StringArray::fromTokens(path, "/", "");
        const auto bytes = static_cast<int64>(file["size"]);
        if (!path.startsWith(root) || parts.size() < 4 || !artists.contains(parts[1]) || bytes <= 44 ||
            bytes > audioLimit || !path.endsWithIgnoreCase(".wav") || parts[2] == "found-sounds") continue;
        const auto encoded = encodedPath(path);
        if (encoded.isEmpty() || !hashes.insert(file["sha"].toString()).second) continue;
        const auto title = parts[parts.size() - 1].dropLastCharacters(4);
        const auto pack = parts[2].replaceCharacters("_-", "  ");
        auto tags = path.substring(root.length()).upToLastOccurrenceOf("/", false, false).replaceCharacters("/_-", "   ");
        if (title.containsIgnoreCase("discobeat")) tags += " Disco";
        if (title.containsIgnoreCase("funkybeat")) tags += " Funk";
        auto sound = describe(title, tags, parts[2].equalsIgnoreCase("loops") ? "loop" : "shot", 0);
        if (parts[1] == "fugue-state-audio" && sound.loop()) {
            sound.category = "drums";
            if (title.substring(0, 3).containsOnly("0123456789") && (title[3] == '-' || title[3] == '_')) {
                const int tempo = title.getIntValue();
                if (tempo >= 30 && tempo <= 300) {
                    sound.features.bpm = tempo;
                    sound.bpmOrigin = "filename";
                }
            }
        }
        sound.author = parts[1] == "sgossner" ? "Versilian Studios" : parts[1];
        sound.group = pack;
        const auto url = "https://raw.githubusercontent.com" + repo + revision + encoded;
        result.push_back({soundId(url), "https://github.com" + repo + "blob/" + revision + encoded, url, bytes, std::move(sound)});
    }
    return result;
}

bool matchesGenre(const GenreTags& tags, const String& selected) {
    if (selected.isEmpty()) return true;
    if (selected == "unknown") return tags.labels.isEmpty();
    for (const auto& genre : genreDefinitions())
        if (tags.labels.contains(genre.label) &&
            (selected == genre.label || selected == genre.parent || selected == "family:" + String(genre.family))) return true;
    return false;
}

bool matchesKey(const Sample& sample, const String& filter) {
    if (filter.isEmpty()) return true;
    const auto mode = filter.upToFirstOccurrenceOf(":", false, false);
    const auto note = filter.fromFirstOccurrenceOf(":", false, false);
    const auto target = keyInName(note + (mode == "minor" ? " minor" : " major"));
    const auto source = sample.rootMidi < 0 ? keyForFit(sample) : Key{sample.rootMidi % 12, false, .82f, false};
    if (!target.valid() || !source.valid() || source.root != target.root) return false;
    return mode == "note" ? !source.modeKnown :
           source.modeKnown && source.minor == (mode == "minor");
}

bool matchesInstrumentFilter(const Sample& sample, const String& selected) {
    const auto label = selected.toLowerCase();
    if (label == "g:fx") return sample.category == "fx" || sample.category == "texture";
    if (label.startsWith("g:")) return matchesInstrument(sample, label.substring(2));
    if (label == "drum loops") return sample.category == "drums" && sample.loop();
    if (label == "hi-hat") return drumRole(sample) == "hat";
    if (label == "kick" || label == "snare" || label == "clap") return drumRole(sample) == label;
    if (label == "textures") return sample.category == "texture";
    return matchesInstrument(sample, label);
}

std::unique_ptr<AudioFormatReader> readerFor(const MemoryBlock& bytes) {
    if (bytes.isEmpty()) return {};
    WavAudioFormat format;
    auto reader = std::unique_ptr<AudioFormatReader>(format.createReaderFor(new MemoryInputStream(bytes, false), true));
    if (!reader || reader->sampleRate < 8000 || reader->sampleRate > 192000 ||
        reader->numChannels < 1 || reader->numChannels > 2 || reader->lengthInSamples <= 0 ||
        reader->lengthInSamples > reader->sampleRate * 120) return {};
    return reader;
}
}

void OpenCatalog::fetchProducerSpace() {
    const auto now = Time::getMillisecondCounterHiRes();
    if (!producerSpace_.empty() || (lastProducerFetch_ >= 0 && now - lastProducerFetch_ < 15000)) return;
    lastProducerFetch_ = now;
    const auto data = metadata("https://archive.org/metadata/" + String(archiveId), 12 * 1024 * 1024);
    if (data["metadata"]["licenseurl"].toString() != license ||
        data["metadata"]["creator"].toString() != "Producer Space") return;
    const auto files = data["files"];
    if (const auto* entries = files.getArray()) {
        producerSpace_ = producerSpace(*entries);
        midi_ = producerMidi(*entries);
        updateGenres();
    }
}

const std::vector<CatalogMidi>& OpenCatalog::midi() {
    fetchProducerSpace();
    return midi_;
}

void OpenCatalog::rememberAnalysis(int64 id, Sample sample) {
    for (auto* collection : {&producerSpace_, &stargate_}) {
        const auto entry = std::find_if(collection->begin(), collection->end(), [id](const auto& sound) { return sound.id == id; });
        if (entry == collection->end()) continue;
        entry->sample = std::move(sample);
        updateGenres();
        return;
    }
}

void OpenCatalog::updateGenres() {
    std::vector<Sample> samples;
    samples.reserve(producerSpace_.size() + stargate_.size());
    for (const auto* collection : {&producerSpace_, &stargate_})
        for (const auto& sound : *collection) samples.push_back(sound.sample);
    auto genres = classifyGenres(samples);
    size_t index = 0;
    for (auto* collection : {&producerSpace_, &stargate_})
        for (auto& sound : *collection) sound.genres = std::move(genres[index++]);
}

OpenCatalogResult OpenCatalog::search(const String& text, int page, double projectBpm,
                                     const String& projectKey, const FreeSoundFilters& filter, bool autoPitch,
                                     std::optional<int> manualTranspose) {
    fetchProducerSpace();
    const auto now = Time::getMillisecondCounterHiRes();
    if (stargate_.empty() && (lastStargateFetch_ < 0 || now - lastStargateFetch_ >= 15000)) {
        lastStargateFetch_ = now;
        stargate_ = stargate();
        updateGenres();
    }
    OpenCatalogResult result;
    result.unreachable = producerSpace_.empty() && stargate_.empty();
    result.partial = !result.unreachable && (producerSpace_.empty() || stargate_.empty());
    const auto terms = StringArray::fromTokens(text.trim().toLowerCase().substring(0, 180), true);
    const auto key = keyInName(projectKey);
    const bool byTempo = filter.sort == "project_bpm", byKey = filter.sort == "project_key";
    const bool matching = filter.sort == "match" || byTempo || byKey;
    const Project project{projectBpm, 4, key, {}, {}};
    struct RankedSound { int score; const OpenSound* sound; ProjectPlacement placement; int shift; };
    std::vector<RankedSound> matches;
    for (const auto* collection : {&producerSpace_, &stargate_})
        for (const auto& item : *collection) {
            const auto& sound = item.sample;
            const auto bpm = sound.features.bpm;
            if (!matchesInstrumentFilter(sound, filter.instrument) || !matchesGenre(item.genres, filter.genre) ||
                !matchesKey(sound, filter.key) || (filter.kind.isNotEmpty() && sound.kind != filter.kind) ||
                (filter.minBpm > 0 && bpm < filter.minBpm) ||
                (filter.maxBpm > 0 && (bpm <= 0 || bpm > filter.maxBpm)) ||
                (filter.minDuration > 0 && sound.duration < filter.minDuration) ||
                (filter.maxDuration > 0 && (sound.duration <= 0 || sound.duration > filter.maxDuration)) ||
                (filter.meter.isNotEmpty() && sound.features.meter.label() != filter.meter) ||
                (!matching && projectBpm > 0 && (bpm <= 0 || std::abs(bpm - projectBpm) > 8))) continue;
            const auto search = (sound.name + " " + sound.tags + " " + sound.author + " " + sound.group +
                " " + item.genres.labels.joinIntoString(" ")).toLowerCase();
            if (!std::all_of(terms.begin(), terms.end(), [&](const String& term) { return search.contains(term); })) continue;
            int score = 0;
            for (const auto& term : terms)
                if (sound.name.containsIgnoreCase(term)) score += 12;
            const auto pitch = keyForFit(sound);
            if (key.valid() && pitch.valid() && key.root == pitch.root && (!key.modeKnown || !pitch.modeKnown || key.minor == pitch.minor))
                score += 5;
            if (matching) {
                score += 100 * directProjectMatch(sound, project);
                if (bpm > 0 && projectBpm > 0) score += std::max(0, 30 - roundToInt(std::abs(bpm - projectBpm)));
            }
            auto fit = matching ? fitFor(sound, project, true, autoPitch && !manualTranspose) : Fit{};
            if (manualTranspose) fit.semitones = *manualTranspose;
            matches.push_back({score, &item, matching ? projectPlacement(sound, project, fit) : ProjectPlacement{}, std::abs(fit.semitones)});
        }
    std::stable_sort(matches.begin(), matches.end(), [&](const auto& a, const auto& b) {
        if (filter.sort == "name") return a.sound->sample.name.compareNatural(b.sound->sample.name) < 0;
        const auto numeric = [&](double left, double right) {
            if (left <= 0 || right <= 0) return left > right;
            return filter.sort.endsWith("_desc") ? left > right : left < right;
        };
        if (filter.sort.startsWith("duration_")) return numeric(a.sound->sample.duration, b.sound->sample.duration);
        if (filter.sort.startsWith("bpm_")) return numeric(a.sound->sample.features.bpm, b.sound->sample.features.bpm);
        if (filter.sort.startsWith("key_")) {
            const auto pitch = [](const Sample& sound) {
                const auto key = keyForFit(sound);
                if (key.valid()) return double(1 + key.root * 2 + int(key.minor));
                return sound.rootMidi >= 0 ? double(1 + (sound.rootMidi % 12) * 2) : 0.;
            };
            return numeric(pitch(a.sound->sample), pitch(b.sound->sample));
        }
        const auto left = a.placement, right = b.placement;
        if (byKey && left.keyMatch != right.keyMatch) return left.keyMatch < right.keyMatch;
        const auto leftOutside = left.keyMatch >= ProjectPlacement::different;
        const auto rightOutside = right.keyMatch >= ProjectPlacement::different;
        if (leftOutside != rightOutside) return !leftOutside;
        if (byKey && left.keyMatch == ProjectPlacement::fitted && a.shift != b.shift) return a.shift < b.shift;
        if (byTempo && left.bpmDistance != right.bpmDistance)
            return left.bpmDistance >= 0. && (right.bpmDistance < 0. || left.bpmDistance < right.bpmDistance);
        return a.score > b.score;
    });
    if ((filter.sort.isEmpty() || filter.sort == "popular" || filter.sort == "newest") && terms.isEmpty() && !key.valid()) {
        std::vector<std::vector<RankedSound>> buckets;
        std::map<String, size_t> byPack;
        for (const auto& entry : matches) {
            const auto& sound = entry.sound->sample;
            const auto [bucket, added] = byPack.emplace(sound.author + "/" + sound.group, buckets.size());
            if (added) buckets.emplace_back();
            buckets[bucket->second].push_back(entry);
        }
        size_t longest = 0;
        for (const auto& bucket : buckets) longest = std::max(longest, bucket.size());
        matches.clear();
        for (size_t i = 0; i < longest; ++i)
            for (const auto& bucket : buckets)
                if (i < bucket.size()) matches.push_back(bucket[i]);
    }
    result.total = static_cast<int>(matches.size());
    const auto start = (jlimit(1, 100000, page) - 1) * pageSize;
    for (int i = start; i < jmin(start + pageSize, result.total); ++i) result.entries.push_back(*matches[size_t(i)].sound);
    result.hasNext = start + pageSize < result.total;
    return result;
}

MemoryBlock openCatalogAudio(const OpenSound& sound) {
    if (sound.id >= 0 || sound.bytes <= 44 || sound.bytes > audioLimit ||
        (!sound.audioUrl.startsWith(archiveAudio) && !sound.audioUrl.startsWith(
            "https://raw.githubusercontent.com/stargatedaw/stargate-sample-pack/" + String(stargateCommit) + "/"))) return {};
    auto bytes = fetch(sound.audioUrl, static_cast<int>(sound.bytes));
    return bytes.getSize() == static_cast<size_t>(sound.bytes) && readerFor(bytes) ? std::move(bytes) : MemoryBlock{};
}

std::optional<Sample> analyseOpenCatalogAudio(const OpenSound& sound, const MemoryBlock& bytes) {
    const auto reader = readerFor(bytes);
    if (!reader) return {};
    const auto mono = monoAtAnalysisRate(*reader, 22);
    if (mono.empty()) return {};
    const auto& published = sound.sample;
    auto result = published;
    result.duration = reader->lengthInSamples / reader->sampleRate;
    auto meter = wavMeter(*reader);
    if (!meter.valid()) meter = published.features.meter;
    const auto acidTempo = reader->metadataValues[WavAudioFormat::acidTempo].getDoubleValue();
    result.features = analyse(mono, published.features.bpm > 0 ? published.features.bpm : acidTempo >= 30 && acidTempo <= 300 ? acidTempo : 0.,
        meter.quarterNotes());
    result.features.meter = meter;
    if (published.features.key.valid()) result.features.key = published.features.key;
    else if (result.rootMidi < 0 && result.features.dominantMidi >= 0 && !result.loop()) {
        result.rootMidi = result.features.dominantMidi;
        result.keyOrigin = "audio";
    } else if (result.features.key.certainty >= .5f && result.loop()) result.keyOrigin = "audio";
    else result.features.key = {};
    if (published.features.bpm <= 0) {
        if (acidTempo >= 30 && acidTempo <= 300) result.bpmOrigin = "manifest";
        else if (result.loop() && result.features.tempoConfidence >= .4f) result.bpmOrigin = "audio";
        else if (result.loop()) {
            result.features.bpm = gridBpm(result.duration, true, result.features.beats);
            result.bpmOrigin = "grid";
        } else result.features.bpm = 0;
    }
    if (result.bpmOrigin != "grid") result.features.beats = result.duration * result.features.bpm / 60.;
    return result;
}

bool saveOpenCatalogSample(const OpenSound& sound, const File& directory) {
    if (sound.id >= 0 || directory.createDirectory().failed()) return false;
    const auto target = directory.getChildFile(String(-sound.id) + ".wav");
    const auto sidecar = target.withFileExtension("json");
    if (target.existsAsFile()) {
        const auto current = JSON::parse(sidecar);
        return target.getSize() == sound.bytes && current["downloadId"].toString() == String(sound.id) &&
            current["sourceUrl"].toString() == sound.url;
    }
    const auto bytes = openCatalogAudio(sound);
    if (bytes.isEmpty()) return false;
    const auto& sample = sound.sample;
    const var details(new DynamicObject);
    auto* entry = details.getDynamicObject();
    entry->setProperty("name", sample.name);
    entry->setProperty("source", "Open Catalog");
    entry->setProperty("author", sample.author);
    entry->setProperty("sourceUrl", sound.url);
    entry->setProperty("license", "CC0-1.0");
    entry->setProperty("licenseUrl", license);
    entry->setProperty("downloadId", String(sound.id));
    entry->setProperty("tags", sample.tags);
    entry->setProperty("group", sample.group);
    entry->setProperty("category", sample.category);
    entry->setProperty("kind", sample.kind);
    entry->setProperty("meter", sample.features.meter.label());
    if (sample.features.bpm > 0 && sample.bpmOrigin == "filename") entry->setProperty("bpm", sample.features.bpm);
    TemporaryFile work(target);
    return work.getFile().replaceWithData(bytes.getData(), bytes.getSize()) &&
        sidecar.replaceWithText(JSON::toString(details, true)) && work.overwriteTargetFileWithTemporary();
}

File midiTarget(const CatalogMidi& midi, const File& directory) {
    const auto folder = directory.getChildFile(File::createLegalFileName(midi.pack));
    const auto kit = midi.kit.isNotEmpty() ? folder.getChildFile(File::createLegalFileName(midi.kit)) : folder;
    return kit.getChildFile(File::createLegalFileName(midi.name.substring(0, 100)) + " - " + String(-midi.id) + ".mid");
}

bool saveCatalogMidi(const CatalogMidi& midi, const File& directory) {
    if (midi.id >= 0 || midi.bytes < 14 || midi.bytes > 256 * 1024 || !midi.audioUrl.startsWith(archiveAudio)) return false;
    const auto file = midiTarget(midi, directory);
    if (file.existsAsFile()) return file.getSize() == midi.bytes;
    const auto bytes = fetch(midi.audioUrl, static_cast<int>(midi.bytes));
    if (bytes.getSize() != static_cast<size_t>(midi.bytes)) return false;
    MemoryInputStream stream(bytes, false);
    MidiFile parsed;
    if (!parsed.readFrom(stream) || parsed.getNumTracks() == 0 || file.getParentDirectory().createDirectory().failed()) return false;
    return file.replaceWithData(bytes.getData(), bytes.getSize());
}

MidiPreview inspectMidi(InputStream& stream) {
    MidiPreview preview;
    MidiFile parsed;
    if (!parsed.readFrom(stream)) return preview;
    preview.meter = midiMeter(parsed);
    preview.instrument = midiInstrument(parsed, {});
    preview.pattern = midiPattern(parsed);
    MidiMessageSequence meta;
    parsed.findAllTempoEvents(meta);
    if (const auto* first = meta.getEventPointer(0)) {
        const auto seconds = first->message.getTempoSecondsPerQuarterNote();
        if (seconds > 0) preview.bpm = 60. / seconds;
    }
    meta.clear();
    parsed.findAllKeySigEvents(meta);
    if (const auto* first = meta.getEventPointer(0)) {
        const auto accidentals = first->message.getKeySignatureNumberOfSharpsOrFlats();
        const auto minor = !first->message.isKeySignatureMajorKey();
        if (accidentals >= -7 && accidentals <= 7) preview.key = {(60 + 7 * accidentals + (minor ? 9 : 0)) % 12, minor, 1.f};
    }
    const auto ticksPerBeat = parsed.getTimeFormat();
    auto timed = parsed;
    timed.convertTimestampTicksToSeconds();
    constexpr auto maxPreviewSeconds = 24.0;
    for (int track = 0; track < timed.getNumTracks(); ++track)
        for (int index = 0; index < timed.getTrack(track)->getNumEvents(); ++index) {
            const auto* event = timed.getTrack(track)->getEventPointer(index);
            const auto& message = event->message;
            if (!message.isNoteOn()) continue;
            const auto start = message.getTimeStamp();
            const auto end = event->noteOffObject ? event->noteOffObject->message.getTimeStamp() : start + .18;
            ++preview.totalNotes;
            preview.duration = std::max(preview.duration, end);
            if (start >= maxPreviewSeconds) continue;
            MidiPreview::Note note{message.getNoteNumber(), message.getVelocity(), message.getChannel(), start,
                jlimit(.018, maxPreviewSeconds, std::min(end, maxPreviewSeconds) - start)};
            if (ticksPerBeat > 0) {
                const auto* ticks = parsed.getTrack(track)->getEventPointer(index);
                note.beat = ticks->message.getTimeStamp() / ticksPerBeat;
                note.beatDuration = ticks->noteOffObject ? std::max(.03,
                    ticks->noteOffObject->message.getTimeStamp() / ticksPerBeat - note.beat) : .36;
            }
            preview.notes.push_back(note);
        }
    std::stable_sort(preview.notes.begin(), preview.notes.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    if (preview.notes.size() > 512) preview.notes.resize(512);
    if (!preview.key.valid() && preview.instrument != "Drums" && !preview.notes.empty()) {
        Features harmony;
        const auto length = std::min(maxPreviewSeconds, preview.duration);
        for (const auto& note : preview.notes) {
            if (note.channel == 10) continue;
            const auto pitch = note.pitch % 12;
            const auto weight = float(note.duration * (.5 + note.velocity / 254.));
            const auto window = std::clamp(int(note.start * chromaWindows / length), 0, chromaWindows - 1);
            harmony.chroma[pitch] += weight;
            harmony.windows[window][pitch] += weight;
        }
        const auto normaliseNotes = [](auto& notes) {
            const auto total = std::accumulate(notes.begin(), notes.end(), 0.f);
            if (total > 0) for (auto& note : notes) note /= total;
        };
        normaliseNotes(harmony.chroma);
        for (auto& window : harmony.windows) normaliseNotes(window);
        preview.key = estimateKey(harmony);
        if (preview.key.certainty < .5f) preview.key.modeKnown = false;
        if (preview.key.certainty < .32f) preview.key = {};
    }
    return preview;
}

MidiPreview inspectCatalogMidi(const CatalogMidi& midi) {
    if (midi.bytes < 14 || midi.bytes > 256 * 1024 || !midi.audioUrl.startsWith(archiveAudio)) return {};
    const auto bytes = fetch(midi.audioUrl, static_cast<int>(midi.bytes));
    if (bytes.getSize() != static_cast<size_t>(midi.bytes)) return {};
    MemoryInputStream stream(bytes, false);
    return inspectMidi(stream);
}
}
