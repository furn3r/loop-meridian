#include "Bridge.h"
#include <algorithm>
#include <cmath>

namespace vt {
namespace {
using namespace juce;
constexpr uint32 magic = 0x56544b31;
constexpr auto aliveFor = 2500.0;
auto clockMs() { return Time::getMillisecondCounterHiRes(); }
File sessionFile(const File& directory) { return directory.getChildFile("bridge-session.json"); }

var object(std::initializer_list<std::pair<Identifier, var>> fields) {
    auto result = std::make_unique<DynamicObject>();
    for (const auto& [key, value] : fields) result->setProperty(key, value);
    return var(result.release());
}

bool send(InterprocessConnection& socket, const var& message) {
    const auto json = JSON::toString(message, true);
    return socket.sendMessage(MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8()));
}
var read(const MemoryBlock& message) {
    if (message.getSize() > 32768 || message.getSize() == 0) return {};
    return JSON::parse(String::fromUTF8(static_cast<const char*>(message.getData()), static_cast<int>(message.getSize())));
}
double number(const var& value, double fallback = 0.) {
    if (!value.isInt() && !value.isInt64() && !value.isDouble()) return fallback;
    const auto n = static_cast<double>(value);
    return std::isfinite(n) ? n : fallback;
}

var encodeFit(Fit fit) {
    return object({{"ratio", fit.tempoRatio}, {"bpm", fit.targetBpm}, {"beats", fit.projectBeats}, {"pitch", fit.semitones},
        {"anchor", fit.phaseAnchor}, {"meter", fit.meter.label()},
        {"tempoApplied", fit.tempoApplied}, {"keyApplied", fit.keyApplied}, {"excessive", fit.excessive}});
}
Fit decodeFit(const var& value) {
    Fit fit;
    fit.tempoRatio = std::clamp(number(value["ratio"], 1.), .25, 4.);
    fit.projectBeats = std::clamp(number(value["beats"]), 0., 256.);
    fit.phaseAnchor = std::clamp(number(value["anchor"]), -1.e9, 1.e9);
    fit.meter = meterFromLabel(value["meter"].toString());
    fit.targetBpm = std::clamp(number(value["bpm"]), 0., 600.);
    fit.semitones = static_cast<int>(std::clamp(number(value["pitch"]), -12., 12.));
    fit.tempoApplied = static_cast<bool>(value["tempoApplied"]) && fit.targetBpm > 0;
    fit.keyApplied = static_cast<bool>(value["keyApplied"]);
    fit.excessive = static_cast<bool>(value["excessive"]);
    return fit;
}

var snapshot(Processor& processor) {
    const auto p = processor.project();
    const auto playback = processor.playback();
    const auto fset = object({{"bpm", p.bpm}, {"bar", p.barBeats}, {"source", p.source}, {"features", encodeFeatures(p.features)},
        {"root", p.key.root}, {"minor", p.key.minor}, {"confidence", p.key.certainty}, {"modeKnown", p.key.modeKnown}});
    const auto listening = object({{"hash", playback.hash}, {"name", playback.name}, {"error", playback.error},
        {"original", playback.original.getFullPathName()}, {"fitted", playback.fitted.getFullPathName()}, {"fit", encodeFit(playback.fit)},
        {"busy", playback.busy}, {"active", playback.active}, {"duration", playback.duration}, {"paused", playback.paused}});
    return object({{"type", "state"}, {"name", processor.trackName()}, {"project", fset}, {"listening", listening},
        {"reference", processor.captureReferenceName()}, {"capture", static_cast<int>(processor.captureStatus())},
        {"captureProgress", processor.captureProgress()}, {"previewProgress", processor.previewProgress()},
        {"sampleRate", processor.deviceRate()}, {"phaseActive", processor.phaseActive()}, {"phaseAvailable", processor.phaseAvailable()},
        {"seekAvailable", true}, {"onlinePreview", true}});
}

File optionalFile(const var& value) {
    auto path = value.toString();
    return File::isAbsolutePath(path) ? File(path) : File{};
}
void applyState(BridgeState& s, const var& input) {
    const auto p = input["project"];
    s.name = input["name"].toString();
    s.project = {number(p["bpm"]), number(p["bar"], 4.), {static_cast<int>(number(p["root"], -1.)),
        static_cast<bool>(p["minor"]), static_cast<float>(std::clamp(number(p["confidence"]), 0., 1.)),
        static_cast<bool>(p.getProperty("modeKnown", true))},
        decodeFeatures(p["features"]), p["source"].toString()};
    const auto a = input["listening"];
    s.playback = {a["hash"].toString(), a["name"].toString(), a["error"].toString(), optionalFile(a["fitted"]),
        optionalFile(a["original"]), decodeFit(a["fit"]), static_cast<bool>(a["busy"]), static_cast<bool>(a["active"]), number(a["duration"]),
        static_cast<bool>(a["paused"])};
    s.reference = input["reference"].toString();
    s.capture = static_cast<CaptureState>(static_cast<int>(std::clamp(number(input["capture"]), 0., static_cast<double>(CaptureState::failed))));
    s.captureProgress = static_cast<float>(std::clamp(number(input["captureProgress"]), 0., 1.));
    s.previewProgress = static_cast<float>(std::clamp(number(input["previewProgress"]), 0., 1.));
    s.sampleRate = std::clamp(number(input["sampleRate"], 44100.), 8000., 192000.);
    s.phaseActive = static_cast<bool>(input["phaseActive"]); s.phaseAvailable = static_cast<bool>(input["phaseAvailable"]);
    s.seekAvailable = static_cast<bool>(input["seekAvailable"]);
    s.onlinePreview = static_cast<bool>(input["onlinePreview"]);
}

class DesktopPeer final : public InterprocessConnection {
public:
    explicit DesktopPeer(String token) : InterprocessConnection(false, magic), token_(std::move(token)) {}
    ~DesktopPeer() override { disconnect(-1, Notify::no); }
    double created = clockMs();
    void connectionMade() override {}
    void connectionLost() override {
        const ScopedLock lock(mutex_);
        lastSeen_ = 0;
    }
    void messageReceived(const MemoryBlock& data) override {
        const auto message = read(data);
        const auto type = message["type"].toString();
        const ScopedLock lock(mutex_);
        if (type == "hello" && message["auth"].toString() == token_) {
            const auto id = message["id"].toString();
            if (id.length() != 32 || !id.containsOnly("0123456789abcdef")) return;
            state_.id = id;
            send(*this, object({{"type", "ready"}}));
        } else if (type == "state" && state_.id.isNotEmpty()) {
            applyState(state_, message);
            lastSeen_ = clockMs();
        }
    }
    std::optional<BridgeState> state() const {
        const ScopedLock lock(mutex_);
        if (lastSeen_ <= 0 || clockMs() - lastSeen_ > aliveFor) return {};
        return state_;
    }
private:
    String token_;
    mutable CriticalSection mutex_;
    BridgeState state_;
    double lastSeen_ = 0;
};
}

