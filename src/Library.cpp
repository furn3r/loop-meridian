#include "Library.h"
#include <juce_cryptography/juce_cryptography.h>
#include <sqlite3.h>
#include <algorithm>
#include <regex>
#include <set>
#include <unordered_map>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace vt {
namespace {
using juce::String;
using juce::File;
struct DB {
    explicit DB(const File& file, bool readOnly = false) {
        const auto result = sqlite3_open_v2(file.getFullPathName().toRawUTF8(), &handle,
            readOnly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE), nullptr);
        if (result != SQLITE_OK) {
            sqlite3_close(handle);
            handle = nullptr;
        } else sqlite3_busy_timeout(handle, 1600);
    }
    ~DB() { if (handle) sqlite3_close(handle); }
    DB(const DB&) = delete;
    DB& operator=(const DB&) = delete;
    sqlite3* handle = nullptr;
    bool exec(const char* sql) const { return handle && sqlite3_exec(handle, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
};
struct Stmt {
    Stmt(const DB& db, const char* sql) { if (db.handle) sqlite3_prepare_v2(db.handle, sql, -1, &stmt, nullptr); }
    ~Stmt() { if (stmt) sqlite3_finalize(stmt); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    bool row() { return stmt && sqlite3_step(stmt) == SQLITE_ROW; }
    bool done() { return stmt && sqlite3_step(stmt) == SQLITE_DONE; }
    void reset() { if (stmt) sqlite3_reset(stmt); }
    void text(int i, const String& s) { if (stmt) sqlite3_bind_text(stmt, i, s.toRawUTF8(), -1, SQLITE_TRANSIENT); }
    void number(int i, juce::int64 n) { if (stmt) sqlite3_bind_int64(stmt, i, n); }
    void real(int i, double n) { if (stmt) sqlite3_bind_double(stmt, i, n); }
    juce::int64 number(int i) const { return sqlite3_column_int64(stmt, i); }
    double real(int i) const { return sqlite3_column_double(stmt, i); }
    String text(int i) const {
        const auto* value = sqlite3_column_text(stmt, i);
        return value ? String::fromUTF8(reinterpret_cast<const char*>(value), sqlite3_column_bytes(stmt, i)) : String{};
    }
    sqlite3_stmt* stmt = nullptr;
};

constexpr auto schema = R"SQL(
PRAGMA journal_mode=WAL;
PRAGMA synchronous=NORMAL;
CREATE TABLE IF NOT EXISTS roots(path TEXT PRIMARY KEY, bank INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS samples(
  id INTEGER PRIMARY KEY,
  path TEXT NOT NULL UNIQUE,
  folder TEXT NOT NULL,
  hash TEXT NOT NULL,
  bytes INTEGER NOT NULL,
  modified INTEGER NOT NULL,
  available INTEGER NOT NULL,
  bank INTEGER NOT NULL,
  stamp INTEGER NOT NULL,
  name TEXT NOT NULL,
  tags TEXT NOT NULL,
  category TEXT NOT NULL,
  kind TEXT NOT NULL,
  source TEXT NOT NULL,
  bpm REAL NOT NULL,
  tonic INTEGER NOT NULL,
  minor INTEGER NOT NULL,
  data TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS samples_hash ON samples(hash,available,bank,id);
CREATE INDEX IF NOT EXISTS samples_folder ON samples(folder,available);
CREATE TABLE IF NOT EXISTS favorites(hash TEXT PRIMARY KEY);
CREATE VIRTUAL TABLE IF NOT EXISTS search USING fts5(name,tags,source,
  content='samples',content_rowid='id',tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER IF NOT EXISTS samples_insert AFTER INSERT ON samples BEGIN
  INSERT INTO search(rowid,name,tags,source) VALUES(new.id,new.name,new.tags,new.source);
END;
CREATE TRIGGER IF NOT EXISTS samples_search_update AFTER UPDATE OF name,tags,source ON samples BEGIN
  INSERT INTO search(search,rowid,name,tags,source) VALUES('delete',old.id,old.name,old.tags,old.source);
  INSERT INTO search(rowid,name,tags,source) VALUES(new.id,new.name,new.tags,new.source);
END;
)SQL";

constexpr int analysisVersion = 4;
constexpr int filenameMetadataVersion = 1;
constexpr int shortPitchVersion = 2;

bool currentFeatureEntry(const juce::var& entry) {
    return static_cast<int>(entry["analysisVersion"]) == analysisVersion &&
        static_cast<int>(entry["shortPitchVersion"]) >= shortPitchVersion;
}

juce::var encodeSample(const Sample& s) {
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty("analysisVersion", analysisVersion);
    object->setProperty("shortPitchVersion", shortPitchVersion);
    object->setProperty("name", s.name);
    object->setProperty("category", s.category);
    object->setProperty("kind", s.kind);
    object->setProperty("tags", s.tags);
    object->setProperty("source", s.source);
    object->setProperty("author", s.author);
    object->setProperty("sourceUrl", s.sourceUrl);
    object->setProperty("license", s.license);
    object->setProperty("licenseUrl", s.licenseUrl);
    object->setProperty("hash", s.hash);
    object->setProperty("group", s.group);
    object->setProperty("bpmOrigin", s.bpmOrigin);
    object->setProperty("keyOrigin", s.keyOrigin);
    object->setProperty("rootMidi", s.rootMidi);
    object->setProperty("duration", s.duration);
    object->setProperty("features", encodeFeatures(s.features));
    return juce::var(object.release());
}

Sample decodeSample(const juce::var& v) {
    Sample s;
    s.name = v["name"].toString();
    s.category = v["category"].toString();
    s.kind = v["kind"].toString();
    s.tags = v["tags"].toString();
    s.source = v["source"].toString();
    s.author = v["author"].toString();
    s.sourceUrl = v["sourceUrl"].toString();
    s.license = v["license"].toString();
    s.licenseUrl = v["licenseUrl"].toString();
    s.hash = v["hash"].toString();
    s.group = v["group"].toString();
    s.bpmOrigin = v["bpmOrigin"].toString();
    s.keyOrigin = v["keyOrigin"].toString();
    s.rootMidi = static_cast<int>(v.getProperty("rootMidi", -1));
    s.duration = static_cast<double>(v.getProperty("duration", 0.0));
    s.features = decodeFeatures(v["features"]);
    return s;
}

std::optional<Sample> inspect(const File& file, const juce::var& manifest, const String& knownHash = {},
                              const String& folderTags = {}, const SampleNameMetadata* filenameMetadata = nullptr) {
    const auto reader = Library::readerFor(file);
    if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate < 8000 || reader->sampleRate > 768000 ||
        reader->numChannels < 1 || reader->numChannels > 32) return std::nullopt;
    Sample s;
    s.file = file;
    s.duration = reader->lengthInSamples / reader->sampleRate;
    s.hash = knownHash.isNotEmpty() ? knownHash : juce::SHA256(file).toHexString();
    const auto provided = manifest.isObject();
    s.name = provided ? manifest["name"].toString() : file.getFileNameWithoutExtension();
    s.category = manifest["category"].toString();
    if (s.category.isEmpty()) s.category = guessCategory(s.name + " " + manifest["tags"].toString());
    if (!provided && s.category == "melody" && folderTags.isNotEmpty())
        s.category = guessCategory(folderTags);
    s.source = provided ? manifest["source"].toString() : "Imported";
    s.author = manifest["author"].toString();
    s.sourceUrl = manifest["sourceUrl"].toString();
    s.license = manifest["license"].toString();
    s.licenseUrl = manifest["licenseUrl"].toString();
    s.tags = provided ? manifest["tags"].toString() :
        s.name.replaceCharacters("_-", "  ") + " " +
            (folderTags.isNotEmpty() ? folderTags : file.getParentDirectory().getFileName());
    if (const auto* genres = manifest["genres"].getArray())
        for (const auto& genre : *genres) s.tags += " " + genre.toString();
    s.group = provided ? manifest["group"].toString() : file.getParentDirectory().getFileName();
    const auto nameBpm = filenameMetadata ? filenameMetadata->bpm : bpmInName(s.name);
    const auto explicitFreesoundBpm = s.source == "Freesound" && bpmInName(s.name) > 0;
    auto meter = meterFromLabel(manifest["meter"].toString());
    if (!meter.valid()) meter = wavMeter(*reader);
    if (!meter.valid()) meter = meterInName(s.name + " " + folderTags);
    auto suppliedBpm = explicitFreesoundBpm ? 0.0 : static_cast<double>(manifest.getProperty("bpm", 0.0));
    const auto acidTempo = reader->metadataValues[juce::WavAudioFormat::acidTempo].getDoubleValue();
    if (suppliedBpm <= 0 && nameBpm <= 0 && acidTempo >= 30 && acidTempo <= 300) suppliedBpm = acidTempo;
    const auto declaredBpm = suppliedBpm > 0 ? suppliedBpm : nameBpm;
    s.kind = manifest["kind"].toString();
    const bool inferKind = s.kind.isEmpty();
    if (inferKind) s.kind = s.category == "texture" ? "texture" : (s.duration > 1.4 && (declaredBpm > 0 ||
            s.name.containsIgnoreCase("loop") || folderTags.containsIgnoreCase("loop") ||
            file.getParentDirectory().getFileName().containsIgnoreCase("loop"))) ? "loop" : "shot";
    const auto mono = monoAtAnalysisRate(*reader, 22);
    if (mono.empty()) return std::nullopt;
    s.features = analyse(mono, declaredBpm, meter.quarterNotes());
    s.features.meter = meter;
    s.features.wave = thumbnail(*reader);
    if (inferKind && s.kind == "shot" && s.duration >= 1.4 && s.features.tempoConfidence >= .55f &&
        s.duration * s.features.bpm / 60 >= 3 && s.category != "fx") s.kind = "loop";
    if (s.features.bpm > 0) {
        s.features.beats = s.duration * s.features.bpm / 60;
        if (provided && !manifest["beats"].isVoid()) s.features.beats = static_cast<double>(manifest["beats"]);
        s.bpmOrigin = suppliedBpm > 0 ? "manifest" : declaredBpm > 0 ? "filename" : "audio";
    } else {
        s.features.bpm = gridBpm(s.duration, s.loop(), s.features.beats);
        s.bpmOrigin = "grid";
    }
    const auto keyValue = manifest["key"];
    const auto midiValue = manifest["rootMidi"];
    const Key suppliedKey{keyValue.isInt() ? static_cast<int>(keyValue) : -1, manifest["mode"].toString() == "minor", 1.f,
                          static_cast<bool>(manifest.getProperty("modeKnown", true))};
    s.rootMidi = midiValue.isInt() ? std::clamp(static_cast<int>(midiValue), -1, 127) : -1;
    if (suppliedKey.valid() || s.rootMidi >= 0) {
        s.features.key = suppliedKey;
        s.keyOrigin = "manifest";
        return s;
    }
    if (filenameMetadata) s.rootMidi = filenameMetadata->rootMidi;
    const auto namedKey = filenameMetadata ? filenameMetadata->key : keyInName(s.name, &s.rootMidi);
    if (namedKey.valid() || s.rootMidi >= 0) {
        s.features.key = namedKey;
        s.keyOrigin = "filename";
    } else if ((!s.loop() || s.features.key.certainty < .40f) && s.features.dominantMidi >= 0) {
        s.rootMidi = s.features.dominantMidi;
        s.features.key = {};
        s.keyOrigin = "audio";
    } else if (s.features.key.valid() && (s.category != "drums" || s.features.key.certainty >= .55f)) {
        s.keyOrigin = "audio";
    } else s.features.key = {};
    return s;
}

String queryWords(const String& query) {
    juce::StringArray words;
    String current;
    for (const auto c : query.substring(0, 120)) {
        if (juce::CharacterFunctions::isLetterOrDigit(c)) current += juce::String::charToString(c);
        else if (current.isNotEmpty()) { words.add("\"" + current + "\"*"); current.clear(); }
    }
    if (current.isNotEmpty()) words.add("\"" + current + "\"*");
    return words.joinIntoString(" AND ", 0, 12);
}

struct Description {
    Query query;
    juce::StringArray traits;
    bool conflict = false;
};

Description describe(Query query) {
    query.describe = false;
    auto text = query.text.trim().toLowerCase().substring(0, 120);
    auto local = [](const char* value) { return String::fromUTF8(value); };
    text = text.replace(local("минор"), "minor").replace(local("мажор"), "major")
        .replace(local("♯"), "#").replace(local("♭"), "b").replace("one-shot", "oneshot")
        .replace("hi-hat", "hihat").replace("hip-hop", "hip hop");
    const auto set = [](String& field, const String& value, bool& conflict) {
        if (field.isNotEmpty() && field != value) conflict = true;
        else field = value;
    };
    Description out{std::move(query)};
    auto& q = out.query;
    const auto bpm = bpmInName(text);
    auto removePattern = [&](const std::regex& pattern) {
        text = String::fromUTF8(std::regex_replace(text.toStdString(), pattern, " ").c_str());
    };
    if (bpm > 0) {
        q.minBpm = q.minBpm > 0 ? std::max(q.minBpm, bpm - 2) : bpm - 2;
        q.maxBpm = q.maxBpm > 0 ? std::min(q.maxBpm, bpm + 2) : bpm + 2;
        out.conflict |= q.minBpm > q.maxBpm;
        static const std::regex tempo(R"(\b[0-9]{2,3}(?:\.[0-9]+)?\s*bpm\b)");
        removePattern(tempo);
    }
    static const std::regex mode(R"(\b[a-g][#b]?(?:[ -]+(?:sharp|flat))?[ -]*(?:major|minor|maj|min|m)\b)");
    if (std::regex_search(text.toStdString(), mode)) {
        const auto key = keyInName(text);
        if (key.valid()) {
            out.conflict |= q.key.valid() && (q.key.root != key.root || (!q.eitherMode && q.key.minor != key.minor));
            out.conflict |= q.minorOnly.has_value() && *q.minorOnly != key.minor;
            q.key = key;
            q.eitherMode = false;
            q.minorOnly.reset();
            removePattern(mode);
        }
    }
    auto words = juce::StringArray::fromTokens(text, " ,_./;:!?\t", "");
    q.text.clear();
    const juce::StringArray stop{"a", "an", "the", "with", "and", "in", "at", "for", "me", "find",
        local("на"), local("в"), local("с"), local("для"), local("и"), local("найди"), local("нужен"), local("нужна")};
    for (const auto& word : words) {
        if (word.isEmpty() || stop.contains(word)) continue;
        const auto matches = [&](std::initializer_list<const char*> names) {
            return std::any_of(names.begin(), names.end(), [&](const char* name) { return word == local(name); });
        };
        String role, field, trait;
        if (matches({"kick", "kicks", "бочка", "бочку", "бочки", "кик", "кики"})) role = "kick";
        else if (matches({"snare", "snares", "снейр", "снейры"})) role = "snare";
        else if (matches({"clap", "claps", "клэп", "клэпы", "клап", "хлопок"})) role = "clap";
        else if (matches({"hihat", "hat", "hats", "хэт", "хэты", "хет"})) role = "hat";
        else if (matches({"perc", "percussion", "перкуссия", "перкуссию"})) role = "perc";
        else if (matches({"loop", "loops", "луп", "лупы", "лупов"})) set(q.kind, "loop", out.conflict);
        else if (matches({"oneshot", "oneshots", "shot", "ваншот", "одиночный", "одиночные"})) set(q.kind, "shot", out.conflict);
        else if (matches({"bass", "sub", "808", "бас", "басовый", "басовые", "баса"})) field = "bass";
        else if (matches({"drum", "drums", "ударные", "барабаны", "барабанный"})) field = "drums";
        else if (matches({"texture", "textures", "ambience", "atmospheric", "атмосфера", "атмосферный", "текстура"})) field = "texture";
        else if (matches({"effect", "effects", "fx", "эффекты", "эффект"})) field = "fx";
        else if (matches({"melody", "melodic", "мелодия", "мелодический", "мелодические"})) field = "melody";
        else if (matches({"dark", "warm", "deep", "soft", "тёмный", "темный", "тёплый", "мягкий", "глубокий"})) trait = "warm";
        else if (matches({"bright", "crisp", "airy", "яркий", "звонкий", "воздушный"})) trait = "bright";
        else if (matches({"punchy", "tight", "резкий", "плотный"})) trait = "attack";
        else if (matches({"acoustic", "акустический", "акустическая", "акустические"})) q.text += " acoustic";
        else if (matches({"electronic", "электронный", "электронная", "электронные"})) q.text += " electronic";
        else if (matches({"piano", "keys", "пианино", "пиано", "клавиши"})) set(q.instrument, "keys", out.conflict);
        else if (matches({"guitar", "guitars", "гитара", "гитары", "гитару"})) set(q.instrument, "guitars", out.conflict);
        else if (matches({"strings", "струнные"})) set(q.instrument, "strings", out.conflict);
        else if (matches({"vocals", "vocal", "вокал"})) set(q.instrument, "vocals", out.conflict);
        else if (matches({"synth", "synths", "синт", "синтезатор"})) set(q.instrument, "synths", out.conflict);
        else q.text += " " + word;
        if (role.isNotEmpty()) {
            set(q.drumRole, role, out.conflict);
            field = "drums";
        }
        if (field.isNotEmpty()) set(q.category, field, out.conflict);
        if (trait.isNotEmpty()) out.traits.addIfNotAlreadyThere(trait);
    }
    q.text = q.text.trim();
    return out;
}

float traitScore(const Sample& s, const juce::StringArray& traits) {
    float score = 0;
    for (const auto& trait : traits) {
        if (trait == "bright") score += s.features.tone[1];
        if (trait == "warm") score += 1.f - s.features.tone[1];
        if (trait == "attack") score += 1.f - s.features.tone[3];
    }
    return score;
}

void instrumentFilter(sqlite3_context* context, int, sqlite3_value** arguments) {
    const auto get = [&](int i) {
        const auto* raw = sqlite3_value_text(arguments[i]);
        return raw ? String::fromUTF8(reinterpret_cast<const char*>(raw)) : String{};
    };
    Sample sample;
    sample.name = get(0);
    sample.tags = get(1);
    sample.category = get(2);
    sample.kind = get(3);
    const auto role = get(5);
    sqlite3_result_int(context, matchesInstrument(sample, get(4)) && (role.isEmpty() || drumRole(sample) == role));
}
}

namespace {
File userDataFolder() {
#ifdef _WIN32
    const auto local = juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {});
    if (File::isAbsolutePath(local)) return File(local);
#endif
    return File::getSpecialLocation(File::userApplicationDataDirectory);
}

File previousProfile() { return userDataFolder().getChildFile("V Takt"); }
File currentProfile() { return userDataFolder().getChildFile("Loop Meridian"); }

File installedPath(const juce::Identifier& property) {
#ifdef _WIN32
    const auto path = juce::WindowsRegistry::getValue("HKEY_LOCAL_MACHINE\\SOFTWARE\\Loop Meridian\\" +
        property.toString(), {}, juce::WindowsRegistry::WoW64_64bit);
    return File::isAbsolutePath(path) ? File(path) : File{};
#else
    juce::ignoreUnused(property);
    return {};
#endif
}

void migrateCatalog(const File& target, const File& previous) {
    if (target.existsAsFile() || !previous.existsAsFile()) return;
    juce::TemporaryFile copy(target);
    bool copied = false;
    {
        DB oldIndex(previous, true), newIndex(copy.getFile());
        if (oldIndex.handle && newIndex.handle) {
            if (auto* snapshot = sqlite3_backup_init(newIndex.handle, "main", oldIndex.handle, "main")) {
                const auto result = sqlite3_backup_step(snapshot, -1);
                copied = sqlite3_backup_finish(snapshot) == SQLITE_OK && result == SQLITE_DONE;
            }
        }
    }
    if (copied) copy.overwriteTargetFileWithTemporary();
}

File moduleFile() {
#ifdef _WIN32
    static int moduleMarker;
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&moduleMarker), &module)) {
        wchar_t pathBuffer[32768]{};
        if (const auto n = GetModuleFileNameW(module, pathBuffer, static_cast<DWORD>(std::size(pathBuffer)));
            n > 0 && n < std::size(pathBuffer))
            return File(String(pathBuffer));
    }
#endif
    return File{};
}
}

