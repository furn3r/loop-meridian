#include "Processor.h"
#if JUCE_WINDOWS
#include "DesktopWebEditor.h"
#endif
#include <juce_audio_devices/juce_audio_devices.h>

namespace vt {
namespace {
using namespace juce;
class PreviewDevice final : public AudioIODeviceCallback {
public:
    explicit PreviewDevice(Processor& processor) : audio_(processor) {
        devices_.addAudioCallback(this);
        devices_.initialiseWithDefaultDevices(0, 2);
    }
    ~PreviewDevice() override { devices_.removeAudioCallback(this); }
    void audioDeviceAboutToStart(AudioIODevice* device) override {
        audio_.prepareToPlay(device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    }
    void audioDeviceStopped() override { audio_.releaseResources(); }
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputs, int count,
        int frames, const AudioIODeviceCallbackContext&) override {
        if (count < 1 || count > 2 || frames < 1) return;
        AudioBuffer<float> buffer(outputs, count, frames);
        buffer.clear();
        audio_.processBlock(buffer, midi_);
    }
private:
    Processor& audio_;
    AudioDeviceManager devices_;
    MidiBuffer midi_;
};

class BrowserWindow final : public DocumentWindow {
public:
    explicit BrowserWindow(std::unique_ptr<AudioProcessorEditor> editor, bool integratedTitleBar) :
        DocumentWindow("Loop Meridian", Colour(0xff17171f), DocumentWindow::allButtons) {
        setUsingNativeTitleBar(!integratedTitleBar);
        if (integratedTitleBar) {
            setTitleBarHeight(0);
            setTitleBarButtonsRequired(0, false);
        }
        setContentOwned(editor.release(), true);
        setResizable(true, true);
        setResizeLimits(928, 654, 7680, 4320);
        if (const auto* display = Desktop::getInstance().getDisplays().getPrimaryDisplay()) {
            const auto usable = display->userArea.reduced(12);
            centreWithSize(jlimit(928, 1320, jmin(getWidth(), usable.getWidth())),
                jlimit(654, 930, jmin(getHeight(), usable.getHeight())));
        } else centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class DesktopApplication final : public JUCEApplication {
public:
    const String getApplicationName() override { return "Loop Meridian"; }
    const String getApplicationVersion() override { return LOOP_MERIDIAN_VERSION; }
    bool moreThanOneInstanceAllowed() override { return false; }
    void initialise(const String&) override {
        const auto directory = Library::defaultDirectory();
        state_ = directory.getChildFile("desktop-state.json");
        audio_ = std::make_unique<Processor>();
        audio_->enableDesktopBridge(directory);
        audio_->library().startSampleImport();
        MemoryBlock data;
        if (state_.getSize() <= 128 * 1024 && state_.loadFileAsData(data) && data.getSize() > 0)
            audio_->setStateInformation(data.getData(), static_cast<int>(data.getSize()));
        auto preview = audio_->preferences();
        preview.sync = preview.pitch = true;
        preview.speedStep = preview.transpose = 0;
        preview.manualTranspose = false;
        audio_->setPreferences(preview);
        device_ = std::make_unique<PreviewDevice>(*audio_);
        std::unique_ptr<AudioProcessorEditor> editor;
#if JUCE_WINDOWS
        editor = makeDesktopWebEditor(*audio_, directory);
#endif
        const auto integratedTitleBar = editor != nullptr;
        if (!editor) editor.reset(audio_->createEditorIfNeeded());
        window_ = std::make_unique<BrowserWindow>(std::move(editor), integratedTitleBar);
    }
    void anotherInstanceStarted(const String&) override { if (window_) window_->toFront(true); }
    void shutdown() override {
        if (audio_) {
            audio_->stop();
            MemoryBlock data;
            audio_->getStateInformation(data);
            state_.replaceWithData(data.getData(), data.getSize());
        }
        window_.reset();
        device_.reset();
        audio_.reset();
    }
private:
    File state_;
    std::unique_ptr<Processor> audio_;
    std::unique_ptr<PreviewDevice> device_;
    std::unique_ptr<BrowserWindow> window_;
};
}
}

START_JUCE_APPLICATION(vt::DesktopApplication)