class DesktopBridge::Impl : public InterprocessConnectionServer {
public:
    explicit Impl(const File& dir) : descriptor_(sessionFile(dir)), token_(Uuid().toString() + Uuid().toString()) {
        if (dir.createDirectory().failed() || !beginWaitingForSocket(0, "127.0.0.1")) return;
        ready_ = descriptor_.replaceWithText(JSON::toString(object({{"port", getBoundPort()}, {"auth", token_}}), true));
        if (!ready_) stop();
    }
    ~Impl() override {
        stop();
        if (ready_ && JSON::parse(descriptor_).getProperty("auth", {}).toString() == token_) descriptor_.deleteFile();
        peers_.clear();
    }
    InterprocessConnection* createConnectionObject() override {
        const ScopedLock lock(mutex_);
        const auto now = clockMs();
        std::erase_if(peers_, [now](const auto& peer) { return !peer->isConnected() && now - peer->created > aliveFor; });
        auto peer = std::make_unique<DesktopPeer>(token_);
        const auto* handle = peer.get();
        peers_.push_back(std::move(peer));
        return const_cast<DesktopPeer*>(handle);
    }
    std::optional<BridgeState> state() const {
        const ScopedLock lock(mutex_);
        auto* peer = active();
        return peer ? peer->state() : std::nullopt;
    }
    std::vector<std::pair<String, String>> endpoints() const {
        const ScopedLock lock(mutex_);
        std::vector<std::pair<String, String>> result;
        for (const auto& peer : peers_)
            if (auto info = peer->state()) result.emplace_back(info->id, info->name);
        return result;
    }
    bool command(const var& message) const {
        const ScopedLock lock(mutex_);
        if (auto* peer = active()) return send(*peer, message);
        return false;
    }
    void select(const String& id) {
        const ScopedLock lock(mutex_);
        if (selected_ == id) return;
        if (auto* peer = active()) send(*peer, object({{"type", "stop"}}));
        selected_ = id;
    }
    bool listening() const { return ready_; }
private:
    DesktopPeer* active() const {
        DesktopPeer* first = nullptr;
        for (const auto& peer : peers_) if (auto info = peer->state()) {
            if (!first) first = peer.get();
            if (info->id == selected_) return peer.get();
        }
        return first;
    }
    File descriptor_;
    String token_, selected_;
    mutable CriticalSection mutex_;
    std::vector<std::unique_ptr<DesktopPeer>> peers_;
    bool ready_ = false;
};