File Library::defaultDirectory() {
    const auto directory = currentProfile();
    const auto stateFile = directory.getChildFile("desktop-state.json");
    const auto oldState = previousProfile().getChildFile("desktop-state.json");
    if (!stateFile.existsAsFile() && oldState.existsAsFile()) {
        juce::InterProcessLock lock("Loop Meridian Profile Migration");
        const juce::InterProcessLock::ScopedLockType guard(lock);
        if (guard.isLocked() && !stateFile.existsAsFile() && directory.createDirectory().wasOk()) {
            juce::TemporaryFile copy(stateFile);
            if (oldState.copyFileTo(copy.getFile())) copy.overwriteTargetFileWithTemporary();
        }
    }
    return directory;
}

File Library::findBank() {
    const auto module = moduleFile();
    const auto valid = [](const File& folder) { return folder.getChildFile("manifest.json").existsAsFile(); };
    const auto overridePath = juce::SystemStats::getEnvironmentVariable("VTAKT_BANK", {});
    if (File::isAbsolutePath(overridePath) && valid(File(overridePath))) return File(overridePath);
    if (const auto configured = installedPath("appPath"); configured != File{}) {
        if (const auto bank = configured.getChildFile("Bank"); valid(bank)) return bank;
    }
    for (const auto& profile : {currentProfile(), previousProfile()}) {
        const auto path = profile.getChildFile("bank-location.txt").loadFileAsString().trim();
        if (File::isAbsolutePath(path) && valid(File(path))) return File(path);
    }
    auto portable = module.getParentDirectory();
    if (module.hasFileExtension("vst3")) {
        portable = portable.getParentDirectory().getParentDirectory().getParentDirectory();
    }
    if (const auto local = portable.getChildFile("Bank"); valid(local)) return local;
    const auto programFiles = juce::SystemStats::getEnvironmentVariable("ProgramFiles", {});
    if (File::isAbsolutePath(programFiles)) {
        const auto programs = File(programFiles);
        for (const auto* path : {"Loop Meridian/Bank", "V Takt/Bank"})
            if (const auto installed = programs.getChildFile(path); valid(installed)) return installed;
    }
    if (module.hasFileExtension("vst3"))
        return module.getParentDirectory().getSiblingFile("Resources").getChildFile("Bank");
    return {};
}

