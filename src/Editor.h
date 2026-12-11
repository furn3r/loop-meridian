#pragma once
#include "Processor.h"

namespace vt {
juce::AudioProcessorEditor* makeBridgeEditor(Processor&);
class Editor final : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget {
public:
    explicit Editor(Processor&);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void paintOverChildren(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray&, int, int) override;
private:
    class Impl;
    std::unique_ptr<Impl> ui_;
};
}
