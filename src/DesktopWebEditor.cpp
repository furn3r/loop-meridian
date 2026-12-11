#include "DesktopWebEditor.h"
#include "Freesound.h"
#include "OpenCatalog.h"
#include <BinaryData.h>
#include <juce_cryptography/juce_cryptography.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <algorithm>
#include <set>
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <wincred.h>

namespace vt {
bool copySound(const juce::File&, juce::Component&);

namespace {
using namespace juce;
using Browser = WebBrowserComponent;

constexpr wchar_t freesoundCredential[] = L"Loop Meridian/Freesound";

String loadFreesoundKey() {
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(freesoundCredential, CRED_TYPE_GENERIC, 0, &credential)) return {};
    const auto key = credential->CredentialBlob != nullptr && credential->CredentialBlobSize <= 160
        ? String::fromUTF8(reinterpret_cast<const char*>(credential->CredentialBlob), static_cast<int>(credential->CredentialBlobSize))
        : String{};
    CredFree(credential);
    return key;
}

bool saveFreesoundKey(const String& key) {
    auto encoded = key.toUTF8();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(freesoundCredential);
    credential.CredentialBlobSize = static_cast<DWORD>(key.getNumBytesAsUTF8());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(encoded.getAddress()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<LPWSTR>(L"Loop Meridian");
    return CredWriteW(&credential, 0) != FALSE;
}

const std::vector<std::pair<String, String>>& englishPhrases() {
    static const auto phrases = [] {
        std::vector<std::pair<String, String>> result;
        const auto json = JSON::parse(String::fromUTF8(BinaryData::English_json, BinaryData::English_jsonSize));
        if (const auto* translations = json.getDynamicObject())
            for (const auto& entry : translations->getProperties())
                result.emplace_back(entry.name.toString(), entry.value.toString());
        std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.first.length() > b.first.length(); });
        return result;
    }();
    return phrases;
}

const String& englishInterface() {
    static const auto html = [] {
        auto source = String::fromUTF8(BinaryData::LoopMeridian_html, BinaryData::LoopMeridian_htmlSize)
            .replace("lang=\"ru\"", "lang=\"en\"");
        for (const auto& [original, english] : englishPhrases()) source = source.replace(original, english);
        return source;
    }();
    return html;
}

var object(std::initializer_list<std::pair<Identifier, var>> fields) {
    auto value = std::make_unique<DynamicObject>();
    for (const auto& [key, field] : fields) value->setProperty(key, field);
    return var(value.release());
}

String webKey(Key key) {
    if (!key.valid()) return {};
    static const StringArray names{"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    static const StringArray sharpNames{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (!key.modeKnown) return sharpNames[key.root];
    return names[key.root] + (key.minor ? " minor" : " major");
}

std::pair<String, String> instrument(const Sample& sample) {
    if (sample.category == "drums") {
        const auto role = drumRole(sample);
        for (const auto& [code, label] : {std::pair{"kick", "Kick"}, {"snare", "Snare"}, {"clap", "Clap"},
                 {"hat", "Hi-Hat"}, {"groove", "Drum Loops"}, {"perc", "Percussion"}})
            if (role == code) return {"drums", label};
        return {"drums", "Drums"};
    }
    if (sample.category == "bass") return {"bass", "Bass"};
    if (sample.category == "texture") return {"fx", "Textures"};
    if (matchesInstrument(sample, "vocals")) return {"fx", "Vocals"};
    if (sample.category == "fx") return {"fx", "FX"};
    for (const auto& [id, label] : {std::pair{"guitars", "Guitars"}, {"keys", "Keys"},
             {"strings", "Strings"}, {"mallets", "Mallets"}})
        if (matchesInstrument(sample, id)) return {"melody", label};
    if (matchesInstrument(sample, "synths")) return {"bass", "Synths"};
    return {"melody", "Melodic"};
}

var freesoundInfo(const Sample& sample, const GenreTags& classification) {
    Array<var> genres;
    for (const auto& genre : classification.labels) genres.add(genre);
    const auto [group, label] = instrument(sample);
    auto key = webKey(sample.features.key);
    if (sample.rootMidi >= 0) key = pitchName(sample.rootMidi) + String(sample.rootMidi / 12 - 1);
    return object({{"bpm", sample.features.bpm}, {"key", key}, {"inst", label}, {"kind", sample.kind},
        {"meter", sample.features.meter.label()},
        {"genres", genres}, {"approxGenre", classification.inferred}, {"packGenre", classification.fromPack},
        {"approxBpm", sample.bpmOrigin.isNotEmpty() && sample.bpmOrigin != "filename"},
        {"approxKey", sample.keyOrigin.isNotEmpty() && sample.keyOrigin != "filename"}});
}

Array<var> matchIds(std::vector<Match> matches, size_t limit) {
    Array<var> ids;
    for (const auto& match : matches) {
        if (static_cast<size_t>(ids.size()) >= limit) break;
        ids.add(match.sample.hash);
    }
    return ids;
}

String projectProfile(const Project& p) {
    if (!hasProjectAudio(p)) return {};
    String signature = String(p.bpm, 2) + "/" + String(p.key.root) + "/" + String(int(p.key.minor)) + "/" +
        String(int(p.key.modeKnown)) + "/" + p.features.meter.label() + "/" +
        String(p.features.beats, 2) + "/" + String(p.features.rms, 5);
    for (const auto& chord : p.features.windows)
        for (const auto note : chord) signature << roundToInt(note * 100) << ',';
    for (const auto pulse : p.features.rhythm) signature << roundToInt(pulse * 100) << ',';
    uint64 timelineHash = 2166136261u;
    for (const auto& frame : p.features.timeline) {
        for (const auto note : frame.chroma) timelineHash = (timelineHash ^ note) * 16777619u;
        timelineHash = (timelineHash ^ frame.onset) * 16777619u;
    }
    return String(signature.hashCode64()) + "/" + String(timelineHash);
}

std::optional<int> manualPitch(const Preferences& prefs) {
    return prefs.manualTranspose ? std::optional<int>{prefs.transpose} : std::nullopt;
}

Fit projectedFit(const Sample& sample, const Project& project, const Preferences& prefs) {
    auto fit = fitFor(sample, project, true, prefs.pitch && !prefs.manualTranspose);
    if (prefs.manualTranspose) {
        fit.semitones = prefs.transpose;
        fit.keyApplied = fit.semitones != 0;
    }
    return fit;
}

var webPlacement(const ProjectPlacement& placement, const Fit& fit) {
    const auto key = placement.midi >= 0 ? pitchName(placement.midi) + String(placement.midi / 12 - 1) : webKey(placement.fittedKey);
    return object({{"keyOrder", int(placement.keyMatch)}, {"key", key},
        {"bpmDistance", placement.bpmDistance}, {"shift", std::abs(fit.semitones)}});
}

String waveform(const Features& features) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::array<char, wavePoints> encoded{};
    for (size_t i = 0; i < encoded.size(); ++i)
        encoded[i] = alphabet[jlimit(0, 63, roundToInt(features.wave[i] * 63))];
    return String::fromUTF8(encoded.data(), static_cast<int>(encoded.size()));
}