File Library::findSamplesDirectory() {
    if (const auto configured = installedPath("samplesPath"); configured != File{}) return configured;
#ifdef _WIN32
    if (File("F:/").isDirectory()) return File("F:/Loop Meridian/Samples");
    return File::getSpecialLocation(File::commonDocumentsDirectory).getChildFile("Loop Meridian/Samples");
#else
    return currentProfile().getChildFile("Samples");
#endif
}

File Library::desktopExecutable() {
    if (const auto configured = installedPath("appPath"); configured != File{})
        if (const auto app = configured.getChildFile("Loop Meridian.exe"); app.existsAsFile()) return app;
    const auto programs = juce::SystemStats::getEnvironmentVariable("ProgramFiles", {});
    if (File::isAbsolutePath(programs)) {
        for (const auto* name : {"Loop Meridian/Loop Meridian.exe", "V Takt/Loop Meridian.exe", "V Takt/V Takt.exe"})
            if (const auto installed = File(programs).getChildFile(name); installed.existsAsFile()) return installed;
    }
    auto location = moduleFile();
    if (location.hasFileExtension("vst3"))
        for (int i = 0; i < 3; ++i) location = location.getParentDirectory();
    for (const auto* name : {"Loop Meridian.exe", "V Takt.exe"})
        if (const auto portable = location.getSiblingFile(name); portable.existsAsFile()) return portable;
    return {};
}

