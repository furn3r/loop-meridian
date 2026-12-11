#include <juce_gui_basics/juce_gui_basics.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace vt {
bool copySound(const juce::File& file, juce::Component& owner) {
#ifdef _WIN32
    const auto* peer = owner.getPeer();
    if (!peer || !file.existsAsFile()) return false;
    const auto path = file.getFullPathName();
    const auto count = static_cast<size_t>(path.length());
    const auto bytes = sizeof(DROPFILES) + (count * 2 + 2) * sizeof(wchar_t);
    auto memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!memory) return false;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (!drop) { GlobalFree(memory); return false; }
    drop->pFiles = sizeof(DROPFILES); drop->fWide = TRUE;
    path.copyToUTF16(reinterpret_cast<wchar_t*>(drop + 1), (count * 2 + 1) * sizeof(wchar_t));
    GlobalUnlock(memory);
    bool copied = false;
    if (OpenClipboard(static_cast<HWND>(peer->getNativeHandle()))) {
        copied = EmptyClipboard() && SetClipboardData(CF_HDROP, memory) != nullptr;
        CloseClipboard();
    }
    if (!copied) GlobalFree(memory);
    return copied;
#else
    juce::ignoreUnused(owner);
    juce::SystemClipboard::copyTextToClipboard(file.getFullPathName());
    return file.existsAsFile();
#endif
}
}