class HostBridge::Impl : private Thread, private InterprocessConnection {
public:
    Impl(Processor& owner, const File& dir) : Thread("V Takt Bridge"), InterprocessConnection(false, magic),
        owner_(owner), descriptor_(sessionFile(dir)), id_(Uuid().toString()) { startThread(); }
    ~Impl() override {
        signalThreadShouldExit(); notify(); waitForThreadToExit(-1);
        disconnect(-1, Notify::no);
    }
    bool connected() const { return ready_.load(std::memory_order_relaxed); }
private:
    void run() override {
        while (!threadShouldExit()) {
            if (!isConnected()) {
                const auto session = JSON::parse(descriptor_);
                const auto auth = session["auth"].toString();
                const auto port = static_cast<int>(std::clamp(number(session["port"]), 0., 65535.));
                if (port > 0 && auth.length() == 64 && connectToSocket("127.0.0.1", port, 250)) {
                    if (!send(*this, object({{"type", "hello"}, {"id", id_}, {"auth", auth}})))
                        disconnect();
                    else handshakeUntil_ = clockMs() + aliveFor;
                }
                wait(350);
            } else if (ready_) {
                if (!send(*this, snapshot(owner_))) disconnect();
                wait(80);
            } else {
                if (clockMs() > handshakeUntil_) disconnect();
                wait(100);
            }
        }
    }
    void connectionMade() override {}
    void connectionLost() override {
        ready_ = false;
        if (remotePlaying_.exchange(false)) owner_.stop();
        if (remoteCapture_.exchange(false)) owner_.cancelCapture();
    }
    void messageReceived(const MemoryBlock& data) override {
        const auto message = read(data);
        const auto type = message["type"].toString();
        if (type == "ready") { ready_ = true; notify(); return; }
        if (!ready_) return;
        if (type == "play") {
            const auto hash = message["hash"].toString();
            if (hash.length() != 64 || !hash.containsOnly("0123456789abcdef")) return;
            remotePlaying_ = true;
            owner_.bridgePlay(hash, decodeFit(message["fit"]), static_cast<float>(number(message["volume"], .59)));
        } else if (type == "play-online") {
            const auto hash = message["hash"].toString();
            if (hash.length() != 64 || !hash.containsOnly("0123456789abcdef")) return;
            remotePlaying_ = true;
            owner_.bridgePlayOnline(hash, message["format"].toString(), message["name"].toString().substring(0, 200),
                static_cast<bool>(message["loop"]), decodeFit(message["fit"]), static_cast<float>(number(message["volume"], .59)));
        } else if (type == "pause") {
            if (remotePlaying_) owner_.pausePreview(message["hash"].toString(), static_cast<bool>(message["paused"]));
        } else if (type == "seek") {
            if (remotePlaying_) owner_.seekPreview(message["hash"].toString(), number(message["position"], -1.));
        } else if (type == "stop") {
            remotePlaying_ = false; owner_.stop();
        } else if (type == "capture") {
            const auto start = static_cast<bool>(message["start"]);
            remoteCapture_ = start;
            if (start) owner_.startProjectAnalysis();
            else owner_.cancelCapture();
        } else if (type == "volume") owner_.setVolume(static_cast<float>(number(message["gain"], .59)));
    }
    Processor& owner_;
    File descriptor_;
    String id_;
    std::atomic<bool> ready_{false}, remotePlaying_{false}, remoteCapture_{false};
    double handshakeUntil_ = 0;
};

DesktopBridge::DesktopBridge(const File& directory) : impl_(std::make_unique<Impl>(directory)) {}
DesktopBridge::~DesktopBridge() = default;
std::optional<BridgeState> DesktopBridge::state() const { return impl_->state(); }
std::vector<std::pair<String, String>> DesktopBridge::endpoints() const { return impl_->endpoints(); }
void DesktopBridge::select(const String& id) { impl_->select(id); }
bool DesktopBridge::capture(bool start) { return impl_->command(object({{"type", "capture"}, {"start", start}})); }
bool DesktopBridge::play(const String& hash, Fit fit, float volume) {
    return impl_->command(object({{"type", "play"}, {"hash", hash}, {"fit", encodeFit(fit)}, {"volume", volume}}));
}
bool DesktopBridge::playOnline(const Sample& sample, Fit fit, float volume) {
    return impl_->command(object({{"type", "play-online"}, {"hash", sample.hash}, {"format", sample.file.getFileExtension()},
        {"name", sample.name}, {"loop", sample.loop()}, {"fit", encodeFit(fit)}, {"volume", volume}}));
}
bool DesktopBridge::pause(const String& hash, bool paused) {
    return impl_->command(object({{"type", "pause"}, {"hash", hash}, {"paused", paused}}));
}
bool DesktopBridge::seek(const String& hash, double position) {
    return impl_->command(object({{"type", "seek"}, {"hash", hash}, {"position", position}}));
}
bool DesktopBridge::stop() { return impl_->command(object({{"type", "stop"}})); }
bool DesktopBridge::volume(float gain) { return impl_->command(object({{"type", "volume"}, {"gain", gain}})); }
bool DesktopBridge::listening() const { return impl_->listening(); }
HostBridge::HostBridge(Processor& processor, const File& directory) : impl_(std::make_unique<Impl>(processor, directory)) {}
HostBridge::~HostBridge() = default;
bool HostBridge::connected() const { return impl_->connected(); }
}