String folderArtwork(const File& folder) {
    for (const auto* name : {"cover.jpg", "cover.png", "folder.jpg", "folder.png", "artwork.jpg", "artwork.png"}) {
        const auto candidate = folder.getChildFile(name);
        const auto bytes = candidate.getSize();
        if (bytes < 24 || bytes > 4 * 1024 * 1024) continue;
        const auto original = ImageFileFormat::loadFrom(candidate);
        if (!original.isValid()) continue;
        Image thumbnail(Image::RGB, 56, 56, true);
        Graphics g(thumbnail);
        g.fillAll(Colour(0xff26282e));
        g.drawImageWithin(original, 0, 0, 56, 56, RectanglePlacement::fillDestination);
        MemoryOutputStream encoded;
        JPEGImageFormat format;
        format.setQuality(.76f);
        if (format.writeImageToStream(thumbnail, encoded))
            return Base64::toBase64(encoded.getData(), encoded.getDataSize());
    }
    return {};
}

class LocalBrowser final : public Browser {
public:
    using Browser::Browser;
    bool pageAboutToLoad(const String& url) override {
        return url == "about:blank" || url.startsWith(getResourceProviderRoot());
    }
    void newWindowAttemptingToLoad(const String& url) override {
        if (url.startsWith("https://")) URL(url).launchInDefaultBrowser();
    }
};