bool Library::supported(const File& file) { return file.hasFileExtension("wav;wave;aif;aiff;flac"); }

std::unique_ptr<juce::AudioFormatReader> Library::readerFor(const File& file) {
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(file));
}

Library::Library() : Library(defaultDirectory(), findBank(), findSamplesDirectory()) {}
Library::Library(File directory, File bank, File samples)
    : directory_(std::move(directory)), bank_(std::move(bank)), samplesDirectory_(std::move(samples)) {
    jobs_.addJob([this] { begin(); });
}
Library::~Library() {
    closing_ = true;
    stopTimer();
    jobs_.removeAllJobs(true, -1);
}

void Library::begin() {
    directory_.createDirectory();
    if (directory_ == currentProfile() && !indexFile().existsAsFile()) {
        juce::InterProcessLock lock("Loop Meridian Profile Migration");
        const juce::InterProcessLock::ScopedLockType guard(lock);
        if (guard.isLocked()) migrateCatalog(indexFile(), previousProfile().getChildFile(indexFile().getFileName()));
    }
    DB db(indexFile());
    if (!db.exec(schema)) {
        const juce::ScopedLock lock(lock_);
        status_.skipped = 1;
        status_.examples.add("SQLite");
        ++revision_;
        return;
    }
    rememberExistingBanks();
    if (bank_.isDirectory()) scan(bank_, true);
    rescan();
}

void Library::addFolder(File directory) {
    if (usesSampleFolder(directory)) return;
    if (!closing_ && directory.isDirectory()) jobs_.addJob([this, directory = std::move(directory)] {
        scan(directory, false);
        checkMidiFiles();
    });
}

bool Library::usesSampleFolder(const File& path) const {
    return samplesDirectory_ != File{} && (path == samplesDirectory_ || path.isAChildOf(samplesDirectory_));
}

void Library::startSampleImport() {
    if (samplesDirectory_ == File{} || isTimerRunning()) return;
    startTimer(2000);
    timerCallback();
}

void Library::timerCallback() {
    if (closing_ || sampleCheckQueued_.exchange(true)) return;
    jobs_.addJob([this] {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (now >= nextMidiCheck_) {
            nextMidiCheck_ = now + 3000;
            checkMidiFiles();
        }
        checkSampleFolder();
        if (now >= nextMissingCheck_) {
            nextMissingCheck_ = now + 10000;
            checkMissingFiles();
        }
        sampleCheckQueued_ = false;
    });
}

void Library::checkMissingFiles() {
    std::vector<std::pair<File, juce::int64>> missing;
    {
        DB db(indexFile(), true);
        Stmt files(db, "SELECT path,modified FROM samples WHERE bank=0 AND available=1;");
        while (!closing_ && files.row()) {
            const auto path = files.text(0);
            if (path.startsWith("\\\\")) continue;
            const File file(path);
            if (!file.existsAsFile()) missing.emplace_back(file, files.number(1));
        }
    }
    if (missing.empty() || closing_) return;
    DB db(indexFile());
    if (!db.exec("BEGIN IMMEDIATE;")) return;
    for (const auto& [file, modified] : missing) {
        if (file.existsAsFile()) continue;
        Stmt update(db, "UPDATE samples SET available=0 WHERE path=? AND modified=? AND bank=0 AND available=1;");
        update.text(1, file.getFullPathName());
        update.number(2, modified);
        update.done();
    }
    if (db.exec("COMMIT;")) ++revision_;
}

void Library::checkSampleFolder() {
    if (closing_) return;
#ifdef _WIN32
    const auto drive = samplesDirectory_.getFullPathName().substring(0, 3);
    if (drive.endsWith(":\\") && !File(drive).isDirectory()) return;
#endif
    if (!samplesDirectory_.isDirectory() && samplesDirectory_.createDirectory().failed()) return;
    FolderSnapshot current;
    for (const auto& entry : juce::RangedDirectoryIterator(samplesDirectory_, true, "*", File::findFiles,
            File::FollowSymlinks::no)) {
        if (closing_) return;
        const auto& file = entry.getFile();
        if (supported(file)) current.emplace(file.getFullPathName(),
            std::pair{entry.getFileSize(), entry.getModificationTime().toMilliseconds()});
    }
    if (!observedSamples_ || current != *observedSamples_) {
        observedSamples_ = std::move(current);
        return;
    }
    if ((!indexedSamples_ || current != *indexedSamples_) && scan(samplesDirectory_, false, &current))
        indexedSamples_ = std::move(current);
}

