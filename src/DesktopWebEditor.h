#pragma once

#include "Processor.h"

namespace vt {
std::unique_ptr<juce::AudioProcessorEditor> makeDesktopWebEditor(Processor&, const juce::File&);
}