class WindowDrag final {
public:
    void begin(DocumentWindow& window, double x) {
        target = &window;
        ready = readBounds(initial);
        grabX = x;
        moved = false;
    }
    void move(double x, double y) {
        if (!ready || !target || !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 16000 || std::abs(y) > 16000) return;
        if (!moved && std::abs(x) + std::abs(y) < 4) return;
        if (!moved && target->isFullScreen()) {
            const auto across = std::clamp(grabX / std::max(1L, initial.right - initial.left), 0., 1.);
            const auto left = initial.left, top = initial.top;
            target->setFullScreen(false);
            if (!readBounds(initial)) { ready = false; return; }
            initial.left = left + juce::roundToInt(grabX - across * (initial.right - initial.left));
            initial.top = top;
        }
        moved = true;
        if (const auto hwnd = handle()) SetWindowPos(hwnd, nullptr, initial.left + juce::roundToInt(x),
            initial.top + juce::roundToInt(y), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void end() { ready = false; }
private:
    Component::SafePointer<DocumentWindow> target;
    RECT initial{};
    double grabX = 0;
    bool ready = false, moved = false;
    HWND handle() const {
        const auto* peer = target ? target->getPeer() : nullptr;
        return peer ? static_cast<HWND>(peer->getNativeHandle()) : nullptr;
    }
    bool readBounds(RECT& bounds) const { const auto hwnd = handle(); return hwnd && GetWindowRect(hwnd, &bounds); }
};

class DesktopWebEditor final : public AudioProcessorEditor, private Timer {
public:
    DesktopWebEditor(Processor& processor, const File& directory)
        : AudioProcessorEditor(processor), audio(processor), browser(options(directory, processor.library().bankDirectory())
            .withEventListener("lm-command", [this](const var& command) { handle(command); })) {
        setSize(1232, 824);
        addAndMakeVisible(browser);
        browser.goToURL(Browser::getResourceProviderRoot());
        startTimer(100);
    }
    ~DesktopWebEditor() override {
        stopTimer();
        freesoundAnalysisJobs.removeAllJobs(true, -1);
        midiPreviewJobs.removeAllJobs(true, -1);
        freesoundAudioJobs.removeAllJobs(true, -1);
        freesoundJobs.removeAllJobs(true, -1);
        openCatalogJobs.removeAllJobs(true, -1);
        jobs.removeAllJobs(true, -1);
    }

    static Browser::Options options(const File& directory, const File& bank) {
        return Browser::Options{}.withBackend(Browser::Options::Backend::webview2)
            .withWinWebView2Options(Browser::Options::WinWebView2{}.withUserDataFolder(directory.getChildFile("Interface"))
                .withStatusBarDisabled().withBackgroundColour(Colour(0xff171b26)))
            .withKeepPageLoadedWhenBrowserIsHidden()
            .withNativeIntegrationEnabled()
            .withResourceProvider([bank](const String& url) -> std::optional<Browser::Resource> {
                static const std::map<String, String> midiSounds{
                    {"60", "vcsl-Steinway-C4.wav"}, {"64", "vcsl-Steinway-E4.wav"},
                    {"66", "vcsl-Steinway-Fs4.wav"}, {"72", "vcsl-Steinway-C5.wav"},
                    {"76", "vcsl-Steinway-E5.wav"}, {"kick", "jazz-kick-tight.flac"},
                    {"snare", "jazz-snare-center.flac"}, {"hat", "jazz-hat-closed.flac"},
                    {"open-hat", "jazz-hat-open.flac"}, {"tom", "jazz-kick-open.flac"}};
                if (url.startsWith("/midi-sound/")) {
                    const auto match = midiSounds.find(url.substring(12));
                    if (match == midiSounds.end()) return {};
                    const auto file = bank.getChildFile(match->second);
                    MemoryBlock bytes;
                    if (file.getSize() > 4 * 1024 * 1024 || !file.loadFileAsData(bytes) || bytes.isEmpty()) return {};
                    const auto* start = static_cast<const std::byte*>(bytes.getData());
                    return Browser::Resource{{start, start + bytes.getSize()},
                        file.hasFileExtension("wav") ? "audio/wav" : "audio/flac"};
                }
                if (url == "/interface-en.html") {
                    const auto& source = englishInterface();
                    const auto* start = reinterpret_cast<const std::byte*>(source.toRawUTF8());
                    return Browser::Resource{{start, start + source.getNumBytesAsUTF8()}, "text/html; charset=utf-8"};
                }
                if (url != "/" && url != "/index.html") return {};
                const auto* start = reinterpret_cast<const std::byte*>(BinaryData::LoopMeridian_html);
                return Browser::Resource{{start, start + BinaryData::LoopMeridian_htmlSize}, "text/html; charset=utf-8"};
            });
    }

    void resized() override { browser.setBounds(getLocalBounds()); }

private:
    enum class Action { drag, copy, show };
    struct Transfer { Sample sample; Action action; bool original; };
    Processor& audio;
    ThreadPool jobs{1};
    ThreadPool freesoundJobs{1};
    ThreadPool openCatalogJobs{1};
    ThreadPool freesoundAudioJobs{2};
    ThreadPool freesoundAnalysisJobs{3};
    ThreadPool midiPreviewJobs{4};
    WindowDrag windowDrag;
    LocalBrowser browser;
    std::unique_ptr<FileChooser> chooser;
    std::optional<Transfer> pending;
    std::optional<Sample> playing;
    std::optional<Fit> lastRefit;
    bool ready = false, catalogBusy = false, english = false;
    int catalogRevision = -1;
    double lastCatalogRefresh = 0;
    String catalogContext, lastState;
    String freesoundKey = loadFreesoundKey();
    std::vector<FreeSoundEntry> freesoundEntries;
    std::map<int64, Sample> analysedOnline;
    std::map<int64, Sample> onlinePreviews;
    int onlineTicket = 0;
    OpenCatalog openCatalog;
    std::vector<OpenSound> openEntries;
    std::vector<CatalogMidi> midiEntries;
    std::vector<ImportedMidi> localMidiEntries;
    std::map<int64, MidiPreview> midiPreviewCache;
    std::map<int64, std::vector<int>> midiPreviewWaiting;
    int publishedMidiRevision = -1;
    std::set<int64> freesoundImports;
    std::vector<Sample> catalogSamples;

    void send(const Identifier& event, var data) { browser.emitEventIfBrowserIsVisible(event, data); }
    String localized(const String& message) const {
        if (!english) return message;
        for (const auto& [original, translation] : englishPhrases())
            if (message == original) return translation;
        return message;
    }
    void notice(const String& message) { send("lm-notice", localized(message)); }

    void publishCatalog() {
        const auto& library = audio.library();
        const auto project = audio.project();
        const auto prefs = audio.preferences();
        const auto context = String(project.bpm, 2) + "/" + String(project.key.root) + "/" +
            String(int(project.key.minor)) + "/" + project.features.meter.label() + "/" + String(project.barBeats, 2) + "/" +
            String(static_cast<int>(audio.captureStatus())) + "/" + projectProfile(project) + "/" +
            String(int(prefs.pitch)) + "/" + String(manualPitch(prefs).value_or(99));
        const auto version = library.revision();
        const auto now = Time::getMillisecondCounterHiRes();
        const bool refreshItems = catalogRevision != version &&
            (catalogRevision < 0 || now - lastCatalogRefresh >= 450);
        if (catalogBusy || (!refreshItems && catalogContext == context)) return;
        catalogBusy = true;
        if (refreshItems) {
            catalogRevision = version;
            lastCatalogRefresh = now;
        }
        catalogContext = context;
        jobs.addJob([this, safe = Component::SafePointer<DesktopWebEditor>(this), source = &audio.library(), project, prefs, refreshItems] {
            if (refreshItems) {
                Query filter;
                filter.availableOnly = true;
                catalogSamples = source->search(filter);
            }
            const auto& samples = catalogSamples;
            if (refreshItems) {
                const auto roots = source->importFolders();
                const auto locations = source->sampleLocations();
                Array<var> items, folders;
                const var art(new DynamicObject);
                std::map<String, String> artwork;
                int covers = 0;
                auto cover = [&](const File& folder) {
                    if (covers >= 80 || folder == File{}) return String{};
                    const auto path = folder.getFullPathName();
                    if (const auto found = artwork.find(path); found != artwork.end()) return found->second;
                    const auto image = folderArtwork(folder);
                    String id;
                    if (image.isNotEmpty()) {
                        id = SHA256(path.toUTF8()).toHexString().substring(0, 20);
                        art.getDynamicObject()->setProperty(Identifier(id), image);
                        ++covers;
                    }
                    artwork.emplace(path, id);
                    return id;
                };
                std::vector<String> folderIds;
                for (const auto& root : roots)
                    folderIds.push_back(SHA256(root.getFullPathName().toUTF8()).toHexString().substring(0, 20));
                std::vector<int> counts(roots.size());
                struct Group { String id, name; int count = 0; };
                std::vector<std::map<String, Group>> banks(roots.size());
                const auto classifications = classifyGenres(samples);
                for (std::size_t index = 0; index < samples.size(); ++index) {
                    const auto& sample = samples[index];
                    const auto [category, label] = instrument(sample);
                    const auto& classification = classifications[index];
                    Array<var> genres;
                    for (const auto& genre : classification.labels) genres.add(genre);
                    auto key = webKey(sample.features.key);
                    if (sample.rootMidi >= 0) key = pitchName(sample.rootMidi) + String(sample.rootMidi / 12 - 1);
                    StringArray membership;
                    String coverId;
                    if (const auto files = locations.find(sample.hash); files != locations.end())
                        for (const auto& file : files->second)
                            for (size_t i = 0; i < roots.size(); ++i) {
                                const auto& root = roots[i];
                                if (!file.isAChildOf(root)) continue;
                                if (!membership.contains(folderIds[i])) { membership.add(folderIds[i]); ++counts[i]; }
                                if (coverId.isEmpty()) coverId = cover(file.getParentDirectory());
                                if (file.getParentDirectory() == root) continue;
                                const auto relative = file.getRelativePathFrom(root);
                                const auto slash = relative.indexOfAnyOf("/\\");
                                if (slash < 1) continue;
                                const auto name = relative.substring(0, slash);
                                const auto bank = root.getChildFile(name);
                                if (coverId.isEmpty() && bank != file.getParentDirectory()) coverId = cover(bank);
                                if (!source->isNewBank(root, bank)) continue;
                                const auto groupPath = bank.getFullPathName();
                                auto& group = banks[i][groupPath];
                                if (group.id.isEmpty()) {
                                    group.id = SHA256((groupPath + "|bank").toUTF8()).toHexString().substring(0, 20);
                                    group.name = name;
                                }
                                if (!membership.contains(group.id)) { membership.add(group.id); ++group.count; }
                            }
                    Array<var> sampleFolders;
                    for (const auto& folder : membership) sampleFolders.add(folder);
                    items.add(object({{"id", sample.hash}, {"n", sample.name}, {"c", category}, {"s", label},
                        {"k", sample.kind}, {"src", sample.source},
                        {"d", sample.duration}, {"key", key}, {"bpm", sample.features.bpm}, {"meter", sample.features.meter.label()}, {"w", waveform(sample.features)},
                        {"approxBpm", sample.bpmOrigin == "grid"},
                        {"approxKey", sample.keyOrigin == "audio" && (sample.rootMidi >= 0 || sample.features.key.certainty < .44f)},
                        {"genres", genres}, {"approxGenre", classification.inferred}, {"packGenre", classification.fromPack},
                        {"downloadId", source->downloadId(sample)},
                        {"a", sample.author}, {"lic", sample.license}, {"licenseUrl", sample.licenseUrl},
                        {"url", sample.sourceUrl}, {"folders", sampleFolders}, {"tags", sample.tags}, {"art", coverId},
                        {"favorite", sample.favorite}, {"missing", sample.missing}}));
                }
                for (size_t i = 0; i < roots.size(); ++i) {
                    folders.add(object({{"id", folderIds[i]}, {"name", roots[i].getFileName()}, {"count", counts[i]},
                        {"groupable", source->canGroupBanks(roots[i])}}));
                    for (const auto& [path, group] : banks[i])
                        folders.add(object({{"id", group.id}, {"name", group.name}, {"count", group.count}, {"parent", folderIds[i]}}));
                }
                auto snapshot = object({{"items", items}, {"folders", folders}, {"art", art}});
                MessageManager::callAsync([safe, snapshot = std::move(snapshot)] {
                    if (safe) safe->send("lm-catalog", snapshot);
                });
            }
            auto ranked = rank(samples, project, nullptr, prefs.pitch, manualPitch(prefs));
            Array<var> placement;
            const auto measured = hasProjectAudio(project);
            for (const auto& match : ranked) {
                const auto level = measured ? match.projectFit : match.direct;
                auto info = webPlacement(match.placement, match.fit);
                info.getDynamicObject()->setProperty("id", match.sample.hash);
                info.getDynamicObject()->setProperty("level", match.tightFit ? 7 : level);
                placement.add(std::move(info));
            }
            auto projectMatches = matchIds(std::move(ranked), samples.size());
            MessageManager::callAsync([safe, matches = std::move(projectMatches), placement = std::move(placement)] {
                if (!safe) return;
                safe->catalogBusy = false;
                safe->send("lm-catalog", object({{"project", matches}, {"placement", placement}}));
            });
        });
    }

    void publishState() {
        const auto project = audio.project();
        const auto prefs = audio.preferences();
        const auto playback = audio.playback();
        const auto scan = audio.library().scanStatus();
        const auto status = audio.captureStatus();
        Array<var> pads, endpoints;
        for (const auto& hash : audio.drumKit()) pads.add(hash.isEmpty() ? var() : var(hash));
        for (const auto& [id, name] : audio.bridgeEndpoints()) endpoints.add(object({{"id", id}, {"name", name}}));
        const auto capture = object({{"bpm", project.bpm}, {"key", webKey(project.key)}, {"bar", project.barBeats},
            {"meter", project.features.meter.label()}, {"manualMeter", prefs.meter.label()},
            {"profile", projectProfile(project)},
            {"approxBpm", project.source == "file" && project.features.tempoConfidence == 0 && prefs.bpm <= 0},
            {"approxKey", project.key.valid() && project.key.certainty < .44f},
            {"status", static_cast<int>(status)}, {"progress", double(audio.captureProgress())}});
        String playbackKey;
        if (playing && playing->hash == playback.hash && (playback.busy || playback.active || playback.paused)) {
            auto sourceKey = prefs.pitch && !prefs.manualTranspose && project.key.valid()
                ? keyForFit(*playing) : playing->features.key;
            if (sourceKey.valid()) {
                sourceKey.root = (sourceKey.root + playback.fit.semitones + 12) % 12;
                playbackKey = webKey(sourceKey);
            } else if (playing->rootMidi >= 0) {
                const auto note = std::clamp(playing->rootMidi + playback.fit.semitones, 0, 127);
                playbackKey = pitchName(note) + String(note / 12 - 1);
            }
        }
        const auto play = object({{"id", playback.hash}, {"active", playback.active}, {"busy", playback.busy}, {"paused", playback.paused},
            {"progress", double(audio.previewProgress())}, {"error", playback.error},
            {"duration", playback.duration}, {"seekAvailable", audio.canSeekPreview()},
            {"bpm", playback.fit.tempoApplied ? playback.fit.targetBpm : 0.}, {"pitch", playback.fit.semitones}, {"key", playbackKey},
            {"tempoRatio", playback.fit.tempoRatio}, {"beats", playback.fit.projectBeats}});
        const auto* window = dynamic_cast<DocumentWindow*>(getTopLevelComponent());
        const auto payload = object({{"version", LOOP_MERIDIAN_VERSION}, {"connected", audio.bridgeConnected()},
            {"onlineBridge", audio.canPlayOnline()},
            {"fullscreen", window != nullptr && window->isFullScreen()},
            {"track", audio.trackName()}, {"endpoints", endpoints}, {"project", capture}, {"pads", pads},
            {"volume", prefs.volume}, {"speed", prefs.speedStep}, {"sync", prefs.sync}, {"pitch", prefs.pitch},
            {"manual", prefs.manualTranspose}, {"transpose", prefs.transpose}, {"play", play},
            {"scan", object({{"running", scan.running}, {"total", scan.total}, {"indexed", scan.indexed},
                {"skipped", scan.skipped}, {"missing", scan.missing}, {"examples", scan.examples.joinIntoString("\n")}})}});
        const auto encoded = JSON::toString(payload, true);
        if (lastState == encoded) return;
        lastState = encoded;
        send("lm-state", payload);
    }

    void timerCallback() override {
        if (!ready) return;
        retunePlayback();
        publishState();
        publishCatalog();
        publishImportedMidi();
        if (!pending) return;
        if (pending->action == Action::drag && !ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown()) {
            pending.reset();
            return;
        }
        const auto file = audio.exportFile(pending->sample, pending->original);
        if (file.existsAsFile()) {
            const auto mode = pending->action;
            pending.reset();
            deliver(file, mode);
        } else if (const auto status = audio.exportStatus(); !status.busy && status.hash == pending->sample.hash &&
                   status.error.isNotEmpty()) {
            pending.reset();
            notice(String::fromUTF8("Не удалось подготовить WAV"));
        }
    }

    void deliver(const File& file, Action action) {
        if (action == Action::show) file.revealToUser();
        else if (action == Action::copy)
            notice(copySound(file, *this) ? String::fromUTF8("WAV скопирован") : String::fromUTF8("Не удалось скопировать WAV"));
        else if (ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown())
            DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()}, false, this);
    }