void Library::rescan() {
    if (closing_) return;
    jobs_.addJob([this] {
        DB db(indexFile(), true);
        std::vector<File> roots;
        {
            Stmt select(db, "SELECT path FROM roots WHERE bank=0 ORDER BY path;");
            while (select.row()) roots.emplace_back(select.text(0));
        }
#ifdef _WIN32
        if (directory_ == currentProfile()) {
            const File previousSamples("F:/V Takt/Content/My Samples");
            if (previousSamples.isDirectory() && std::find(roots.begin(), roots.end(), previousSamples) == roots.end())
                roots.push_back(previousSamples);
        }
#endif
        if (createdDirectory().isDirectory() && std::find(roots.begin(), roots.end(), createdDirectory()) == roots.end())
            roots.push_back(createdDirectory());
        for (const auto& downloads : {freesoundDirectory(), openCatalogDirectory()})
            if (!usesSampleFolder(downloads) && downloads.isDirectory() &&
                std::find(roots.begin(), roots.end(), downloads) == roots.end()) roots.push_back(downloads);
        for (const auto& root : roots) {
            if (closing_) return;
            if (!usesSampleFolder(root)) scan(root, false);
        }
    });
}
File Library::exportDirectory() const { return directory_.getChildFile("Export"); }
File Library::createdDirectory() const { return directory_.getChildFile("Created"); }
File Library::freesoundDirectory() const {
    return (samplesDirectory_ != File{} ? samplesDirectory_ : directory_).getChildFile("Freesound");
}
File Library::openCatalogDirectory() const {
    return (samplesDirectory_ != File{} ? samplesDirectory_ : directory_).getChildFile("Open Catalog");
}
File Library::midiDirectory() const {
    return (samplesDirectory_ != File{} ? samplesDirectory_ : directory_).getChildFile("MIDI");
}

std::vector<File> Library::importFolders() const {
    std::vector<File> folders;
    if (samplesDirectory_ != File{}) folders.push_back(samplesDirectory_);
    DB db(indexFile(), true);
    Stmt roots(db, "SELECT path FROM roots WHERE bank=0 ORDER BY path;");
    while (roots.row()) {
        const File folder(roots.text(0));
        if (folder != createdDirectory() && !usesSampleFolder(folder)) folders.push_back(folder);
    }
    return folders;
}

std::map<String, std::vector<File>> Library::sampleLocations() const {
    DB db(indexFile(), true);
    Stmt rows(db, "SELECT hash,path FROM samples WHERE bank=0 AND available=1;");
    std::map<String, std::vector<File>> locations;
    while (rows.row()) locations[rows.text(0)].emplace_back(rows.text(1));
    return locations;
}

bool Library::canGroupBanks(const File& root) const {
    return root == samplesDirectory_ || root.getFileName().equalsIgnoreCase("My Samples");
}

bool Library::isNewBank(const File& root, const File& folder) const {
    if (!canGroupBanks(root) || folder.getParentDirectory() != root || folder == freesoundDirectory() ||
        folder == openCatalogDirectory() || folder == midiDirectory()) return false;
    const juce::ScopedLock lock(lock_);
    return !existingBanks_.contains(folder.getFullPathName());
}

void Library::rememberExistingBanks() {
    const auto receipt = directory_.getChildFile("existing-banks-v1.json");
    juce::InterProcessLock lock("Loop Meridian Folder Groups");
    const juce::InterProcessLock::ScopedLockType guard(lock);
    if (!guard.isLocked()) return;
    auto entries = juce::JSON::parse(receipt);
    if (!entries.isArray()) {
        juce::Array<juce::var> baseline;
        const auto roots = importFolders();
        const auto locations = sampleLocations();
        std::set<String> folders;
        for (const auto& [hash, files] : locations)
            for (const auto& file : files)
                for (const auto& root : roots) {
                    if (!canGroupBanks(root) || !file.isAChildOf(root)) continue;
                    const auto relative = file.getRelativePathFrom(root);
                    const auto slash = relative.indexOfAnyOf("/\\");
                    if (slash > 0) folders.insert(root.getChildFile(relative.substring(0, slash)).getFullPathName());
                }
        for (const auto& folder : folders) baseline.add(folder);
        entries = juce::var(baseline);
        receipt.replaceWithText(juce::JSON::toString(entries, true));
    }
    if (const auto* paths = entries.getArray()) {
        const juce::ScopedLock guardMemory(lock_);
        for (const auto& path : *paths) existingBanks_.add(path.toString());
    }
}

std::vector<ImportedMidi> Library::importedMidi() const {
    const juce::ScopedLock lock(lock_);
    return midiFiles_;
}

void Library::checkMidiFiles() {
    using namespace juce;
    if (closing_) return;
    auto roots = importFolders();
    const auto bundled = bank_.getChildFile("MIDI");
    if (bundled.isDirectory()) roots.push_back(bundled);
    if (samplesDirectory_ == File{} && midiDirectory().isDirectory()) roots.push_back(midiDirectory());
    std::set<String> seen;
    bool changed = false;
    for (const auto& root : roots) {
        if (!root.isDirectory() || root == openCatalogDirectory() || root == freesoundDirectory()) continue;
        for (const auto& entry : RangedDirectoryIterator(root, true, "*.mid;*.midi", File::findFiles,
                File::FollowSymlinks::no)) {
            if (closing_) return;
            const auto file = entry.getFile();
            const auto path = file.getFullPathName();
            if (!file.hasFileExtension("mid;midi") || !seen.insert(path).second) continue;
            const auto stamp = std::pair{entry.getFileSize(), entry.getModificationTime().toMilliseconds()};
            const auto previous = midiIndex_.find(path);
            if (previous != midiIndex_.end() && previous->second.stamp == stamp) continue;
            changed = true;
            auto& current = midiIndex_[path];
            current = {stamp, {}};
            if (stamp.first < 14 || stamp.first > 8 * 1024 * 1024) continue;
            FileInputStream stream(file);
            MidiFile parsed;
            if (!stream.openedOk() || !parsed.readFrom(stream) || parsed.getNumTracks() == 0) continue;

            const auto relative = StringArray::fromTokens(file.getParentDirectory().getRelativePathFrom(root), "/\\", "");
            const bool insideBank = !relative.isEmpty() && relative[0] != ".";
            auto name = file.getFileNameWithoutExtension();
            auto bank = insideBank ? relative[0] : root.getFileName();
            auto folder = insideBank ? file.getParentDirectory().getRelativePathFrom(root.getChildFile(bank)) : String{};
            if (folder == ".") folder.clear();
            const auto token = name.fromLastOccurrenceOf(" - ", false, false);
            auto id = 1 + static_cast<int64>(static_cast<uint64>(path.hashCode64()) & 0x0000ffffffffffffULL);
            if (file.isAChildOf(midiDirectory()) && token.length() >= 9 && token.length() <= 15 && token.containsOnly("0123456789")) {
                id = -token.getLargeIntValue();
                name = name.upToLastOccurrenceOf(" - ", false, false);
                const auto groups = StringArray::fromTokens(file.getParentDirectory().getRelativePathFrom(midiDirectory()), "/\\", "");
                if (!groups.isEmpty() && groups[0] != ".") {
                    bank = groups[0];
                    folder = groups.size() > 1 ? groups[1] : String{};
                }
            }
            const auto fromName = metadataInSampleName(name + " " + folder + " " + bank);
            auto bpm = fromName.bpm;
            auto key = fromName.key;
            MidiMessageSequence events;
            parsed.findAllTempoEvents(events);
            if (auto* first = events.getEventPointer(0)) {
                const auto seconds = first->message.getTempoSecondsPerQuarterNote();
                if (seconds > 0) bpm = 60.0 / seconds;
            }
            events.clear();
            parsed.findAllKeySigEvents(events);
            if (auto* first = events.getEventPointer(0)) {
                const auto flats = first->message.getKeySignatureNumberOfSharpsOrFlats();
                const auto minor = !first->message.isKeySignatureMajorKey();
                if (flats >= -7 && flats <= 7) key = {(60 + 7 * flats + (minor ? 9 : 0)) % 12, minor, 1.f};
            }
            const auto builtIn = root == bundled;
            auto meter = midiMeter(parsed);
            if (!meter.valid()) meter = meterInName(name + " " + folder);
            double duration = 0.;
            auto pattern = midiPattern(parsed, &duration);
            const auto description = name + " " + folder + " " + bank;
            auto instrument = builtIn ? String("Drums") : midiInstrument(parsed, description);
            Sample genreSample;
            genreSample.name = name;
            genreSample.tags = folder + " " + bank;
            const auto genre = builtIn ? folder.upToFirstOccurrenceOf("\\", false, false) : genresFor(genreSample).labels.joinIntoString(" / ");
            if (instrument == "Drums") key = {};
            const auto part = instrument == "Drums" ? (name.containsWholeWordIgnoreCase("fill") ? "Fill" : "Groove") : "Melody";
            if (builtIn && name.contains(" - ")) name = name.upToFirstOccurrenceOf(" - ", false, false);
            current.midi = ImportedMidi{id, file, name, bank, folder, std::move(pattern), bpm, key,
                duration, meter, std::move(instrument), genre, part, builtIn};
        }
    }
    if (closing_) return;
    changed = std::erase_if(midiIndex_, [&](const auto& entry) { return !seen.contains(entry.first); }) > 0 || changed;
    if (!changed) return;
    std::vector<ImportedMidi> result;
    for (const auto& [path, entry] : midiIndex_)
        if (entry.midi) result.push_back(*entry.midi);
    const juce::ScopedLock lock(lock_);
    midiFiles_ = std::move(result);
    ++midiRevision_;
}

bool Library::scan(File folder, bool isBank, const FolderSnapshot* expectedFiles) {
    if (closing_) return false;
    DB db(indexFile());
    if (!db.handle) return false;
    const auto root = folder.getFullPathName();
    const auto stamp = juce::Time::getMillisecondCounterHiRes() * 1000;
    Stmt registerRoot(db, "INSERT INTO roots(path,bank) VALUES(?,?) ON CONFLICT(path) DO UPDATE SET bank=excluded.bank WHERE roots.bank<>excluded.bank;");
    registerRoot.text(1, root); registerRoot.number(2, isBank);
    if (!registerRoot.done()) return false;
    const bool rootChanged = sqlite3_changes(db.handle) > 0;
    auto candidates = std::vector<std::pair<File, juce::var>>{};
    juce::var cached;
    if (isBank) {
        const auto manifest = juce::JSON::parse(folder.getChildFile("manifest.json"));
        const auto entries = manifest["samples"];
        if (const auto* array = entries.getArray())
            for (const auto& entry : *array)
                candidates.emplace_back(folder.getChildFile(entry["file"].toString()), entry);
        cached = juce::JSON::parse(folder.getChildFile("features.json"));
    } else if (expectedFiles) {
        candidates.reserve(expectedFiles->size());
        const auto freesound = freesoundDirectory();
        const auto open = openCatalogDirectory();
        for (const auto& entry : *expectedFiles) {
            File file(entry.first);
            const auto parent = file.getParentDirectory();
            juce::var metadata;
            if (parent == freesound || parent == open) {
                metadata = juce::JSON::parse(file.withFileExtension("json"));
                if (metadata["source"].toString() != (parent == open ? "Open Catalog" : "Freesound"))
                    metadata = juce::var{};
            }
            candidates.emplace_back(std::move(file), std::move(metadata));
        }
    } else if (folder.isDirectory()) {
        const auto created = folder == createdDirectory() ||
            (directory_ == currentProfile() && folder == previousProfile().getChildFile("Created"));
        for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*", File::findFiles,
                File::FollowSymlinks::no)) {
            if (closing_) return false;
            const auto file = entry.getFile();
            if (!supported(file) || usesSampleFolder(file)) continue;
            if (folder == freesoundDirectory() || folder == openCatalogDirectory()) {
                auto meta = juce::JSON::parse(file.withFileExtension("json"));
                if (meta["source"].toString() == (folder == openCatalogDirectory() ? "Open Catalog" : "Freesound"))
                    candidates.emplace_back(file, std::move(meta));
            } else if (!created) candidates.emplace_back(file, juce::var{});
            else if (auto meta = juce::JSON::parse(file.withFileExtension("json")); meta["source"].toString() == "Created")
                candidates.emplace_back(file, std::move(meta));
        }
    }
    ScanStatus report;
    report.running = true;
    report.bank = isBank;
    report.total = static_cast<int>(candidates.size());
    auto publish = [&] { const juce::ScopedLock lock(lock_); status_ = report; };
    publish();
    bool changed = rootChanged, dirty = false, stable = true;
    std::set<String> verifiedPaths;
    Stmt check(db, "SELECT bytes,modified,available,hash,folder,json_extract(data,'$.sampleFolder'),"
                   " json_extract(data,'$.filenameMetadataVersion'),bpm"
                   " FROM samples WHERE path=? AND json_extract(data,'$.analysisVersion')=?"
                   " AND (json_extract(data,'$.duration')>? OR json_extract(data,'$.rootMidi')>=0"
                   " OR json_extract(data,'$.features.key')>=0 OR json_extract(data,'$.shortPitchVersion')>=?);");
    Stmt restored(db, "UPDATE samples SET available=1,stamp=? WHERE path=? AND folder=? AND available=0 AND bytes=? AND modified=?;");
    check.number(2, analysisVersion);
    check.real(3, shortPitchSeconds);
    check.number(4, shortPitchVersion);
    restored.number(1, static_cast<juce::int64>(stamp));
    restored.text(3, root);
    for (const auto& [file, provided] : candidates) {
        if (closing_) break;
        const auto filename = file.getFullPathName();
        const auto size = file.getSize();
        const auto time = file.getLastModificationTime().toMilliseconds();
        if (expectedFiles && expectedFiles->at(filename) != std::pair{size, time}) {
            stable = false;
            continue;
        }
        const auto knownHash = isBank ? provided["sha256"].toString() : String{};
        const auto filenameMetadata = !provided.isObject() ? std::optional{metadataInSampleName(file.getFileNameWithoutExtension())}
            : provided["source"].toString() == "Freesound" ? std::optional{metadataInSampleName(provided["name"].toString())}
            : std::optional<SampleNameMetadata>{};
        const auto needsFilenameMetadata = filenameMetadata && filenameMetadata->usesPositionalMetadata;
        const auto explicitTempo = filenameMetadata && filenameMetadata->bpm > 0
            ? bpmInName(provided.isObject() ? provided["name"].toString() : file.getFileNameWithoutExtension()) : 0.0;
        bool unchanged = false;
        bool available = false;
        if (size > 0) {
            check.text(1, filename);
            unchanged = check.row() && check.number(0) == size && check.number(1) == time &&
                check.text(4) == root && (knownHash.isEmpty() || check.text(3) == knownHash) &&
                (!expectedFiles || check.number(5) == 1) &&
                (!needsFilenameMetadata || check.number(6) >= filenameMetadataVersion) &&
                (explicitTempo <= 0 || std::abs(check.real(7) - explicitTempo) < .001);
            available = unchanged && check.number(2) == 1;
            check.reset();
        }
        if (unchanged) {
            verifiedPaths.insert(filename);
            if (!available) {
                restored.text(2, filename);
                restored.number(4, size);
                restored.number(5, time);
                if (!restored.done()) stable = false;
                else if (sqlite3_changes(db.handle) > 0) dirty = changed = true;
                restored.reset();
            }
        } else {
            std::optional<Sample> examined;
            if (size > 0 && size <= 1024LL * 1024 * 1024) {
                if (const auto* cache = cached.getDynamicObject(); cache && knownHash.isNotEmpty()) {
                    const auto entry = cache->getProperty(juce::Identifier(knownHash));
                    if (currentFeatureEntry(entry)) examined = decodeSample(entry);
                }
                if (!examined) {
                    const auto hints = expectedFiles && file.getParentDirectory() != folder
                        ? file.getParentDirectory().getRelativePathFrom(folder).replaceCharacters("/\\_-", "    ") : String{};
                    examined = inspect(file, provided, {}, hints, filenameMetadata ? &*filenameMetadata : nullptr);
                }
            }
            if (expectedFiles && (file.getSize() != size || file.getLastModificationTime().toMilliseconds() != time)) {
                stable = false;
                continue;
            }
            if (examined && (knownHash.isEmpty() || examined->hash == knownHash)) {
                const auto& s = *examined;
                Stmt insert(db, R"SQL(
INSERT INTO samples(path,folder,hash,bytes,modified,available,bank,stamp,name,tags,category,kind,source,bpm,tonic,minor,data)
VALUES(?,?,?,?,?,1,?,?,?,?,?,?,?,?,?,?,?)
ON CONFLICT(path) DO UPDATE SET folder=excluded.folder,hash=excluded.hash,
bytes=excluded.bytes,modified=excluded.modified,available=1,bank=excluded.bank,stamp=excluded.stamp,
name=excluded.name,tags=excluded.tags,category=excluded.category,kind=excluded.kind,source=excluded.source,
bpm=excluded.bpm,tonic=excluded.tonic,minor=excluded.minor,data=excluded.data;
)SQL");
                insert.text(1, filename); insert.text(2, root); insert.text(3, s.hash);
                insert.number(4, size); insert.number(5, time); insert.number(6, isBank);
                insert.number(7, static_cast<juce::int64>(stamp)); insert.text(8, s.name); insert.text(9, s.tags);
                insert.text(10, s.category); insert.text(11, s.kind); insert.text(12, s.source);
                insert.real(13, s.features.bpm);
                insert.number(14, s.rootMidi >= 0 ? s.rootMidi % 12 : s.features.key.root);
                insert.number(15, s.rootMidi >= 0 || !s.features.key.modeKnown ? -1 : s.features.key.minor);
                auto metadata = encodeSample(s);
                if (expectedFiles) metadata.getDynamicObject()->setProperty("sampleFolder", 1);
                if (needsFilenameMetadata)
                    metadata.getDynamicObject()->setProperty("filenameMetadataVersion", filenameMetadataVersion);
                insert.text(16, juce::JSON::toString(metadata, true));
                if (insert.done()) {
                    dirty = changed = true;
                    verifiedPaths.insert(filename);
                }
                else {
                    stable = false;
                    ++report.skipped;
                    if (report.examples.size() < 5) report.examples.add(file.getFileName() + " (SQLite)");
                }
            } else {
                ++report.skipped;
                if (report.examples.size() < 5) report.examples.add(file.getFileName());
            }
        }
        ++report.indexed;
        if ((report.indexed % 24) == 0) {
            publish();
            if (dirty) { ++revision_; dirty = false; }
        }
    }
    if (!closing_ && stable) {
        std::vector<std::pair<String, juce::int64>> unverified;
        {
            Stmt listed(db, "SELECT path,stamp FROM samples WHERE folder=? AND stamp<=? AND available=1;");
            listed.text(1, root);
            listed.number(2, static_cast<juce::int64>(stamp));
            while (listed.row()) {
                const auto path = listed.text(0);
                if (!verifiedPaths.contains(path)) unverified.emplace_back(path, listed.number(1));
            }
        }
        Stmt missing(db, "UPDATE samples SET available=0 WHERE path=? AND folder=? AND stamp=? AND available=1;");
        missing.text(2, root);
        for (const auto& [path, seen] : unverified) {
            missing.text(1, path);
            missing.number(3, seen);
            if (!missing.done()) stable = false;
            else report.missing += sqlite3_changes(db.handle);
            missing.reset();
        }
        if (isBank) {
            Stmt superseded(db, "UPDATE samples SET available=0 WHERE bank=1 AND folder<>? AND available<>0;");
            superseded.text(1, root);
            if (superseded.done() && sqlite3_changes(db.handle) > 0) changed = true;
        }
    }
    report.running = false;
    publish();
    if (changed || report.missing > 0) ++revision_;
    return !closing_ && stable;
}