    void transfer(const Sample& sample, Action action, bool original) {
        if (sample.missing) return;
        const auto file = audio.exportFile(sample, original);
        if (file.existsAsFile()) deliver(file, action);
        else {
            pending = Transfer{sample, action, original};
            audio.exportSample(sample, original);
        }
    }

    void choose(bool directory) {
        const auto flags = FileBrowserComponent::openMode |
            (directory ? FileBrowserComponent::canSelectDirectories : FileBrowserComponent::canSelectFiles);
        chooser = std::make_unique<FileChooser>(localized(String::fromUTF8(directory ? "Подключить папку" : "Аудиофайл для анализа")),
            File{}, directory ? String{} : "*.wav;*.wave;*.aif;*.aiff;*.flac", true, false, this);
        chooser->launchAsync(flags, [safe = Component::SafePointer<DesktopWebEditor>(this), directory](const FileChooser& box) {
            const auto file = box.getResult();
            if (!safe || file == File{}) return;
            if (directory) {
                safe->audio.library().addFolder(file);
                safe->send("lm-notice", safe->localized(String::fromUTF8("Папка подключена · ")) + file.getFileName());
            } else {
                safe->audio.stop();
                safe->audio.analyseReference(file);
                safe->send("lm-project-view", true);
            }
        });
    }

    void prefs(const var& command) {
        const auto type = command["type"].toString();
        auto value = audio.preferences();
        if (type == "bpm") {
            value.speedStep = std::clamp(int(command["step"]), -1, 1);
            value.sync = bool(command["sync"]);
            if (value.speedStep == 0) {
                value.pitch = value.sync;
                value.transpose = 0;
                value.manualTranspose = false;
            }
        } else if (type == "key") {
            value.pitch = bool(command["sync"]);
            value.transpose = std::clamp(int(command["shift"]), -12, 12);
            value.manualTranspose = value.transpose != 0;
        } else {
            value.bpm = double(command["bpm"]);
            if (command.hasProperty("meter")) value.meter = meterFromLabel(command["meter"].toString());
            const auto root = int(command["root"]);
            value.key = root >= 0 && root < 12 ? Key{root, bool(command["minor"]), 1} : Key{};
            value.sync = value.pitch = true;
            value.speedStep = value.transpose = 0;
            value.manualTranspose = false;
        }
        audio.setPreferences(value);
        retunePlayback();
    }