std::vector<Sample> Library::search(const Query& q) const {
    if (q.describe && q.text.trim().isNotEmpty()) {
        auto exact = q;
        exact.describe = false;
        auto hits = search(exact);
        if (!hits.empty()) return hits;
        auto parsed = describe(q);
        if (parsed.conflict) return {};
        hits = search(parsed.query);
        if (!parsed.traits.isEmpty())
            std::stable_sort(hits.begin(), hits.end(), [&](const Sample& a, const Sample& b) {
                return traitScore(a, parsed.traits) > traitScore(b, parsed.traits);
            });
        return hits;
    }
    DB db(indexFile(), true);
    if (!db.handle) return {};
    if (sqlite3_create_function_v2(db.handle, "vt_instrument", 6, SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr,
        instrumentFilter, nullptr, nullptr, nullptr) != SQLITE_OK) return {};
    const auto words = queryWords(q.text);
    const auto sql = String(R"SQL(
SELECT s.path,s.available,s.data, f.hash IS NOT NULL,s.folder FROM samples s
LEFT JOIN favorites f ON s.hash=f.hash
WHERE (s.available=1 OR (?13=0 AND s.bank=0)) AND (?1='' OR s.category=?1) AND (?2='' OR s.kind=?2) AND (?3='' OR s.source=?3)
AND (?4=0 OR f.hash IS NOT NULL) AND (?5=0 OR s.bpm>=?5) AND (?6=0 OR s.bpm BETWEEN 1 AND ?6)
AND (?7<0 OR s.tonic=?7)
AND (?8<0 OR (s.tonic>=0 AND (s.minor=?8 OR (?7>=0 AND s.minor=-1))))
AND ((?10='' AND ?11='') OR vt_instrument(s.name,s.tags,s.category,s.kind,?10,?11)) AND s.hash<>?12
)SQL") + (words.isEmpty() ? "" : " AND s.id IN (SELECT rowid FROM search WHERE search MATCH ?9) ") +
        " AND s.id=(SELECT dup.id FROM samples dup WHERE dup.hash=s.hash AND (dup.available=1 OR (?13=0 AND dup.bank=0)) "
        " AND (?1='' OR dup.category=?1) AND (?2='' OR dup.kind=?2) AND (?3='' OR dup.source=?3) "
        " AND (?5=0 OR dup.bpm>=?5) AND (?6=0 OR dup.bpm BETWEEN 1 AND ?6) "
        " AND (?7<0 OR dup.tonic=?7) "
        " AND (?8<0 OR (dup.tonic>=0 AND (dup.minor=?8 OR (?7>=0 AND dup.minor=-1)))) " +
        " AND ((?10='' AND ?11='') OR vt_instrument(dup.name,dup.tags,dup.category,dup.kind,?10,?11)) " +
        (words.isEmpty() ? "" : " AND dup.id IN (SELECT rowid FROM search WHERE search MATCH ?9) ") +
        " ORDER BY dup.available DESC,dup.bank DESC,(dup.bpm>0) DESC,dup.id ASC LIMIT 1) " +
        " ORDER BY s.available DESC,s.name COLLATE NOCASE LIMIT 5000;";
    Stmt rows(db, sql.toRawUTF8());
    rows.text(1, q.category); rows.text(2, q.kind); rows.text(3, q.source);
    rows.number(4, q.favorites); rows.real(5, q.minBpm); rows.real(6, q.maxBpm);
    rows.number(7, q.key.root);
    rows.number(8, q.key.valid() && !q.eitherMode ? int(q.key.minor) : q.minorOnly ? int(*q.minorOnly) : -1);
    if (words.isNotEmpty()) rows.text(9, words);
    rows.text(10, q.instrument); rows.text(11, q.drumRole); rows.text(12, q.excludeHash);
    rows.number(13, q.availableOnly);
    std::vector<Sample> result;
    while (rows.row()) {
        auto s = decodeSample(juce::JSON::parse(rows.text(2)));
        s.file = File(rows.text(0));
        s.missing = !rows.number(1);
        if (q.availableOnly && !s.file.existsAsFile()) continue;
        s.favorite = rows.number(3) != 0;
        const auto folder = File(rows.text(4));
        s.catalogRoot = folder.getFullPathName();
        s.folderTags = folder.getFileName() + " " + s.file.getParentDirectory().getRelativePathFrom(folder);
        result.push_back(std::move(s));
    }
    return result;
}