    void retunePlayback() {
        if (!playing) return;
        const auto playback = audio.playback();
        if ((!playback.active && !playback.paused) || playback.busy || playback.hash != playing->hash) return;
        const auto desired = audio.previewFit(*playing);
        if (desired == playback.fit) { lastRefit.reset(); return; }
        if (lastRefit && desired == *lastRefit) return;
        const auto position = audio.previewProgress();
        if (playing->file.isAChildOf(audio.library().onlinePreviewDirectory())) {
            if (!audio.playOnline(*playing)) return;
        } else audio.play(*playing);
        lastRefit = desired;
        if (playback.paused) audio.pausePreview(playing->hash, true);
        if (playback.paused || !audio.phaseActive()) audio.seekPreview(playing->hash, position);
    }

    void related(const Sample& sample, bool pair) {
        jobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), source = &audio.library(), sample, pair] {
            Query filter;
            filter.excludeHash = sample.hash;
            filter.availableOnly = true;
            const Project context{sample.features.bpm, 4, keyForFit(sample), sample.features, "sample"};
            auto ids = matchIds(rank(source->search(filter), context, pair ? nullptr : &sample), 500);
            MessageManager::callAsync([safe, ids = std::move(ids), hash = sample.hash, pair] {
                if (safe) safe->send("lm-related", object({{"id", hash}, {"pair", pair}, {"items", ids}}));
            });
        });
    }

    void freesound(const var& command, bool connect) {
        const auto filter = command["filters"];
        freesoundJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), connect, request = int(command["request"]),
                             project = audio.project(), prefs = audio.preferences(),
                             query = command["query"].toString(), page = jlimit(1, 100000, int(command["page"])),
                             selected = FreeSoundFilters{filter["inst"].toString(), filter["genre"].toString(),
                                 filter["kind"].toString(), filter["key"].toString(), int(filter["minBpm"]), int(filter["maxBpm"]),
                                 int(filter["minDuration"]), int(filter["maxDuration"]), filter["sort"].toString(), filter["meter"].toString()},
                             bpm = double(command["bpm"]), directory = audio.library().freesoundDirectory(),
                             token = connect ? command["token"].toString().trim() : freesoundKey] {
            auto results = searchFreesound(query, token, page, bpm, selected);
            Array<var> entries;
            std::vector<Sample> samples;
            samples.reserve(results.entries.size());
            for (const auto& item : results.entries) samples.push_back(freesoundMetadata(item));
            const auto classifications = classifyGenres(samples);
            for (std::size_t index = 0; index < samples.size(); ++index) {
                const auto& item = results.entries[index];
                const auto addedFile = directory.getChildFile(String(item.id) + ".wav");
                const auto fit = projectedFit(samples[index], project, prefs);
                entries.add(object({{"name", item.name}, {"author", item.uploader},
                    {"url", "https://freesound.org/s/" + String(item.id) + "/"}, {"id", item.id},
                    {"duration", item.duration}, {"preview", item.preview}, {"ogg", item.ogg},
                    {"metadata", freesoundInfo(samples[index], classifications[index])},
                    {"direct", directProjectMatch(samples[index], project)},
                    {"placement", webPlacement(projectPlacement(samples[index], project, fit), fit)},
                    {"canAnalyse", (item.ogg.isNotEmpty() || item.preview.isNotEmpty()) && item.duration <= 120},
                    {"canAdd", item.ogg.isNotEmpty() && item.duration <= 120}, {"inLibrary", addedFile.existsAsFile()}}));
            }
            const auto added = connect && results.error == FreeSoundResult::none;
            const auto saved = added && saveFreesoundKey(token);
            MessageManager::callAsync([safe, entries = std::move(entries), results = std::move(results), added, saved, token, page, bpm, request] {
                if (!safe) return;
                if (added) safe->freesoundKey = token;
                if (results.error == FreeSoundResult::none) safe->freesoundEntries = std::move(results.entries);
                safe->send("lm-freesound", object({{"items", entries}, {"error", int(results.error)}, {"total", results.total},
                    {"next", results.hasNext}, {"page", page}, {"bpm", bpm}, {"configured", safe->freesoundKey.isNotEmpty()},
                    {"added", added}, {"saved", saved}, {"request", request}}));
            });
        });
    }

    void searchOpen(const var& command) {
        const auto filter = command["filters"];
        openCatalogJobs.addJob([catalog = &openCatalog, safe = Component::SafePointer<DesktopWebEditor>(this),
                                request = int(command["request"]),
                                project = audio.project(), prefs = audio.preferences(),
                                query = command["query"].toString(), page = jlimit(1, 100000, int(command["page"])),
                                bpm = double(command["bpm"]), key = command["projectKey"].toString(),
                                directory = audio.library().openCatalogDirectory(),
                                selected = FreeSoundFilters{filter["inst"].toString(), filter["genre"].toString(),
                                    filter["kind"].toString(), filter["key"].toString(), int(filter["minBpm"]), int(filter["maxBpm"]),
                                    int(filter["minDuration"]), int(filter["maxDuration"]), filter["sort"].toString(), filter["meter"].toString()}] {
            auto results = catalog->search(query, page, bpm, key, selected, prefs.pitch, manualPitch(prefs));
            Array<var> entries;
            for (const auto& item : results.entries) {
                const auto& sample = item.sample;
                const auto addedFile = directory.getChildFile(String(-item.id) + ".wav");
                const auto fit = projectedFit(sample, project, prefs);
                entries.add(object({{"name", sample.name}, {"author", sample.author}, {"pack", sample.group},
                    {"url", item.url}, {"id", item.id}, {"duration", sample.duration},
                    {"metadata", freesoundInfo(sample, item.genres)},
                    {"direct", directProjectMatch(sample, project)},
                    {"placement", webPlacement(projectPlacement(sample, project, fit), fit)},
                    {"canAnalyse", item.bytes <= 5 * 1024 * 1024 && sample.duration <= 28}, {"canAdd", true},
                    {"inLibrary", addedFile.getSize() == item.bytes && addedFile.withFileExtension("json").existsAsFile()}}));
            }
            MessageManager::callAsync([safe, entries = std::move(entries), results = std::move(results), page, bpm, key, request] {
                if (!safe) return;
                safe->openEntries = std::move(results.entries);
                safe->send("lm-freesound", object({{"items", entries}, {"error", results.unreachable ? 3 : 0},
                    {"total", results.total}, {"next", results.hasNext}, {"page", page}, {"bpm", bpm}, {"projectKey", key},
                    {"configured", true}, {"open", true}, {"partial", results.partial}, {"request", request}}));
            });
        });
    }

    void loadMidi() {
        openCatalogJobs.addJob([catalog = &openCatalog, safe = Component::SafePointer<DesktopWebEditor>(this),
                                directory = midiDirectory()] {
            auto items = catalog->midi();
            Array<var> entries;
            for (const auto& midi : items)
                entries.add(object({{"id", midi.id}, {"name", midi.name}, {"collection", midi.pack}, {"kit", midi.kit},
                    {"bpm", midi.bpm}, {"key", midi.key}, {"size", midi.bytes}, {"duration", midi.duration},
                    {"genre", midi.genre}, {"instrument", midi.instrument}, {"meter", midi.meter.label()}, {"part", "Melody"},
                    {"saved", midiTarget(midi, directory).getSize() == midi.bytes}}));
            MessageManager::callAsync([safe, entries = std::move(entries), items = std::move(items)] {
                if (!safe) return;
                safe->midiEntries = std::move(items);
                safe->send("lm-midi", entries);
            });
        });
    }

    File midiDirectory() const {
        return audio.library().midiDirectory();
    }

    void publishImportedMidi() {
        const auto revision = audio.library().midiRevision();
        if (revision == publishedMidiRevision) return;
        publishedMidiRevision = revision;
        localMidiEntries = audio.library().importedMidi();
        Array<var> entries;
        for (const auto& midi : localMidiEntries)
            entries.add(object({{"id", midi.id}, {"name", midi.name}, {"collection", midi.bank}, {"kit", midi.folder},
                {"bpm", roundToInt(midi.bpm * 10) / 10.0}, {"key", webKey(midi.key)},
                {"meter", midi.meter.label()}, {"duration", midi.duration}, {"genre", midi.genre}, {"instrument", midi.instrument},
                {"part", midi.part}, {"bundled", midi.bundled},
                {"pattern", midi.pattern}, {"saved", true}, {"local", true}}));
        send("lm-midi-local", entries);
    }

    void publishMidiPreview(int64 id, int ticket, const MidiPreview& preview) {
        Array<var> notes;
        if (ticket > 0) for (const auto& note : preview.notes) {
            Array<var> row;
            row.add(note.pitch); row.add(note.start); row.add(note.duration); row.add(note.velocity); row.add(note.channel);
            row.add(note.beat); row.add(note.beatDuration);
            notes.add(var(row));
        }
        send("lm-midi-preview", object({{"id", id}, {"ticket", ticket}, {"pattern", preview.pattern},
            {"notes", notes}, {"total", preview.totalNotes}, {"duration", preview.duration}, {"meter", preview.meter.label()},
            {"instrument", preview.instrument}, {"bpm", preview.bpm}, {"key", webKey(preview.key)},
            {"keyTagged", preview.key.certainty == 1.f}}));
    }

    void midiInspect(int64 id, int ticket) {
        const auto local = std::find_if(localMidiEntries.begin(), localMidiEntries.end(),
            [id](const auto& midi) { return midi.id == id; });
        const auto online = std::find_if(midiEntries.begin(), midiEntries.end(),
            [id](const auto& midi) { return midi.id == id; });
        if (local == localMidiEntries.end() && online == midiEntries.end()) return publishMidiPreview(id, ticket, {});
        if (local == localMidiEntries.end())
            if (const auto cached = midiPreviewCache.find(id); cached != midiPreviewCache.end())
                return publishMidiPreview(id, ticket, cached->second);
        auto& pendingTickets = midiPreviewWaiting[id];
        pendingTickets.push_back(ticket);
        if (pendingTickets.size() > 1) return;
        midiPreviewJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), id,
            file = local == localMidiEntries.end() ? File{} : local->file,
            midi = online == midiEntries.end() ? std::optional<CatalogMidi>{} : std::optional<CatalogMidi>{*online}] {
            MidiPreview preview;
            if (file != File{} && file.getSize() >= 14 && file.getSize() <= 8 * 1024 * 1024) {
                FileInputStream stream(file);
                if (stream.openedOk()) preview = inspectMidi(stream);
            } else if (midi) preview = inspectCatalogMidi(*midi);
            MessageManager::callAsync([safe, id, online = file == File{}, preview = std::move(preview)]() mutable {
                if (!safe) return;
                auto completed = safe->midiPreviewWaiting.extract(id);
                if (completed) for (const auto ticket : completed.mapped()) safe->publishMidiPreview(id, ticket, preview);
                if (online && preview.totalNotes > 0) safe->midiPreviewCache.insert_or_assign(id, std::move(preview));
            });
        });
    }

    void midiAction(int64 id, const String& action) {
        if (action == "midi-drag" || action == "midi-show") {
            const auto local = std::find_if(localMidiEntries.begin(), localMidiEntries.end(),
                [id](const auto& midi) { return midi.id == id; });
            if (local != localMidiEntries.end() && local->file.existsAsFile()) {
                auto file = local->file;
                if (action == "midi-drag" && file.hasFileExtension("midi")) {
                    const auto target = audio.library().exportDirectory().getChildFile("MIDI").getChildFile(String(id))
                        .getChildFile(file.getFileNameWithoutExtension() + ".mid");
                    if (target.getSize() != file.getSize() || target.getLastModificationTime() < file.getLastModificationTime()) {
                        if (target.getParentDirectory().createDirectory().failed() || !file.copyFileTo(target)) return;
                    }
                    file = target;
                }
                deliver(file, action == "midi-drag" ? Action::drag : Action::show);
                return;
            }
        }
        const auto found = std::find_if(midiEntries.begin(), midiEntries.end(), [id](const auto& midi) { return midi.id == id; });
        if (found == midiEntries.end()) return;
        const auto directory = midiDirectory();
        if (action == "midi-drag" || action == "midi-show") {
            const auto file = midiTarget(*found, directory);
            if (file.getSize() == found->bytes) deliver(file, action == "midi-drag" ? Action::drag : Action::show);
            return;
        }
        std::vector<CatalogMidi> batch;
        if (action == "midi-save-kit")
            for (const auto& midi : midiEntries) {
                if (midi.pack == found->pack && midi.kit == found->kit) batch.push_back(midi);
            }
        else batch.push_back(*found);
        freesoundAudioJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), directory, batch = std::move(batch)] {
            Array<var> outcomes;
            for (const auto& midi : batch) outcomes.add(object({{"id", midi.id}, {"saved", saveCatalogMidi(midi, directory)}}));
            MessageManager::callAsync([safe, outcomes = std::move(outcomes)] {
                if (safe) safe->send("lm-midi-saved", outcomes);
            });
        });
    }

    void publishOnlineAnalysis(int64 id, const Project& project, const Sample* sample) {
        const auto settings = audio.preferences();
        const auto prepared = sample ? projectedFit(*sample, project, settings) : Fit{};
        const auto fit = sample ? projectCompatibility(*sample, project, prepared) : ProjectCompatibility{};
        const auto placement = sample ? projectPlacement(*sample, project, prepared) : ProjectPlacement{};
        const auto strong = sample && strongProjectFit(*sample, project, prepared, placement, fit);
        send("lm-freesound-analysed", object({{"id", id}, {"profile", projectProfile(project)},
            {"fit", fit.measured ? var(fit.score) : var{}},
            {"level", strong ? 7 : placement.keyMatch < ProjectPlacement::different ? fit.label : 0},
            {"placement", sample ? webPlacement(placement, prepared) : var{}},
            {"metadata", sample ? freesoundInfo(*sample, genresFor(*sample)) : var{}}, {"duration", sample ? sample->duration : 0.}}));
    }

    void freesoundAnalyse(int64 id) {
        const auto project = audio.project();
        if (const auto cached = analysedOnline.find(id); cached != analysedOnline.end())
            return publishOnlineAnalysis(id, project, &cached->second);
        std::optional<FreeSoundEntry> freesound;
        std::optional<OpenSound> open;
        if (id > 0) {
            const auto found = std::find_if(freesoundEntries.begin(), freesoundEntries.end(), [id](const auto& sound) { return sound.id == id; });
            if (found != freesoundEntries.end() && (found->ogg.isNotEmpty() || found->preview.isNotEmpty()) && found->duration <= 120)
                freesound = *found;
        } else {
            const auto found = std::find_if(openEntries.begin(), openEntries.end(), [id](const auto& sound) { return sound.id == id; });
            if (found != openEntries.end() && found->bytes <= 5 * 1024 * 1024 && found->sample.duration <= 28) open = *found;
        }
        if (!freesound && !open) return publishOnlineAnalysis(id, project, nullptr);
        freesoundAnalysisJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), project, id, freesound, open] {
            auto sample = freesound ? analyseFreesoundPreview(*freesound) : analyseOpenCatalogAudio(*open, openCatalogAudio(*open));
            MessageManager::callAsync([safe, project, id, sample = std::move(sample)]() mutable {
                if (!safe) return;
                safe->publishOnlineAnalysis(id, project, sample ? &*sample : nullptr);
                if (!sample) return;
                if (safe->analysedOnline.size() >= 240) safe->analysedOnline.erase(safe->analysedOnline.begin());
                safe->analysedOnline.insert_or_assign(id, std::move(*sample));
            });
        });
    }

    void freesoundRemove(int64 id) {
        if (id == 0 || !freesoundImports.insert(id).second) {
            send("lm-freesound-removed", object({{"id", id}, {"removed", false}}));
            return;
        }
        if (playing && audio.library().downloadId(*playing) == id) { audio.stop(); playing.reset(); }
        if (pending && audio.library().downloadId(pending->sample) == id) pending.reset();
        audio.library().removeDownload(id, [safe = Component::SafePointer<DesktopWebEditor>(this), id](bool removed) {
            if (!safe) return;
            safe->freesoundImports.erase(id);
            safe->send("lm-freesound-removed", object({{"id", id}, {"removed", removed}}));
        });
    }

    void startOnlinePreview(int64 id, int ticket) {
        onlineTicket = ticket;
        if (!audio.canPlayOnline()) return send("lm-online-preview", object({{"id", id}, {"ticket", ticket}}));
        if (const auto cached = onlinePreviews.find(id); cached != onlinePreviews.end() && cached->second.file.existsAsFile())
            return finishOnlinePreview(id, ticket, cached->second);
        std::optional<FreeSoundEntry> freesound;
        std::optional<OpenSound> open;
        if (id > 0) {
            const auto found = std::find_if(freesoundEntries.begin(), freesoundEntries.end(), [id](const auto& sound) { return sound.id == id; });
            if (found != freesoundEntries.end() && (found->ogg.isNotEmpty() || found->preview.isNotEmpty()) && found->duration <= 120)
                freesound = *found;
        } else {
            const auto found = std::find_if(openEntries.begin(), openEntries.end(), [id](const auto& sound) { return sound.id == id; });
            if (found != openEntries.end()) open = *found;
        }
        if (!freesound && !open) return finishOnlinePreview(id, ticket, {});
        freesoundAudioJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), directory = audio.library().onlinePreviewDirectory(),
                                    id, ticket, freesound, open] {
            auto bytes = freesound ? downloadFreesoundPreview(freesound->ogg) : openCatalogAudio(*open);
            auto sample = freesound ? analyseFreesoundPreview(*freesound, bytes) : analyseOpenCatalogAudio(*open, bytes);
            auto extension = freesound ? ".ogg" : ".wav";
            if (freesound && !sample && freesound->preview.isNotEmpty()) {
                bytes = downloadFreesoundPreview(freesound->preview);
                sample = analyseFreesoundPreview(*freesound, bytes, true);
                extension = ".mp3";
            }
            if (sample && directory.createDirectory().wasOk()) {
                sample->hash = SHA256(bytes).toHexString();
                sample->file = directory.getChildFile(sample->hash + extension);
                if (sample->file.getSize() != static_cast<int64>(bytes.getSize()) &&
                    !sample->file.replaceWithData(bytes.getData(), bytes.getSize())) sample.reset();
            } else sample.reset();
            MessageManager::callAsync([safe, id, ticket, sample = std::move(sample)]() mutable {
                if (safe) safe->finishOnlinePreview(id, ticket, std::move(sample));
            });
        });
    }

    void finishOnlinePreview(int64 id, int ticket, std::optional<Sample> sample) {
        if (ticket != onlineTicket) return;
        if (!sample || !audio.playOnline(*sample)) return send("lm-online-preview", object({{"id", id}, {"ticket", ticket}}));
        playing = *sample;
        lastRefit.reset();
        onlinePreviews.insert_or_assign(id, *sample);
        if (onlinePreviews.size() > 12) {
            auto discarded = onlinePreviews.begin();
            if (discarded->first == id) ++discarded;
            if (discarded->second.file != sample->file) discarded->second.file.deleteFile();
            onlinePreviews.erase(discarded);
        }
        const auto project = audio.project();
        const auto fit = audio.previewFit(*sample);
        send("lm-online-preview", object({{"id", id}, {"ticket", ticket}, {"hash", sample->hash},
            {"wave", waveform(sample->features)}, {"duration", sample->duration}, {"loop", sample->loop()},
            {"placement", webPlacement(projectPlacement(*sample, project, fit), fit)},
            {"metadata", freesoundInfo(*sample, genresFor(*sample))}}));
    }

    void freesoundAudio(int64 id, int ticket, bool save) {
        if (id < 0) { openAudio(id, ticket, save); return; }
        const auto item = std::find_if(freesoundEntries.begin(), freesoundEntries.end(),
            [id](const FreeSoundEntry& sound) { return sound.id == id; });
        if (item == freesoundEntries.end()) return;
        if (save && !freesoundImports.insert(id).second) return;
        freesoundAudioJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), sound = *item, ticket, save,
                                    directory = audio.library().freesoundDirectory()] {
            if (save) {
                const auto saved = saveFreesoundSample(sound, directory);
                MessageManager::callAsync([safe, id = sound.id, saved] {
                    if (!safe) return;
                    safe->freesoundImports.erase(id);
                    safe->send("lm-freesound-added", object({{"id", id}, {"saved", saved}}));
                });
                return;
            }
            auto bytes = downloadFreesoundPreview(sound.preview);
            const auto mp3 = !bytes.isEmpty();
            if (!mp3) bytes = downloadFreesoundPreview(sound.ogg);
            const auto data = bytes.isEmpty() ? String{} : Base64::toBase64(bytes.getData(), bytes.getSize());
            MessageManager::callAsync([safe, id = sound.id, ticket, data, mp3] {
                if (safe) safe->send("lm-freesound-audio", object({{"id", id}, {"ticket", ticket}, {"audio", data}, {"mp3", mp3}}));
            });
        });
    }

    void openAudio(int64 id, int ticket, bool save) {
        const auto item = std::find_if(openEntries.begin(), openEntries.end(), [id](const auto& sound) { return sound.id == id; });
        if (item == openEntries.end()) {
            if (save) send("lm-freesound-added", object({{"id", id}, {"saved", false}}));
            else send("lm-freesound-audio", object({{"id", id}, {"ticket", ticket}}));
            return;
        }
        if (save && !freesoundImports.insert(id).second) return;
        freesoundAudioJobs.addJob([safe = Component::SafePointer<DesktopWebEditor>(this), sound = *item, ticket, save,
                                    directory = audio.library().openCatalogDirectory()] {
            if (save) {
                const auto saved = saveOpenCatalogSample(sound, directory);
                MessageManager::callAsync([safe, id = sound.id, saved] {
                    if (!safe) return;
                    safe->freesoundImports.erase(id);
                    if (saved) {
                        safe->audio.library().startSampleImport();
                        safe->audio.library().rescan();
                    }
                    safe->send("lm-freesound-added", object({{"id", id}, {"saved", saved}}));
                });
                return;
            }
            const auto bytes = openCatalogAudio(sound);
            const auto data = bytes.isEmpty() ? String{} : Base64::toBase64(bytes.getData(), bytes.getSize());
            MessageManager::callAsync([safe, id = sound.id, ticket, data] {
                if (safe) safe->send("lm-freesound-audio", object({{"id", id}, {"ticket", ticket}, {"audio", data}, {"format", "wav"}}));
            });
            if (const auto metadata = analyseOpenCatalogAudio(sound, bytes)) {
                auto result = object({{"id", sound.id}, {"metadata", freesoundInfo(*metadata, genresFor(*metadata))},
                    {"duration", metadata->duration}});
                MessageManager::callAsync([safe, id = sound.id, sample = *metadata, result = std::move(result)]() mutable {
                    if (!safe) return;
                    safe->openCatalogJobs.addJob([catalog = &safe->openCatalog, id, sample = std::move(sample)]() mutable {
                        catalog->rememberAnalysis(id, std::move(sample));
                    });
                    safe->send("lm-freesound-analysed", result);
                });
            }
        });
    }

    void handle(const var& command) {
        const auto type = command["type"].toString();
        if (type == "boot") {
            english = command["language"].toString() == "en";
            ready = true; catalogRevision = -1; publishedMidiRevision = -1; lastState.clear();
            Array<var> genres;
            for (const auto& genre : genreDefinitions())
                genres.add(object({{"name", genre.label}, {"family", genre.family}, {"parent", genre.parent}}));
            send("lm-genres", genres);
            send("lm-freesound-config", freesoundKey.isNotEmpty());
            return;
        }
        if (type == "play-stop") { audio.stop(); return; }
        if (type == "volume") { audio.setVolume(float(command["value"])); return; }
        if (type == "analyze") {
            const auto state = audio.captureStatus();
            if (state >= CaptureState::waiting && state <= CaptureState::analysing) audio.cancelCapture();
            else if (audio.bridgeConnected()) audio.startProjectAnalysis();
            return;
        }
        if (type == "choose-folder" || type == "choose-reference") { choose(type == "choose-folder"); return; }
        if (type == "open-samples") {
            const auto folder = audio.library().samplesDirectory();
            if (folder != File{} && folder.createDirectory().wasOk()) folder.startAsProcess();
            else notice(String::fromUTF8("Папка сэмплов недоступна"));
            return;
        }
        if (type == "rescan") { audio.library().rescan(); return; }
        if (type == "bridge") { audio.selectBridge(command["id"].toString()); return; }
        if (type == "bpm" || type == "key" || type == "project") { prefs(command); return; }
        if (type == "open-catalog") { searchOpen(command); return; }
        if (type == "midi-catalog") { loadMidi(); return; }
        if (type == "midi-inspect") {
            midiInspect(static_cast<int64>(command["id"]), int(command["ticket"]));
            return;
        }
        if (type == "midi-save" || type == "midi-save-kit" || type == "midi-drag" || type == "midi-show") {
            midiAction(static_cast<int64>(command["id"]), type);
            return;
        }
        if (type == "freesound" || type == "freesound-connect") { freesound(command, type == "freesound-connect"); return; }
        if (type == "freesound-analyse") { freesoundAnalyse(static_cast<int64>(command["id"])); return; }
        if (type == "online-preview") { startOnlinePreview(static_cast<int64>(command["id"]), int(command["ticket"])); return; }
        if (type == "online-stop") { onlineTicket = 0; audio.stop(); return; }
        if (type == "freesound-remove") { freesoundRemove(static_cast<int64>(command["id"])); return; }
        if (type == "freesound-add" || type == "freesound-audio") {
            freesoundAudio(static_cast<int64>(command["id"]), int(command["ticket"]), type == "freesound-add");
            return;
        }
        if (type.startsWith("window-")) {
            if (auto* window = findParentComponentOfClass<DocumentWindow>()) {
                if (type == "window-close") window->closeButtonPressed();
                if (type == "window-minimize") window->setMinimised(true);
                if (type == "window-zoom") window->setFullScreen(!window->isFullScreen());
                if (type == "window-drag-start") windowDrag.begin(*window, double(command["x"]));
                if (type == "window-drag-move") windowDrag.move(double(command["x"]), double(command["y"]));
                if (type == "window-drag-end") windowDrag.end();
            }
            return;
        }
        const auto hash = command["id"].toString();
        const auto slot = int(command.getProperty("slot", -1));
        if (type == "pad-clear") { if (slot < 0) for (size_t i = 0; i < drumPadCount; ++i) audio.setDrumPad(i, {});
            else if (slot < int(drumPadCount)) audio.setDrumPad(size_t(slot), {});
            return; }
        if (hash.length() != 64 || !hash.containsOnly("0123456789abcdef")) return;
        if (type == "online-pause" || type == "preview-pause") { audio.pausePreview(hash, bool(command["value"])); return; }
        if (type == "seek") { audio.seekPreview(hash, double(command.getProperty("position", -1.))); return; }
        const auto sample = audio.library().findSample(hash);
        if (!sample) return;
        if (type == "favorite") { audio.library().setFavorite(hash, bool(command["value"])); return; }
        if (type == "pad" && slot >= 0 && slot < int(drumPadCount)) { audio.setDrumPad(size_t(slot), hash); return; }
        if (type == "similar" || type == "pair") { related(*sample, type == "pair"); return; }
        if (sample->missing) return;
        if (type == "play") { playing = *sample; lastRefit.reset(); audio.play(*sample); }
        else if (type == "warm") { if (!pending && !audio.exportStatus().busy) audio.exportSample(*sample, false); }
        else if (type == "drag") transfer(*sample, Action::drag, bool(command["original"]));
        else if (type == "copy") transfer(*sample, Action::copy, false);
        else if (type == "show") transfer(*sample, Action::show, bool(command["original"]));
        else if (type == "show-source") sample->file.revealToUser();
        else if (type == "variants") audio.generateVariations(*sample);
    }
};
}

std::unique_ptr<juce::AudioProcessorEditor> makeDesktopWebEditor(Processor& processor, const juce::File& directory) {
    if (!juce::WebBrowserComponent::areOptionsSupported(DesktopWebEditor::options(directory, processor.library().bankDirectory()))) return {};
    return std::make_unique<DesktopWebEditor>(processor, directory);
}
}