std::optional<Sample> Library::findSample(const String& hash) const {
    if (hash.isEmpty()) return {};
    DB db(indexFile(), true);
    Stmt row(db, "SELECT s.path,s.available,s.data,f.hash IS NOT NULL FROM samples s LEFT JOIN favorites f ON s.hash=f.hash "
        "WHERE s.hash=? ORDER BY s.available DESC,s.bank DESC,s.id LIMIT 1;");
    row.text(1, hash);
    if (!row.row()) return {};
    auto sample = decodeSample(juce::JSON::parse(row.text(2)));
    sample.file = File(row.text(0));
    sample.missing = !row.number(1);
    sample.favorite = row.number(3) != 0;
    return sample;
}

juce::int64 Library::downloadId(const Sample& sample) const {
    if (!sample.file.hasFileExtension("wav")) return 0;
    const auto parent = sample.file.getParentDirectory();
    const auto filename = sample.file.getFileNameWithoutExtension();
    if (filename.isEmpty() || filename.length() > 15 || !filename.containsOnly("0123456789")) return 0;
    const auto id = filename.getLargeIntValue();
    if (sample.source == "Freesound" && parent == freesoundDirectory() &&
        sample.sourceUrl == "https://freesound.org/s/" + String(id) + "/") return id;
    if (sample.source == "Open Catalog" && parent == openCatalogDirectory() &&
        (sample.sourceUrl == "https://archive.org/details/producer-space-cc0-sample-library" ||
         sample.sourceUrl.startsWith("https://github.com/stargatedaw/stargate-sample-pack/blob/"))) return -id;
    return 0;
}

void Library::removeDownload(juce::int64 id, std::function<void(bool)> done) {
    if (closing_ || id == 0 || id <= -1000000000000000LL || id >= 1000000000000000LL) { if (done) done(false); return; }
    jobs_.addJob([this, id, done = std::move(done)] {
        const auto folder = id < 0 ? openCatalogDirectory() : freesoundDirectory();
        const auto target = folder.getChildFile(String(id < 0 ? -id : id) + ".wav");
        const auto sidecar = target.withFileExtension("json");
        const auto metadata = juce::JSON::parse(sidecar);
        Sample sample;
        sample.file = target;
        sample.source = metadata["source"].toString();
        sample.sourceUrl = metadata["sourceUrl"].toString();
        const bool managed = downloadId(sample) == id &&
            (id > 0 || metadata["downloadId"].toString() == String(id));
        const bool removed = managed && target.existsAsFile() && target.moveToTrash() && !target.exists();
        if (removed) {
            if (sidecar.existsAsFile()) sidecar.moveToTrash();
            DB db(indexFile());
            Stmt mark(db, "UPDATE samples SET available=0 WHERE bank=0 AND path=?;");
            mark.text(1, target.getFullPathName());
            mark.done();
            ++revision_;
        }
        if (done) juce::MessageManager::callAsync([done, removed] { done(removed); });
    });
}

void Library::setFavorite(const String& hash, bool favorite, std::function<void(bool)> done) {
    if (closing_ || hash.isEmpty()) {
        if (done) done(false);
        return;
    }
    jobs_.addJob([this, hash, favorite, done = std::move(done)] {
        DB db(indexFile());
        Stmt update(db, favorite ? "INSERT OR IGNORE INTO favorites(hash) VALUES(?);" : "DELETE FROM favorites WHERE hash=?;");
        update.text(1, hash);
        const auto saved = update.done();
        if (saved) ++revision_;
        if (done) juce::MessageManager::callAsync([done, saved] { done(saved); });
    });
}

ScanStatus Library::scanStatus() const { const juce::ScopedLock lock(lock_); return status_; }

bool Library::hasCurrentBankFeatureCache(const File& bank) {
    const auto manifest = juce::JSON::parse(bank.getChildFile("manifest.json"));
    const auto samples = manifest["samples"];
    const auto cached = juce::JSON::parse(bank.getChildFile("features.json"));
    const auto* entries = samples.getArray();
    const auto* features = cached.getDynamicObject();
    if (!entries || entries->isEmpty() || !features) return false;
    return std::all_of(entries->begin(), entries->end(), [features](const auto& entry) {
        const auto hash = entry["sha256"].toString();
        if (hash.isEmpty()) return false;
        const auto feature = features->getProperty(juce::Identifier(hash));
        return currentFeatureEntry(feature) && feature["hash"].toString() == hash && feature["features"].isObject();
    });
}

juce::var Library::bankFeatureCache(const File& bank) {
    const auto manifest = juce::JSON::parse(bank.getChildFile("manifest.json"));
    const auto entries = manifest["samples"];
    auto object = std::make_unique<juce::DynamicObject>();
    if (const auto* array = entries.getArray()) for (const auto& entry : *array) {
        const auto shot = inspect(bank.getChildFile(entry["file"].toString()), entry);
        if (!shot || shot->hash != entry["sha256"].toString())
            throw std::runtime_error(("Bank file hash or audio: " + entry["file"].toString()).toStdString());
        object->setProperty(juce::Identifier(shot->hash), encodeSample(*shot));
    }
    return juce::var(object.release());
}
}
