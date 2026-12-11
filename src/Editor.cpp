#include "Editor.h"
#include <LoopMeridianMark.h>
#include "Freesound.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace vt {
bool copySound(const juce::File&, juce::Component&);
namespace {
using namespace juce;
const Colour background{0xff131316}, panel{0xff18181d}, elevated{0xff1d1d24}, quiet{0xff24242b}, border{0xff303038};
const Colour ink{0xfff4f2fa}, secondary{0xffb4b1c2}, muted{0xff9692aa};
const Colour accent{0xffbfabfa}, accentInk{0xff201633}, selected{0xff2b243b};
const Colour accentWave{0xffb69bf3}, neutralWave{0xff777488}, live{0xff91d6bc};
const String separator = String::fromUTF8("  ·  ");
const String freesoundTitle = String::fromUTF8("Freesound · CC0");

Font font(float size, bool strong = false) { return Font(FontOptions(strong ? "Segoe UI Semibold" : "Segoe UI", size * 1.14f, Font::plain)); }
Font mono(float size) { return Font(FontOptions("Consolas", size * 1.10f, Font::plain)); }
String uniformTime(double seconds) {
    if (seconds > 0. && seconds < 10.) return String(seconds, seconds < 1. ? 2 : 1) + " s";
    const auto secs = std::max(0, roundToInt(seconds));
    return String(secs / 60) + ":" + String(secs % 60).paddedLeft('0', 2);
}
String bpmText(double bpm) {
    return bpm > 0 ? String(bpm, std::abs(std::round(bpm) - bpm) < .045 ? 0 : 1) + " BPM" : String{};
}
String tonalText(const Sample& s) {
    if (s.rootMidi >= 0) return pitchName(s.rootMidi) + String(s.rootMidi / 12 - 1);
    if (s.features.key.valid()) return pitchName(s.features.key.root) +
        (s.features.key.modeKnown ? (s.features.key.minor ? " min" : " maj") : "");
    return {};
}
void drawWave(Graphics& g, Rectangle<float> box, const Sample& sample, Colour colour) {
    if (box.getWidth() < 12.f) return;
    const auto& wave = sample.features.wave;
    const auto step = box.getWidth() / static_cast<float>(wave.size());
    const auto mid = box.getCentreY();
    g.setColour(colour.withAlpha(.23f));
    g.fillRect(box.getX(), mid - .5f, box.getWidth(), 1.f);
    g.setColour(colour);
    for (size_t i = 0; i < wave.size(); ++i) {
        const auto height = std::clamp(wave[i], 0.f, 1.f) * (box.getHeight() - 3);
        if (height < 1.f) continue;
        const auto width = std::min(step, std::max(1.25f, step - 1.1f));
        g.fillRect(box.getX() + i * step + (step - width) / 2, mid - height / 2, width, height);
    }
}

class Theme final : public LookAndFeel_V4 {
public:
    Theme() {
        setColour(TextButton::buttonColourId, quiet);
        setColour(TextButton::buttonOnColourId, accent);
        setColour(TextButton::textColourOffId, ink);
        setColour(TextButton::textColourOnId, accentInk);
        setColour(Label::textColourId, ink);
        setColour(TextEditor::backgroundColourId, background);
        setColour(TextEditor::outlineColourId, border);
        setColour(TextEditor::focusedOutlineColourId, accentWave);
        setColour(TextEditor::textColourId, ink);
        setColour(TextEditor::highlightColourId, selected);
        setColour(TextEditor::highlightedTextColourId, ink);
        setColour(TextEditor::shadowColourId, Colours::transparentBlack);
        setColour(ComboBox::backgroundColourId, quiet);
        setColour(ComboBox::outlineColourId, border);
        setColour(ComboBox::textColourId, ink);
        setColour(ComboBox::arrowColourId, secondary);
        setColour(ListBox::backgroundColourId, panel);
        setColour(ScrollBar::thumbColourId, Colour(0xff595568));
        setColour(PopupMenu::backgroundColourId, quiet);
        setColour(PopupMenu::textColourId, ink);
        setColour(PopupMenu::highlightedBackgroundColourId, selected);
        setColour(PopupMenu::highlightedTextColourId, accent);
        setColour(Slider::trackColourId, accentWave);
        setColour(Slider::thumbColourId, accent);
        setColour(Slider::backgroundColourId, quiet);
    }
    Font getTextButtonFont(TextButton&, int height) override { return font(jlimit(12.f, 14.f, height * .44f), true); }
    Font getPopupMenuFont() override { return font(14); }
    void drawTextEditorOutline(Graphics& g, int w, int h, TextEditor& editor) override {
        if (editor.getComponentID() != "sample-search") {
            LookAndFeel_V4::drawTextEditorOutline(g, w, h, editor);
            return;
        }
        g.setColour(editor.hasKeyboardFocus(false) ? accentWave : border);
        g.drawRoundedRectangle(Rectangle<float>(.5f, .5f, w - 1.f, h - 1.f), 8.f, 1.f);
    }
    void drawButtonText(Graphics& g, TextButton& button, bool hover, bool down) override {
        const auto id = button.getComponentID();
        if (id != "filter-chip") {
            LookAndFeel_V4::drawButtonText(g, button, hover, down);
            return;
        }
        g.setColour(hover ? ink : button.findColour(TextButton::textColourOffId));
        g.setFont(font(14, true));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().withTrimmedLeft(12).withTrimmedRight(22),
            Justification::centredLeft, 1);
        const auto x = static_cast<float>(button.getWidth()) - 13.f;
        const auto y = button.getHeight() * .5f;
        Path arrow; arrow.startNewSubPath(x - 3.f, y - 1.5f); arrow.lineTo(x, y + 1.5f); arrow.lineTo(x + 3.f, y - 1.5f);
        g.strokePath(arrow, PathStrokeType(1.2f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    void drawCallOutBoxBackground(CallOutBox&, Graphics& g, const Path& p, Image&) override {
        g.setColour(panel);
        g.fillPath(p);
        g.setColour(border);
        g.strokePath(p, PathStrokeType(1.f));
    }
    void drawButtonBackground(Graphics& g, Button& button, const Colour& colour, bool hover, bool down) override {
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.65f);
        if (!bounds.isEmpty()) {
            const auto id = button.getComponentID();
            auto fill = (hover || down) ? (colour.isTransparent() ? quiet : colour.brighter(down ? .13f : .07f)) : colour;
            if (id == "view-tab") fill = hover || down ? quiet.withAlpha(.65f) : Colours::transparentBlack;
            if (!button.isEnabled()) fill = fill.withMultipliedAlpha(.43f);
            g.setColour(fill);
            g.fillRoundedRectangle(bounds, 7.f);
            if (id == "filter-chip" || id == "transfer" || id == "connection") {
                g.setColour(colour == selected ? accentWave.withAlpha(.44f) : border);
                g.drawRoundedRectangle(bounds.reduced(.4f), 7.f, 1.f);
            }
            if (id == "view-tab" && colour == selected) {
                g.setColour(accentWave);
                g.fillRect(8.f, bounds.getBottom() - 2.f, bounds.getWidth() - 15.f, 2.f);
            }
            if (button.hasKeyboardFocus(true)) {
                g.setColour(accentWave);
                g.drawRoundedRectangle(bounds.reduced(1), 6.f, 1.15f);
            }
        }
    }
};

class IconButton final : public Button {
public:
    enum Icon { play, stop, menu, drag, chevron, heart };
    IconButton(String id, Icon glyph) : Button(std::move(id)), icon(glyph) {}
    std::function<void(Component&)> onDrag;
    Icon icon;
    bool highlighted = false;
    void paintButton(Graphics& g, bool hover, bool down) override {
        auto bounds = getLocalBounds().toFloat().reduced(1.f);
        const auto filled = highlighted && icon != heart;
        g.setColour((filled ? accent : quiet).withMultipliedAlpha(isEnabled() ? 1.f : .45f));
        if (filled || hover || down || icon == stop) g.fillRoundedRectangle(bounds, 6);
        if (hasKeyboardFocus(false)) {
            g.setColour(accentWave);
            g.drawRoundedRectangle(bounds, 6, 1);
        }
        g.setColour((filled ? accentInk : highlighted ? accent : secondary).withMultipliedAlpha(isEnabled() ? 1.f : .47f));
        auto x = bounds.getCentreX(), y = bounds.getCentreY();
        if (icon == play) {
            Path p; p.startNewSubPath(x - 3.8f, y - 5.4f);
            p.lineTo(x + 5.65f, y); p.lineTo(x - 3.8f, y + 5.4f); p.closeSubPath();
            g.fillPath(p);
        } else if (icon == stop) {
            g.fillRoundedRectangle(x - 4.7f, y - 4.7f, 9.4f, 9.4f, 1.1f);
        } else if (icon == menu) {
            for (int i = -1; i <= 1; ++i) g.fillEllipse(x - 1.15f + 4.8f * i, y - 1.15f, 2.3f, 2.3f);
        } else if (icon == chevron) {
            Path p; p.startNewSubPath(x - 4, y - 2); p.lineTo(x, y + 2); p.lineTo(x + 4, y - 2);
            g.strokePath(p, PathStrokeType(1.4f, PathStrokeType::curved, PathStrokeType::rounded));
        } else if (icon == heart) {
            Path p; p.startNewSubPath(x, y + 5.3f);
            p.cubicTo(x - 10.2f, y - 1.6f, x - 4.7f, y - 8.3f, x, y - 3.2f);
            p.cubicTo(x + 4.7f, y - 8.3f, x + 10.2f, y - 1.6f, x, y + 5.3f);
            p.closeSubPath();
            if (highlighted) g.fillPath(p);
            else g.strokePath(p, PathStrokeType(1.35f));
        } else {
            Path p;
            p.startNewSubPath(x - 5.5f, y + 5.5f); p.lineTo(x - 5.5f, y - 1.f);
            p.startNewSubPath(x - 5.5f, y + 5.5f); p.lineTo(x + 1.f, y + 5.5f);
            p.startNewSubPath(x - 1.f, y + 1.f); p.lineTo(x + 5.5f, y - 5.5f);
            p.startNewSubPath(x + 5.5f, y - 5.5f); p.lineTo(x - .5f, y - 5.5f);
            p.startNewSubPath(x + 5.5f, y - 5.5f); p.lineTo(x + 5.5f, y + .5f);
            g.strokePath(p, PathStrokeType(1.35f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
    void mouseDown(const MouseEvent& e) override { started_ = false; Button::mouseDown(e); }
    void mouseDrag(const MouseEvent& e) override {
        if (onDrag && !started_ && e.getDistanceFromDragStart() > 5) { started_ = true; onDrag(*this); }
        else Button::mouseDrag(e);
    }
    void mouseUp(const MouseEvent& e) override {
        if (started_) setState(Button::buttonNormal);
        else Button::mouseUp(e);
    }
private:
    bool started_ = false;
};

class TransferButton final : public TextButton {
public:
    std::function<void(Component&)> onDrag;
    std::function<void(Component&)> onContext;
    void mouseDown(const MouseEvent& e) override {
        started_ = false;
        if (e.mods.isPopupMenu() && onContext) { started_ = true; onContext(*this); }
        else TextButton::mouseDown(e);
    }
    void mouseDrag(const MouseEvent& e) override {
        if (onDrag && !started_ && e.getDistanceFromDragStart() > 5) { started_ = true; onDrag(*this); }
        else TextButton::mouseDrag(e);
    }
    void mouseUp(const MouseEvent& e) override {
        if (started_) setState(Button::buttonNormal);
        else TextButton::mouseUp(e);
    }
private:
    bool started_ = false;
};

class Form final : public Component {
public:
    Form(String name, String apply, String cancel, int width = 392) : title_(std::move(name)), width_(width) {
        ok_.setButtonText(apply);
        no_.setButtonText(cancel);
        ok_.setColour(TextButton::buttonColourId, accent);
        ok_.setColour(TextButton::textColourOffId, accentInk);
        no_.onClick = [this] { close(); };
        ok_.onClick = [this] { if (!commit || commit()) close(); };
        addAndMakeVisible(ok_);
        addAndMakeVisible(no_);
        setWantsKeyboardFocus(true);
    }
    TextEditor& text(String label, String value, String placeholder = {}) {
        auto box = std::make_unique<TextEditor>();
        auto& ref = *box;
        ref.setFont(font(14));
        ref.setText(value, false);
        ref.setTextToShowWhenEmpty(placeholder, secondary);
        add(std::move(label), std::move(box));
        return ref;
    }
    ComboBox& choices(String label, StringArray items, int current) {
        auto box = std::make_unique<ComboBox>();
        auto& ref = *box;
        for (int i = 0; i < items.size(); ++i) box->addItem(items[i], i + 1);
        box->setSelectedId(current, dontSendNotification);
        add(std::move(label), std::move(box));
        return ref;
    }
    void message(String value) { message_ = std::move(value); resizeToFit(); }
    std::function<bool()> commit;
    void paint(Graphics& g) override {
        g.fillAll(panel);
        g.setColour(ink);
        g.setFont(font(20, true));
        g.drawText(title_, 14, 8, getWidth() - 28, 29, Justification::centredLeft);
        g.setColour(secondary);
        g.setFont(font(12));
        if (message_.isNotEmpty())
            g.drawFittedText(message_, Rectangle<int>(14, 39 + 36 * int(fields_.size()), getWidth() - 28, 37),
                Justification::centredLeft, 2);
    }
    void resized() override {
        auto space = getLocalBounds().reduced(14, 10);
        space.removeFromTop(30);
        for (auto& f : fields_) {
            auto line = space.removeFromTop(36).reduced(0, 3);
            f.label->setBounds(line.removeFromLeft(135));
            f.control->setBounds(line);
        }
        auto buttons = space.removeFromBottom(31);
        ok_.setBounds(buttons.removeFromLeft(128));
        buttons.removeFromLeft(7);
        no_.setBounds(buttons.removeFromLeft(98));
    }
    bool keyPressed(const KeyPress& key) override {
        if (key == KeyPress::escapeKey) { close(); return true; }
        return false;
    }
    void resizeToFit() { setSize(width_, 86 + 36 * int(fields_.size()) + (message_.isNotEmpty() ? 36 : 0)); }
private:
    struct Field { std::unique_ptr<Label> label; std::unique_ptr<Component> control; };
    std::vector<Field> fields_;
    TextButton ok_, no_;
    String title_, message_;
    int width_;
    void close() { if (auto* parent = findParentComponentOfClass<CallOutBox>()) parent->dismiss(); }
    void add(String label, std::unique_ptr<Component> control) {
        auto caption = std::make_unique<Label>();
        caption->setFont(font(13));
        caption->setColour(Label::textColourId, secondary);
        caption->setText(label, dontSendNotification);
        control->setTitle(label);
        addAndMakeVisible(*caption);
        addAndMakeVisible(*control);
        fields_.push_back({std::move(caption), std::move(control)});
        resizeToFit();
    }
};

class KeyPicker final : public Component {
public:
    KeyPicker(bool useEnglish, int tonic, int mode) : english_(useEnglish), tonic_(tonic), mode_(mode) {
        setComponentID("key-picker");
        setWantsKeyboardFocus(true);
        for (size_t i = 0; i < notes_.size(); ++i) {
            addAndMakeVisible(notes_[i]);
            notes_[i].onClick = [this, i] { tonic_ = tonic_ == int(i) ? -1 : int(i); updateButtons(); };
        }
        for (size_t i = 0; i < modes_.size(); ++i) {
            addAndMakeVisible(modes_[i]);
            modes_[i].onClick = [this, i] { mode_ = int(i) - 1; updateButtons(); };
        }
        for (auto* button : {&notation_, &clear_, &apply_}) addAndMakeVisible(*button);
        notation_.onClick = [this] { flats_ = !flats_; updateButtons(); };
        clear_.setButtonText(t("Сбросить", "Clear"));
        clear_.onClick = [this] { tonic_ = mode_ = -1; apply(); };
        apply_.setButtonText(t("Применить", "Apply"));
        apply_.setColour(TextButton::buttonColourId, accent);
        apply_.setColour(TextButton::textColourOffId, accentInk);
        apply_.onClick = [this] { apply(); };
        setSize(376, 228);
        updateButtons();
    }

    std::function<void(int, int)> commit;

    void paint(Graphics& g) override {
        g.fillAll(panel);
        g.setColour(ink);
        g.setFont(font(18, true));
        g.drawText(t("Тональность", "Key"), getLocalBounds().reduced(16, 8).removeFromTop(32), Justification::centredLeft);
    }
    void resized() override {
        auto bounds = getLocalBounds().reduced(16, 8);
        notation_.setBounds(bounds.removeFromTop(32).removeFromRight(76));
        bounds.removeFromTop(8);
        const auto keyWidth = bounds.getWidth() / 7;
        const auto accidentals = bounds.removeFromTop(32);
        const auto naturals = bounds.removeFromTop(32);
        constexpr int whiteNotes[]{0, 2, 4, 5, 7, 9, 11};
        constexpr int blackNotes[]{1, 3, 6, 8, 10};
        constexpr int blackPositions[]{0, 1, 3, 4, 5};
        for (int i = 0; i < 7; ++i)
            notes_[whiteNotes[i]].setBounds(naturals.withX(naturals.getX() + i * keyWidth).withWidth(keyWidth).reduced(2));
        for (int i = 0; i < 5; ++i)
            notes_[blackNotes[i]].setBounds(accidentals.withX(accidentals.getX() + blackPositions[i] * keyWidth + keyWidth / 2)
                .withWidth(keyWidth).reduced(2));
        bounds.removeFromTop(8);
        auto modes = bounds.removeFromTop(32);
        const auto modeWidth = modes.getWidth() / 3;
        for (auto& mode : modes_) mode.setBounds(modes.removeFromLeft(modeWidth).reduced(2, 0));
        auto actions = bounds.removeFromBottom(32);
        clear_.setBounds(actions.removeFromLeft(100));
        apply_.setBounds(actions.removeFromRight(112));
    }

    bool keyPressed(const KeyPress& key) override {
        if (key == KeyPress::escapeKey) { close(); return true; }
        return false;
    }

private:
    String t(const char* ru, const char* en) const { return String::fromUTF8(english_ ? en : ru); }
    void close() { if (auto* parent = findParentComponentOfClass<CallOutBox>()) parent->dismiss(); }
    void apply() { if (commit) commit(tonic_, mode_); close(); }
    void updateButtons() {
        constexpr const char* sharp[]{"C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"};
        constexpr const char* flat[]{"C", "D♭", "D", "E♭", "E", "F", "G♭", "G", "A♭", "A", "B♭", "B"};
        for (size_t i = 0; i < notes_.size(); ++i) {
            notes_[i].setButtonText(String::fromUTF8(flats_ ? flat[i] : sharp[i]));
            select(notes_[i], tonic_ == int(i));
        }
        const std::array<String, 3> labels{t("Любой лад", "Either mode"), t("Мажор", "Major"), t("Минор", "Minor")};
        for (size_t i = 0; i < modes_.size(); ++i) {
            modes_[i].setButtonText(labels[i]);
            select(modes_[i], mode_ == int(i) - 1);
        }
        notation_.setButtonText(flats_ ? t("Бемоли ♭", "Flats ♭") : t("Диезы ♯", "Sharps ♯"));
    }
    static void select(TextButton& button, bool active) {
        button.setColour(TextButton::buttonColourId, active ? selected : quiet);
        button.setColour(TextButton::textColourOffId, active ? accent : ink);
    }
    std::array<TextButton, 12> notes_;
    std::array<TextButton, 3> modes_;
    TextButton notation_, clear_, apply_;
    bool english_, flats_ = false;
    int tonic_, mode_;
};

class InstrumentGrid final : public Component {
public:
    InstrumentGrid() {
        for (auto& card : cards_) {
            for (const auto& choice : card.choices) {
                auto button = std::make_unique<TextButton>(choice.name);
                button->setComponentID("instrument-choice");
                button->onClick = [this, choice] { if (choose) choose(choice.instrument, choice.role); };
                addAndMakeVisible(*button);
                card.buttons.push_back(std::move(button));
            }
        }
    }

    std::function<void(const String&, const String&)> choose;
    static constexpr int gridHeight = 370;

    void paint(Graphics& g) override {
        const auto accents = std::array{accentWave, Colour(0xffa4c8b3), Colour(0xffd0ae96), Colour(0xffa2bbdd)};
        for (size_t i = 0; i < cards_.size(); ++i) {
            const auto card = cardBounds(i);
            g.setColour(elevated);
            g.fillRoundedRectangle(card.toFloat(), 10.f);
            g.setColour(border);
            g.drawRoundedRectangle(card.toFloat().reduced(.5f), 10.f, 1.f);
            g.setColour(accents[i]);
            g.fillRoundedRectangle(float(card.getX() + 16), float(card.getY() + 17), 3.f, 21.f, 1.5f);
            g.setFont(font(18, true));
            g.setColour(ink);
            g.drawText(cards_[i].title, card.reduced(29, 0).withY(card.getY() + 10).withHeight(34),
                Justification::centredLeft);
        }
    }
    void resized() override {
        for (size_t i = 0; i < cards_.size(); ++i) {
            auto area = cardBounds(i).reduced(16, 0).withTrimmedTop(54);
            for (size_t j = 0; j < cards_[i].buttons.size(); ++j) {
                const auto width = (area.getWidth() - 8) / 2;
                cards_[i].buttons[j]->setBounds(area.getX() + int(j % 2) * (width + 8),
                    area.getY() + int(j / 2) * 29, width, 25);
            }
        }
    }

private:
    struct Choice { const char* name; const char* instrument; const char* role = ""; };
    struct Card {
        const char* title;
        std::vector<Choice> choices;
        std::vector<std::unique_ptr<TextButton>> buttons;
    };
    std::array<Card, 4> cards_{{
        {"Drums", {{"All Drums", "drums"}, {"Kick", "drums", "kick"}, {"Snare", "drums", "snare"},
            {"Clap", "drums", "clap"}, {"Hi-Hat", "drums", "hat"}, {"Drum Loops", "drums", "groove"},
            {"Percussion", "percussion"}}, {}},
        {"Melodic", {{"Guitars", "guitars"}, {"Keys", "keys"}, {"Strings", "strings"}, {"Mallets", "mallets"}}, {}},
        {"Synths & Bass", {{"Synths", "synths"}, {"Bass", "bass"}}, {}},
        {"Vocals & Effects", {{"Vocals", "vocals"}, {"Textures", "texture"}, {"FX", "fx"}}, {}}
    }};
    Rectangle<int> cardBounds(size_t index) const {
        constexpr int gap = 12;
        const auto width = (getWidth() - gap) / 2;
        return {int(index % 2) * (width + gap), int(index / 2) * (178 + gap), width, 178};
    }
};
}

class Editor::Impl final : private ListBoxModel, private Timer {
public:
    Impl(Editor& editor, Processor& processor) : owner(editor), audio(processor), list("Samples", this),
        playButton("Preview control", IconButton::play), appMenu("More", IconButton::menu) {
        owner.setLookAndFeel(&theme);
        owner.setWantsKeyboardFocus(true);
        for (auto* button : {&track, &library, &saved, &captureButton,
                           &import, &clearSimilar, &sort, &connection, &instrumentFilter, &typeFilter,
                           &bpmFilter, &keyFilter, &sourceFilter, &resetFilters, &instrumentClear, &emptyAction})
            owner.addAndMakeVisible(*button);
        owner.addAndMakeVisible(fittedCopy);
        for (auto* c : {static_cast<Component*>(&search), static_cast<Component*>(&list), static_cast<Component*>(&playButton),
                        static_cast<Component*>(&volume), static_cast<Component*>(&status),
                        static_cast<Component*>(&appMenu)})
            owner.addAndMakeVisible(*c);
        instrumentViewport.setViewedComponent(&instrumentGrid, false);
        instrumentViewport.setScrollBarsShown(true, false);
        owner.addChildComponent(instrumentViewport);
        instrumentGrid.choose = [this](const String& instrument, const String& role) { setInstrument(instrument, role); };
        emptyAction.toFront(false);
        for (auto* button : {&track, &library, &saved}) button->setComponentID("view-tab");
        for (auto* button : {&instrumentFilter, &typeFilter, &bpmFilter, &keyFilter, &sourceFilter})
            button->setComponentID("filter-chip");
        fittedCopy.setComponentID("transfer");
        connection.setComponentID("connection");
        captureButton.setComponentID("project-analysis");
        search.setComponentID("sample-search");
        list.setComponentID("sample-list");
        playButton.setComponentID("sample-preview");
        emptyAction.setComponentID("empty-action");
        const auto focusOrder = std::array<Component*, 21>{&track, &library, &saved, &import, &appMenu,
            &search, &captureButton, &instrumentFilter, &instrumentClear, &typeFilter, &bpmFilter, &keyFilter, &sourceFilter,
            &resetFilters, &sort, &clearSimilar, &list, &emptyAction, &playButton, &fittedCopy, &volume};
        for (size_t i = 0; i < focusOrder.size(); ++i) focusOrder[i]->setExplicitFocusOrder(static_cast<int>(i + 1));
        connection.setExplicitFocusOrder(static_cast<int>(focusOrder.size() + 1));
        for (size_t i = 0; i < drumPads.size(); ++i) {
            auto& pad = drumPads[i];
            pad.setName("Pad " + String(i + 1));
            owner.addChildComponent(pad);
            pad.onClick = [this, i] { hitPad(i); };
            pad.onDrag = [this, i](Component& source) { transfer(static_cast<int>(i), source, true, true); };
            pad.onContext = [this, i](Component& source) { showPadMenu(i, source); };
        }
        captureButton.setColour(TextButton::buttonColourId, accent);
        captureButton.setColour(TextButton::textColourOffId, accentInk);
        track.onClick = [this] { setTab(false); };
        library.onClick = [this] { setTab(true); };
        saved.onClick = [this] { setTab(true, true); };
        appMenu.onClick = [this] { showAppMenu(); };
        captureButton.onClick = [this] {
            const auto s = audio.captureStatus();
            if (isCapturing(s)) audio.cancelCapture();
            else startSoundSearch();
            timerCallback();
        };
        connection.onClick = [this] { showConnections(); };
        sort.onClick = [this] { showSorting(); };
        instrumentFilter.onClick = [this] { showInstruments(); };
        instrumentClear.onClick = [this] { setInstrument({}, {}); };
        typeFilter.onClick = [this] { showTypes(); };
        bpmFilter.onClick = [this] { showTempos(); };
        keyFilter.onClick = [this] { showFilterKeys(); };
        sourceFilter.onClick = [this] { showSources(); };
        resetFilters.onClick = [this] { clearFilters(); };
        emptyAction.onClick = [this] { resolveEmpty(); };
        import.onClick = [this] { showImport(); };
        clearSimilar.onClick = [this] { similar.reset(); complement.reset(); updateLabels(); refresh(); };
        status.setInterceptsMouseClicks(false, false);
        status.setFont(font(13));
        status.setColour(Label::textColourId, secondary);
        search.setFont(font(14));
        search.setIndents(39, 0);
        search.setColour(TextEditor::backgroundColourId, Colours::transparentBlack);
        search.setJustification(Justification::centredLeft);
        search.setSelectAllWhenFocused(true);
        search.onTextChange = [this] {
            if (search.getText().isNotEmpty()) {
                if (padsTab) setTab(true, filters.favorites);
                else if (instrumentBrowse) closeInstrumentBrowse();
            }
            searchWhen = Time::getMillisecondCounterHiRes() + 185;
        };
        search.onEscapeKey = [this] {
            if (!keys(KeyPress(KeyPress::escapeKey)) && search.getText().isNotEmpty()) search.clear();
        };
        search.onReturnKey = [this] { searchWhen = 0; refresh(); if (list.isShowing()) list.grabKeyboardFocus(); };
        list.setRowHeight(48);
        list.setOutlineThickness(0);
        list.setMultipleSelectionEnabled(false);
        playButton.onClick = [this] {
            const auto p = audio.playback();
            if (p.active || p.busy) audio.stop();
            else auditionSelection();
        };
        volume.setRange(0, 1, .01);
        volume.setSliderStyle(Slider::LinearHorizontal);
        volume.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
        volume.onValueChange = [this] { audio.setVolume(static_cast<float>(volume.getValue())); };
        fittedCopy.onClick = [this] { copyModified(); };
        fittedCopy.onDrag = [this](Component& source) {
            if (const auto* sample = playerSample()) transferSample(*sample, source, true, false);
        };
        updateLabels();
        refresh();
        startTimer(115);
    }
    ~Impl() override {
        stopTimer();
        list.setModel(nullptr);
        queries.removeAllJobs(true, -1);
        online.removeAllJobs(true, -1);
        owner.setLookAndFeel(nullptr);
    }

    void layout() {
        auto area = owner.getLocalBounds();
        player = area.removeFromBottom(58);
        masthead = area.removeFromTop(54);
        searchDock = area.removeFromTop(60);
        filterBand = area.removeFromTop(padsTab ? 0 : 42);
        results = area.reduced(24, 0);
        auto top = masthead.reduced(24, 0);
        appMenu.setBounds(top.removeFromRight(32).reduced(0, 11));
        top.removeFromRight(8);
        import.setBounds(top.removeFromRight(112).reduced(0, 11));
        top.removeFromLeft(184);
        for (const auto& pair : {std::pair{&track, 88}, {&library, 104}, {&saved, 96}}) {
            pair.first->setBounds(top.removeFromLeft(pair.second).withTrimmedTop(8).withTrimmedBottom(1));
            top.removeFromLeft(4);
        }

        auto searchLine = searchDock.reduced(24, 10).withTrimmedTop(4);
        projectReadout = {};
        if (captureButton.isVisible()) {
            captureButton.setBounds(searchLine.removeFromRight(176));
            searchLine.removeFromRight(8);
            if (projectSummary.isNotEmpty())
                projectReadout = searchLine.removeFromRight(192).reduced(8, 0);
        }
        search.setBounds(searchLine);

        auto filterLine = filterBand.reduced(24, 5);
        for (const auto& pair : {std::pair{&instrumentFilter, 132}, {&typeFilter, 112}, {&bpmFilter, 100},
            {&keyFilter, 114}, {&sourceFilter, 128}}) {
            pair.first->setBounds(filterLine.removeFromLeft(pair.second));
            filterLine.removeFromLeft(8);
        }
        resetFilters.setBounds(filterLine.removeFromLeft(104));
        instrumentClear.setBounds(filterBand.reduced(24, 5).withTrimmedLeft(140).withWidth(150));

        auto body = results;
        resultTitle = body.removeFromTop(48);
        sort.setBounds(resultTitle.withX(resultTitle.getRight() - 112).withWidth(112).reduced(0, 8));
        sort.setVisible(!padsTab && !instrumentBrowse && !similar && !complement);
        status.setBounds(resultTitle.withTrimmedLeft(298).withTrimmedRight(padsTab ? 0 : 174));
        tableHeader = body.removeFromTop(28);
        list.setBounds(body);
        instrumentViewport.setBounds(body.withTop(resultTitle.getBottom()).withTrimmedBottom(8));
        instrumentGrid.setSize(instrumentViewport.getWidth() -
            (instrumentViewport.getHeight() < InstrumentGrid::gridHeight ? instrumentViewport.getScrollBarThickness() : 0),
            InstrumentGrid::gridHeight);
        const auto emptyArea = list.getBounds().withTrimmedTop(24).withHeight(112);
        emptyTitle = emptyArea.withHeight(32);
        emptyMessage = emptyArea.withTrimmedTop(32).withHeight(40);
        emptyAction.setBounds(emptyArea.withTrimmedTop(76).withSizeKeepingCentre(184, 32));
        padHelp = tableHeader.withY(resultTitle.getBottom()).withHeight(40);
        auto board = list.getBounds().withBottom(results.getBottom() - 36);
        const auto padWidth = (board.getWidth() - 8) / 2;
        const auto padHeight = std::min(68, (board.getHeight() - 24) / 4);
        for (size_t i = 0; i < drumPads.size(); ++i)
            drumPads[i].setBounds(board.getX() + (padWidth + 8) * (i % 2), board.getY() + (padHeight + 8) * (i / 2), padWidth, padHeight);
        clearSimilar.setBounds(resultTitle.withX(resultTitle.getRight() - 112).withWidth(112).reduced(0, 8));

        auto controls = player.reduced(24, 10);
        playButton.setBounds(controls.removeFromLeft(38));
        connection.setBounds(controls.removeFromRight(94).reduced(0, 3));
        controls.removeFromRight(12);
        volume.setBounds(controls.removeFromRight(74));
        volumeLabel = controls.removeFromRight(36);
        controls.removeFromRight(14);
        fittedCopy.setBounds(controls.removeFromRight(118).reduced(0, 3));
        playerFit = controls.removeFromRight(164).reduced(12, 0);
        playerText = controls.withTrimmedLeft(12).withTrimmedRight(12);
    }

    void paint(Graphics& g) {
        g.fillAll(background);
        g.setColour(panel);
        g.fillRect(masthead);
        g.fillRect(player);
        g.setColour(border);
        g.fillRect(masthead.withTop(masthead.getBottom() - 1));
        g.fillRect(player.withHeight(1));
        if (lastPlay.active) {
            g.setColour(accentWave);
            g.fillRect(player.withHeight(2).withWidth(roundToInt(player.getWidth() * audio.previewProgress())));
        }
        g.setColour(quiet);
        g.fillRoundedRectangle(search.getBounds().toFloat(), 8.f);
        const auto sx = search.getX() + 16.f;
        const auto sy = search.getBounds().getCentreY() - 5.f;
        g.setColour(secondary);
        g.drawEllipse(sx, sy, 9.f, 9.f, 1.3f);
        g.drawLine(sx + 7.7f, sy + 7.5f, sx + 12.f, sy + 12.f, 1.3f);
        if (!projectReadout.isEmpty()) {
            g.setColour(accent);
            g.setFont(font(13, true));
            g.drawFittedText(projectSummary, projectReadout, Justification::centredRight, 1);
        }
        g.setColour(selected);
        g.fillRoundedRectangle(24.f, 11.f, 32.f, 32.f, 8.f);
        g.setColour(accent);
        constexpr int logoBars[]{7, 15, 21, 12};
        for (int i = 0; i < 4; ++i)
            g.fillRoundedRectangle(31.f + i * 5.f, 27.f - logoBars[i] * .5f, 2.f, float(logoBars[i]), 1.f);
        g.setColour(ink);
        g.setFont(font(22, true));
        g.drawText("Loop Meridian", 64, 7, 136, 40, Justification::centredLeft);
        const auto title = instrumentBrowse ? t("Инструменты", "Instruments") : padsTab ? t("Пэды", "Drum pads") :
            similar ? t("Похожие звуки", "Similar sounds") :
            complement ? t("В пару к сэмплу", "Complementary sounds") :
            libraryTab ? (filters.favorites ? t("Избранное", "Favorites") : filters.source == "Created" ?
                t("Созданные", "Created") : t("Библиотека сэмплов", "Sample library")) :
            contextKnown ? t("Подборка к проекту", "Project matches") : t("Каталог сэмплов", "Sample catalog");
        g.setColour(ink);
        g.setFont(font(22, true));
        auto heading = resultTitle.withWidth(290);
        g.drawFittedText(title, heading, Justification::centredLeft, 1);
        g.setColour(muted);
        g.setFont(mono(12));
        if (sort.isVisible())
            g.drawText(String(rows.size()), resultTitle.withRight(sort.getX() - 12).removeFromRight(54), Justification::centredRight);
        g.setColour(secondary); g.setFont(font(12));
        if (padsTab) {
            g.drawFittedText(t("Назначьте одиночный звук через меню ⋯ в библиотеке. Клик по пэду запускает звук.",
                "Assign a one-shot from its library menu. Click a pad to play it."), padHelp, Justification::centredLeft, 2);
        } else if (!instrumentBrowse) {
            g.setColour(border);
            g.fillRect(tableHeader.withTop(tableHeader.getBottom() - 1));
            g.setColour(secondary);
            auto cols = rowColumns(tableHeader.withWidth(list.getVisibleContentWidth()));
            g.drawText(t("Сэмпл", "Sample"), cols.name, Justification::centredLeft);
            if (cols.wave.getWidth() >= 68)
                g.drawText(t("Волна", "Waveform"), cols.wave, Justification::centredLeft);
            g.drawText(t("Длина", "Length"), cols.duration, Justification::centredLeft);
            g.drawText(t("Тон", "Key"), cols.key, Justification::centredLeft);
            g.drawText("BPM", cols.tempo, Justification::centredLeft);
        }

        const auto* row = currentRow();
        const auto showPlayback = (lastPlay.active || lastPlay.busy) && lastPlay.name.isNotEmpty();
        const auto name = showPlayback ? lastPlay.name : row ? row->sample.name : String{};
        g.setColour(ink);
        g.setFont(font(14.f, true));
        g.drawFittedText(name, playerText, Justification::centredLeft, 1);
        if (const auto* sample = playerSample(); sample && !padsTab) {
            const auto fit = showPlayback ? lastPlay.fit : audio.previewFit(*sample);
            StringArray adjustments;
            if (fit.tempoApplied) adjustments.add(bpmText(fit.targetBpm));
            if (fit.keyApplied) adjustments.add(String(fit.semitones > 0 ? "+" : "") + String(fit.semitones) + t(" полут.", " st"));
            g.setColour(secondary);
            g.setFont(font(12));
            g.drawFittedText(adjustments.joinIntoString(separator), playerFit, Justification::centredRight, 1);
        }
        g.setColour(secondary);
        g.setFont(mono(11));
        g.drawText(String(roundToInt(volume.getValue() * 100)) + "%", volumeLabel, Justification::centredRight);
    }

    bool keys(const KeyPress& key) {
        const auto* focus = Component::getCurrentlyFocusedComponent();
        const auto c = key.getTextCharacter();
        if (key.getModifiers().isCtrlDown() && (key.getKeyCode() == 'F' || key.getKeyCode() == 'f')) {
            search.grabKeyboardFocus();
            return true;
        }
        if (padsTab && c >= '1' && c <= '8' && (focus == &owner || std::any_of(drumPads.begin(), drumPads.end(),
            [focus](const auto& pad) { return focus == &pad; }))) {
            hitPad(static_cast<size_t>(c - '1'));
            return true;
        }
        if (key == KeyPress::escapeKey) {
            if (instrumentBrowse) { closeInstrumentBrowse(); instrumentFilter.grabKeyboardFocus(); return true; }
            const auto p = audio.playback();
            if (isCapturing(audio.captureStatus())) { audio.cancelCapture(); return true; }
            if (p.active || p.busy) { audio.stop(); return true; }
        }
        return false;
    }

private:
    struct Columns { Rectangle<int> name, wave, duration, key, tempo; };
    static Columns rowColumns(Rectangle<int> line) {
        line.removeFromLeft(44);
        line.removeFromRight(112);
        const auto tempo = line.removeFromRight(56);
        const auto key = line.removeFromRight(72);
        const auto duration = line.removeFromRight(68);
        const auto wave = line.removeFromRight(line.getWidth() * 42 / 100).withTrimmedRight(16);
        return {line.withTrimmedRight(12), wave, duration, key, tempo};
    }

    class Row final : public Component {
    public:
        explicit Row(Impl& parent) : ui(parent), listen("Play", IconButton::play), like("Favorite", IconButton::heart),
            drag("WAV", IconButton::drag), more("Menu", IconButton::menu) {
            setMouseCursor(MouseCursor::DraggingHandCursor);
            for (auto* c : {&listen, &like, &drag, &more}) addAndMakeVisible(*c);
            for (auto* c : {&listen, &like, &more}) c->setMouseCursor(MouseCursor::NormalCursor);
            like.setComponentID("row-favorite");
            drag.setComponentID("transfer-fitted");
            listen.onClick = [this] { ui.preview(index); };
            like.onClick = [this] { if (const auto* row = ui.at(index)) ui.toggleFavorite(row->sample); };
            drag.onClick = [this] { ui.transfer(index, drag, false, false); };
            drag.onDrag = [this](Component& source) { ui.transfer(index, source, true, false); };
            more.onClick = [this] { ui.sampleMenu(index, more); };
            drag.setMouseCursor(MouseCursor::DraggingHandCursor);
        }
        void assign(int row, bool active) {
            index = row;
            chosen = active;
            if (const auto* m = ui.at(index)) {
                const bool audible = (ui.lastPlay.active || ui.lastPlay.busy) && ui.lastPlay.hash == m->sample.hash;
                listen.icon = audible ? IconButton::stop : IconButton::play;
                listen.highlighted = audible;
                listen.setTitle(audible ? ui.t("Остановить", "Stop") : ui.t("Прослушать", "Play"));
                listen.setTooltip(listen.getTitle());
                like.highlighted = ui.isFavorite(m->sample);
                like.setToggleState(like.highlighted, dontSendNotification);
                like.setTitle(like.highlighted ? ui.t("Убрать из избранного", "Remove from favorites") :
                    ui.t("Добавить в избранное", "Add to favorites"));
                like.setTooltip(like.getTitle());
                drag.setTitle(ui.t("Перетащить сэмпл в FL Studio", "Drag sample to FL Studio"));
                drag.setTooltip(ui.t("Перетащите обработанный WAV в Playlist. Клик открывает файл.",
                    "Drag the fitted WAV into the Playlist. Click to reveal the file."));
                more.setTitle(ui.t("Меню сэмпла", "Sample menu"));
                more.setTooltip(more.getTitle());
                listen.setEnabled(!m->sample.missing);
                drag.setEnabled(!m->sample.missing);
                setTitle(m->sample.name);
                instrument = ui.instrumentIds.indexOf(m->sample.category);
                if (instrument < 0 && m->sample.source == "Imported")
                    for (int i = 0; i < ui.instrumentIds.size(); ++i)
                        if (matchesInstrument(m->sample, ui.instrumentIds[i])) { instrument = i; break; }
            }
            repaint();
            listen.repaint();
            like.repaint();
        }
        void paint(Graphics& g) override {
            const auto* match = ui.at(index);
            if (!match) return;
            const auto& s = match->sample;
            g.fillAll(chosen ? selected : isMouseOver(true) ? quiet : panel);
            if (chosen) { g.setColour(accentWave); g.fillRect(0, 0, 2, getHeight()); }
            g.setColour(border.withAlpha(.72f));
            g.fillRect(getLocalBounds().withTop(getHeight() - 1));
            auto cols = rowColumns(getLocalBounds());
            g.setColour(s.missing ? secondary : ink);
            g.setFont(font(15, true));
            g.drawFittedText(s.name, cols.name.withY(5).withHeight(20), Justification::centredLeft, 1);
            g.setColour(secondary);
            g.setFont(font(12));
            const auto role = drumRole(s);
            StringArray tags;
            if (role.isNotEmpty()) tags.add(ui.roleName(role));
            else if (instrument >= 0) tags.add(ui.instrumentNames[instrument]);
            tags.add(ui.kindName(s.kind));
            if (s.source.isNotEmpty()) tags.add(ui.sourceName(s.source));
            auto notes = tags.joinIntoString(separator);
            if (s.missing) notes = ui.t("Файл перемещён", "File moved");
            g.drawFittedText(notes, cols.name.withY(25).withHeight(16), Justification::centredLeft, 1);
            const auto wave = cols.wave.reduced(0, 12).toFloat();
            drawWave(g, wave, s, neutralWave);
            if (ui.lastPlay.active && ui.lastPlay.hash == s.hash) {
                const auto played = wave.withWidth(wave.getWidth() * ui.audio.previewProgress());
                Graphics::ScopedSaveState clip(g);
                if (g.reduceClipRegion(played.getSmallestIntegerContainer())) drawWave(g, wave, s, accentWave);
            }
            g.setFont(mono(12.f));
            g.setColour(secondary);
            g.drawText(uniformTime(s.duration), cols.duration, Justification::centredLeft);
            const auto tempo = s.features.bpm > 0 ? bpmText(s.features.bpm).upToFirstOccurrenceOf(" ", false, false) : String{};
            const auto tonal = tonalText(s);
            g.setColour(tonal.isEmpty() ? muted : ink);
            g.drawText(tonal.isNotEmpty() ? tonal : String::fromUTF8("—"), cols.key, Justification::centredLeft);
            g.setColour(tempo.isEmpty() ? muted : ink);
            g.drawText(tempo.isNotEmpty() ? tempo : String::fromUTF8("—"), cols.tempo, Justification::centredLeft);
        }
        void resized() override {
            auto area = getLocalBounds().reduced(8, 8);
            listen.setBounds(area.removeFromLeft(28));
            more.setBounds(area.removeFromRight(28));
            drag.setBounds(area.removeFromRight(32));
            like.setBounds(area.removeFromRight(32));
        }
        void mouseDown(const MouseEvent& event) override {
            dragging = false;
            dragHash.clear();
            if (event.mods.isLeftButtonDown()) {
                if (const auto* row = ui.at(index)) dragHash = row->sample.hash;
                ui.list.selectRow(index);
                ui.list.grabKeyboardFocus();
            }
        }
        void mouseDrag(const MouseEvent& event) override {
            if (dragging || dragHash.isEmpty() || event.getDistanceFromDragStart() < 5) return;
            const auto* row = ui.at(index);
            if (!row || row->sample.hash != dragHash) return;
            dragging = true;
            ui.transfer(index, *this, true, false);
        }
        void mouseEnter(const MouseEvent&) override { repaint(); }
        void mouseExit(const MouseEvent&) override { repaint(); }
    private:
        Impl& ui;
        IconButton listen, like, drag, more;
        int index = -1, instrument = -1;
        bool chosen = false, dragging = false;
        String dragHash;
    };

    Editor& owner;
    Processor& audio;
    Theme theme;
    ListBox list;
    InstrumentGrid instrumentGrid;
    Viewport instrumentViewport;
    TextButton track, library, saved, captureButton, import, clearSimilar, sort, connection, emptyAction;
    TextButton instrumentFilter, typeFilter, bpmFilter, keyFilter, sourceFilter, resetFilters, instrumentClear;
    const StringArray instrumentIds{"guitars", "keys", "strings", "bass", "drums", "percussion", "synths", "vocals", "mallets", "texture", "fx"};
    const StringArray instrumentNames{"Guitars", "Keys", "Strings", "Bass", "Drums", "Percussion", "Synths", "Vocals", "Mallets", "Textures", "FX"};
    const StringArray typeIds{"", "loop", "shot", "texture"};
    const StringArray typeNames{"Type", "Loops", "One-shots", "Textures"};
    const StringArray sourceIds{"", "Stargate", "Phazite Sounds", "Audio Tools", "VCSL", "Virtuosity Drums", "Imported", "Created"};
    TextEditor search;
    Label status;
    IconButton playButton, appMenu;
    TransferButton fittedCopy;
    std::array<TransferButton, drumPadCount> drumPads;
    Slider volume;
    Rectangle<int> masthead, searchDock, filterBand, results, tableHeader, player, playerText, playerFit, projectReadout, resultTitle, volumeLabel;
    Rectangle<int> padHelp, emptyTitle, emptyMessage;
    ThreadPool queries{1}, online{1};
    TooltipWindow hints{&owner, 550};
    std::unique_ptr<FileChooser> chooser;
    std::optional<Sample> similar;
    std::optional<Sample> complement, playingSample, pendingReveal, pendingCopy, pendingDrag;
    Component::SafePointer<Component> dragSource;
    std::vector<Match> rows;
    std::array<std::optional<Match>, drumPadCount> padRows;
    DrumKit requestedKit;
    uint64_t padQuery = 0;
    int currentPad = 0;
    Query filters;
    Query favoritesFilters, catalogFilters;
    String favoritesSearch, catalogSearch;
    struct PendingFavorite { bool value; uint64_t serial; };
    std::map<String, PendingFavorite> pendingFavorites;
    uint64_t favoriteSerial = 0;
    String selectedHash, transient;
    Playback lastPlay;
    CaptureState lastCapture = CaptureState::idle;
    double captureChangedAt = 0;
    int lastRevision = -1;
    int lastVariation = 0;
    uint64_t queryVersion = 0;
    bool queryBusy = false, queryPending = false, libraryTab = false;
    bool padsTab = false, instrumentBrowse = false, playingPad = false, fileSearch = false;
    int sortOrder = 1;
    double searchWhen = 0, nextRefresh = 0, transientUntil = 0, warmExportAt = 0, copiedUntil = 0;
    String contextFingerprint;
    String projectSummary;
    bool pendingRevealOriginal = false, pendingDragOriginal = false;
    bool english_ = false, contextKnown = false;
    String emptyHeading, emptyExplanation;

    String t(const char* ru, const char* en) const { return String::fromUTF8(english_ ? en : ru); }
    static bool isCapturing(CaptureState s) {
        return s == CaptureState::waiting || s == CaptureState::capturing || s == CaptureState::ready || s == CaptureState::analysing;
    }
    static void stateButton(TextButton& button, bool active) {
        button.setColour(TextButton::buttonColourId, active ? selected :
            button.getComponentID() == "view-tab" ? Colours::transparentBlack : quiet);
        button.setColour(TextButton::textColourOffId, active ? accent : secondary);
    }

    String roleName(const String& role) const {
        if (role == "kick") return "Kick";
        if (role == "snare") return "Snare";
        if (role == "clap") return "Clap";
        if (role == "hat") return "Hi-Hat";
        if (role == "perc") return "Percussion";
        if (role == "groove") return "Drum Loops";
        return "All Drums";
    }

    String kindName(const String& kind) const {
        return kind == "loop" ? t("Луп", "Loop") : kind == "texture" ? t("Текстура", "Texture") : t("Одиночный", "One-shot");
    }
    String sourceName(const String& source) const {
        return source == "Imported" ? t("Мои папки", "My folders") : source == "Created" ? t("Созданные", "Created") : source;
    }
    void updateLabels() {
        const auto prefs = audio.preferences();
        english_ = prefs.english;
        track.setButtonText(t("К проекту", "For project"));
        library.setButtonText(t("Библиотека", "Library"));
        saved.setButtonText(t("Избранное", "Favorites"));
        appMenu.setTitle(t("Меню приложения", "App menu"));
        appMenu.setTooltip(appMenu.getTitle());
        captureButton.setVisible(!libraryTab && !padsTab);
        sort.setButtonText(t("Сортировка", "Sort") + String::fromUTF8(" ▾"));
        import.setButtonText(t("+ Мои папки", "+ My folders"));
        clearSimilar.setButtonText(t("Сбросить", "Reset"));
        search.setTextToShowWhenEmpty(!padsTab && filters.favorites ? t("Поиск в избранном", "Search favorites") :
            t("Поиск сэмплов", "Search samples"), secondary);
        search.setTitle(t("Поиск сэмплов", "Search samples"));
        fittedCopy.setButtonText(t("Копировать", "Copy"));
        fittedCopy.setTooltip(t("Клик — скопировать с подгонкой. Перетащите, чтобы добавить в FL Studio.",
            "Click to copy with adjustments. Drag to add to FL Studio."));
        fittedCopy.setTitle(t("Копировать с подгонкой", "Copy fitted sample"));
        fittedCopy.setMouseCursor(MouseCursor::DraggingHandCursor);
        list.setTitle(t("Результаты поиска сэмплов", "Sample search results"));
        volume.setTitle(t("Громкость предпрослушивания", "Preview volume"));
        volume.setTooltip(volume.getTitle());
        volume.setValue(prefs.volume, dontSendNotification);
        stateButton(track, !padsTab && !libraryTab); stateButton(library, !padsTab && libraryTab && !filters.favorites);
        stateButton(saved, !padsTab && libraryTab && filters.favorites);
        updateFilters();
        list.setVisible(!padsTab && !instrumentBrowse);
        instrumentViewport.setVisible(instrumentBrowse);
        clearSimilar.setVisible(!instrumentBrowse && (similar.has_value() || complement.has_value()));
        updatePadLabels();
        updatePlayer();
        updateEmptyState();
        layout();
        list.updateContent();
        owner.repaint();
    }

    bool filtersActive() const {
        return filters.source.isNotEmpty() || filters.minBpm || filters.maxBpm ||
            filters.key.valid() || filters.minorOnly.has_value() || filters.instrument.isNotEmpty() || filters.kind.isNotEmpty();
    }
    void updateFilters() {
        const auto tempo = filters.minBpm > 0 && filters.maxBpm > 0 ? String(filters.minBpm, 1).trimCharactersAtEnd("0").trimCharactersAtEnd(".")
                + String::fromUTF8("–") + bpmText(filters.maxBpm) :
            filters.minBpm > 0 ? String::fromUTF8("≥ ") + bpmText(filters.minBpm) :
            filters.maxBpm > 0 ? String::fromUTF8("≤ ") + bpmText(filters.maxBpm) : "BPM";
        const auto key = filters.key.valid() ? pitchName(filters.key.root) +
            (filters.eitherMode ? String{} : filters.key.minor ? " min" : " maj") :
            filters.minorOnly ? (*filters.minorOnly ? t("Минор", "Minor") : t("Мажор", "Major")) : t("Тональность", "Key");
        instrumentFilter.setButtonText(instrumentBrowse ? t("К списку", "Back to samples") : filters.drumRole.isNotEmpty() ? roleName(filters.drumRole) :
            filters.instrument.isEmpty() ? t("Инструменты", "Instruments") : instrumentNames[jmax(0, instrumentIds.indexOf(filters.instrument))]);
        instrumentClear.setButtonText(t("Все инструменты", "All instruments"));
        instrumentClear.setVisible(instrumentBrowse && filters.instrument.isNotEmpty());
        typeFilter.setButtonText(filters.kind.isEmpty() ? t("Тип звука", "Sound type") : typeNames[jmax(0, typeIds.indexOf(filters.kind))]);
        bpmFilter.setButtonText(tempo);
        keyFilter.setButtonText(key);
        sourceFilter.setButtonText(filters.source.isEmpty() ? t("Источник", "Source") : sourceName(filters.source));
        stateButton(instrumentFilter, instrumentBrowse || filters.instrument.isNotEmpty());
        stateButton(typeFilter, filters.kind.isNotEmpty());
        stateButton(bpmFilter, filters.minBpm > 0 || filters.maxBpm > 0);
        stateButton(keyFilter, filters.key.valid() || filters.minorOnly.has_value());
        stateButton(sourceFilter, filters.source.isNotEmpty());
        instrumentFilter.setVisible(!padsTab);
        for (auto* button : {&typeFilter, &bpmFilter, &keyFilter, &sourceFilter})
            button->setVisible(!padsTab && !instrumentBrowse);
        resetFilters.setButtonText(t("Сбросить", "Reset"));
        resetFilters.setTooltip(t("Сбросить фильтры", "Clear filters"));
        resetFilters.setVisible(!padsTab && !instrumentBrowse && filtersActive());
    }
    void clearFilters() {
        const auto isFavorite = libraryTab && filters.favorites;
        filters = {};
        filters.favorites = isFavorite;
        updateLabels(); refresh();
    }
    void switchFavoriteFilters(bool favorites) {
        if (favorites == filters.favorites) return;
        if (favorites) {
            catalogFilters = filters;
            catalogSearch = search.getText();
            filters = favoritesFilters;
            search.setText(favoritesSearch, false);
        } else {
            favoritesFilters = filters;
            favoritesSearch = search.getText();
            filters = catalogFilters;
            search.setText(catalogSearch, false);
        }
        filters.favorites = favorites;
        searchWhen = 0;
        selectedHash.clear();
        rows.clear();
    }
    void setTab(bool isLibrary, bool favorites = false) {
        switchFavoriteFilters(favorites);
        instrumentBrowse = false;
        padsTab = false;
        libraryTab = isLibrary;
        if (!isLibrary && filters.source == "Created") filters.source.clear();
        similar.reset();
        complement.reset();
        updateLabels();
        refresh();
    }
    void showCreated() {
        switchFavoriteFilters(false);
        filters = {};
        filters.source = "Created";
        search.clear();
        setTab(true);
    }
    void startSoundSearch() {
        if (audio.desktopMode() && !audio.bridgeConnected()) { showBridgeHelp(captureButton); return; }
        fileSearch = false;
        setTab(false);
        if (search.getText().isNotEmpty()) search.clear();
        audio.startProjectAnalysis();
    }
    void updatePlayingFit() {
        const auto playback = audio.playback();
        if (!playingPad && playingSample && playingSample->hash == playback.hash && (playback.active || playback.busy) &&
            audio.previewFit(*playingSample) != playback.fit) audio.play(*playingSample);
        warmExportAt = Time::getMillisecondCounterHiRes() + 260;
    }

    void refresh() {
        if (padsTab) { refreshPads(); return; }
        if (queryBusy) { queryPending = true; return; }
        queryBusy = true;
        updateEmptyState();
        auto query = filters;
        query.text = search.getText();
        query.describe = true;
        auto p = audio.project();
        if (complement) {
            const auto& s = *complement;
            p = {s.features.bpm, 4, keyForFit(s), s.features, "sample"};
            query.excludeHash = s.hash;
        }
        const bool trackMode = !libraryTab || complement.has_value();
        const auto similarTo = similar;
        const auto order = sortOrder;
        const auto version = ++queryVersion;
        queries.addJob([safe = Component::SafePointer<Editor>(&owner), lib = &audio.library(), query, p, trackMode, similarTo, version, order] {
            auto samples = lib->search(query);
            std::vector<Match> result;
            if (similarTo) result = rank(std::move(samples), p, &*similarTo);
            else if (trackMode && (p.bpm > 0 || p.key.valid())) result = rank(std::move(samples), p);
            else {
                result.reserve(samples.size());
                for (auto& sample : samples) result.push_back({std::move(sample)});
            }
            if (order != 1) std::stable_sort(result.begin(), result.end(), [order](const auto& a, const auto& b) {
                if (order == 3 && a.sample.features.bpm != b.sample.features.bpm)
                    return a.sample.features.bpm > 0 && (b.sample.features.bpm <= 0 || a.sample.features.bpm < b.sample.features.bpm);
                if (order == 4 && a.sample.duration != b.sample.duration) return a.sample.duration < b.sample.duration;
                return a.sample.name.compareNatural(b.sample.name) < 0;
            });
            MessageManager::callAsync([safe, result = std::move(result), version]() mutable {
                if (safe && safe->ui_) safe->ui_->accept(std::move(result), version);
            });
        });
    }
    void accept(std::vector<Match> result, uint64_t version) {
        if (version != queryVersion) return;
        queryBusy = false;
        if (padsTab) { queryPending = false; return; }
        if (queryPending) { queryPending = false; refresh(); return; }
        rows = std::move(result);
        auto found = std::find_if(rows.begin(), rows.end(), [&](const auto& m) { return m.sample.hash == selectedHash; });
        int index = found == rows.end() ? (rows.empty() ? -1 : 0) : static_cast<int>(found - rows.begin());
        list.updateContent();
        if (index >= 0) {
            if (list.getSelectedRow() != index) list.selectRow(index);
            else selectedRowsChanged(index);
        }
        if (index < 0 && list.getSelectedRow() >= 0) list.deselectAllRows();
        updatePlayer();
        updateEmptyState();
        list.repaint();
        owner.repaint();
    }

    const Match* at(int index) const { return index >= 0 && size_t(index) < rows.size() ? &rows[index] : nullptr; }
    int selectedIndex() const { return padsTab ? currentPad : list.getSelectedRow(); }
    const Match* matchAt(int index) const {
        if (!padsTab) return at(index);
        if (index < 0 || static_cast<size_t>(index) >= padRows.size()) return nullptr;
        const auto& row = padRows[static_cast<size_t>(index)];
        return row ? &*row : nullptr;
    }
    const Match* currentRow() const { return matchAt(selectedIndex()); }
    int getNumRows() override { return static_cast<int>(rows.size()); }
    void paintListBoxItem(int, Graphics&, int, int, bool) override {}
    Component* refreshComponentForRow(int row, bool active, Component* stale) override {
        auto* item = static_cast<Row*>(stale);
        if (!item) item = new Row(*this);
        item->assign(row, active);
        return item;
    }
    void selectedRowsChanged(int row) override {
        if (const auto* item = at(row)) {
            if (selectedHash != item->sample.hash) {
                warmExportAt = Time::getMillisecondCounterHiRes() + 280;
            }
            selectedHash = item->sample.hash;
        }
        updatePlayer();
    }
    const Sample* playerSample() const {
        if ((lastPlay.active || lastPlay.busy) && playingSample && lastPlay.hash == playingSample->hash)
            return &*playingSample;
        const auto* row = currentRow();
        return row ? &row->sample : nullptr;
    }
    void updatePlayer() {
        const auto* sample = playerSample();
        const auto available = sample && !sample->missing;
        const auto previewing = lastPlay.active || lastPlay.busy;
        fittedCopy.setEnabled(available && !padsTab && !(previewing && playingPad));
        playButton.setEnabled(previewing || available);
        playButton.icon = previewing ? IconButton::stop : IconButton::play;
        playButton.setTitle(previewing ? t("Остановить", "Stop") : t("Прослушать", "Play"));
        playButton.setTooltip(playButton.getTitle());
        playButton.highlighted = lastPlay.active;
        playButton.repaint();
        owner.repaint(player);
    }
    bool isFavorite(const Sample& sample) const {
        const auto pending = pendingFavorites.find(sample.hash);
        return pending == pendingFavorites.end() ? sample.favorite : pending->second.value;
    }
    void toggleFavorite(const Sample& sample) {
        const auto hash = sample.hash;
        const auto value = !isFavorite(sample);
        const auto serial = ++favoriteSerial;
        pendingFavorites[hash] = {value, serial};
        list.updateContent();
        audio.library().setFavorite(hash, value, [safe = Component::SafePointer<Editor>(&owner), hash, serial, value](bool saved) {
            if (!safe || !safe->ui_) return;
            auto& ui = *safe->ui_;
            const auto pending = ui.pendingFavorites.find(hash);
            if (pending == ui.pendingFavorites.end() || pending->second.serial != serial) return;
            ui.pendingFavorites.erase(pending);
            if (saved) {
                for (auto& row : ui.rows) if (row.sample.hash == hash) row.sample.favorite = value;
                for (auto& row : ui.padRows) if (row && row->sample.hash == hash) row->sample.favorite = value;
            } else ui.flash(ui.t("Не удалось обновить избранное", "Could not update favorites"));
            ui.list.updateContent();
            ui.refresh();
        });
    }
    void returnKeyPressed(int row) override { preview(row); }
    void updateEmptyState() {
        if (padsTab || instrumentBrowse || !rows.empty()) { emptyAction.setVisible(false); return; }
        const auto scanning = audio.library().scanStatus();
        const auto searching = search.getText().isNotEmpty() || filtersActive() || similar || complement;
        const auto loading = queryBusy || scanning.running;
        if (loading) {
            emptyHeading = t("Ищем сэмплы…", "Finding samples…");
            emptyExplanation.clear();
        } else if (searching) {
            emptyHeading = t("Совпадений нет", "No matches");
            emptyExplanation = t("Попробуйте другое слово или снимите фильтры", "Try another search or clear the filters");
            emptyAction.setButtonText(t("Сбросить поиск", "Clear search"));
        } else if (filters.favorites || filters.source == "Created") {
            emptyHeading = filters.favorites ? t("В избранном пока пусто", "No favorites yet") :
                t("Вариантов пока нет", "No variations yet");
            emptyExplanation = filters.favorites ? t("Нажмите ♡ рядом с любым сэмплом", "Click the heart next to a sample") :
                t("Откройте меню сэмпла и выберите «Сделать 5 вариантов»", "Open a sample menu and choose Create 5 variations");
            emptyAction.setButtonText(t("Открыть библиотеку", "Open library"));
        } else {
            emptyHeading = t("В каталоге пока пусто", "No samples yet");
            emptyExplanation = t("Укажите папку с вашими сэмплами", "Choose a folder with your samples");
            emptyAction.setButtonText(t("Добавить папку", "Add folder"));
        }
        emptyAction.setVisible(!loading);
        owner.repaint(list.getBounds());
    }
    void paintOverChildren(Graphics& g) {
        if (padsTab || instrumentBrowse || !rows.empty()) return;
        g.setColour(ink); g.setFont(font(19, true));
        g.drawFittedText(emptyHeading, emptyTitle.reduced(12, 0), Justification::centred, 1);
        g.setColour(secondary); g.setFont(font(13));
        g.drawFittedText(emptyExplanation, emptyMessage.reduced(16, 0), Justification::centred, 2);
    }
    void resolveEmpty() {
        if (search.getText().isNotEmpty() || filtersActive() || similar || complement) {
            search.clear();
            similar.reset(); complement.reset();
            clearFilters();
        } else if (filters.favorites || filters.source == "Created") {
            if (!filters.favorites) filters = {};
            setTab(true);
        } else chooseFolder();
    }
    void auditionSelection() {
        if (padsTab) {
            const auto* row = currentRow();
            if (!row || row->sample.missing) return;
            const auto p = audio.playback();
            if ((p.active || p.busy) && p.hash == row->sample.hash) audio.stop();
            else hitPad(static_cast<size_t>(currentPad));
        } else preview(selectedIndex());
    }

    void preview(int row) {
        if (const auto* item = at(row); item && !item->sample.missing) {
            list.selectRow(row);
            const auto p = audio.playback();
            if (p.hash == item->sample.hash && (p.active || p.busy)) audio.stop();
            else { playingPad = false; playingSample = item->sample; audio.play(item->sample); }
        }
    }
    File currentFile(const Sample& sample, bool original) const {
        return audio.exportFile(sample, original);
    }
    void flash(String message) { transient = std::move(message); transientUntil = Time::getMillisecondCounterHiRes() + 4800; }
    void transfer(int row, Component& source, bool dragging, bool original) {
        const auto* item = matchAt(row);
        if (!item || item->sample.missing) return;
        if (padsTab) { currentPad = row; updatePadLabels(); updatePlayer(); }
        else list.selectRow(row);
        transferSample(item->sample, source, dragging, original);
    }
    void transferSample(const Sample& sample, Component& source, bool dragging, bool original) {
        const auto file = currentFile(sample, original);
        if (dragging && file.existsAsFile()) {
            if (!DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()}, false, &source))
                flash(t("Откройте меню строки и покажите файл в папке", "Open the row menu and reveal the file"));
        } else if (!dragging) revealSound(sample, original);
        else {
            pendingDrag = sample;
            pendingDragOriginal = original;
            dragSource = &source;
            audio.exportSample(sample, original);
        }
    }
    void revealSound(const Sample& sample, bool original) {
        const auto file = currentFile(sample, original);
        if (file.existsAsFile()) file.revealToUser();
        else {
            pendingReveal = sample;
            pendingRevealOriginal = original;
            audio.exportSample(sample, original);
        }
    }

    void copyModified() {
        const auto* sample = playerSample();
        if (!sample || sample->missing) return;
        const auto file = currentFile(*sample, false);
        if (file.existsAsFile()) notifyCopy(file);
        else {
            pendingCopy = *sample;
            audio.exportSample(*sample, false);
        }
    }
    void notifyCopy(const File& file) {
        if (copySound(file, owner)) {
            copiedUntil = Time::getMillisecondCounterHiRes() + 2600.;
        }
        else flash(t("Буфер обмена недоступен · откройте файл из меню", "Clipboard unavailable · reveal the file from the menu"));
    }

    void sampleMenu(int row, Component& anchor) {
        const auto* item = matchAt(row);
        if (!item) return;
        const auto sample = item->sample;
        if (!padsTab) list.selectRow(row);
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        if (padsTab) menu.addItem(1, isFavorite(sample) ? t("Убрать из избранного", "Remove favorite") : t("В избранное", "Add favorite"));
        menu.addItem(2, t("Найти похожие", "Find similar"));
        menu.addItem(8, t("Найти звуки в пару", "Find complementary sounds"), !sample.missing);
        menu.addItem(10, t("Сделать 5 вариантов", "Create 5 variations"), !sample.missing && !audio.variationsStatus().busy);
        menu.addItem(3, t("Лицензия и источник", "License and source"));
        if (sample.kind == "shot" && !sample.missing) {
            PopupMenu slots;
            const auto kit = audio.drumKit();
            for (size_t i = 0; i < kit.size(); ++i)
                slots.addItem(static_cast<int>(i + 20), t("Пэд ", "Pad ") + String(i + 1) +
                    (kit[i].isNotEmpty() ? t(" · занят", " · assigned") : String{}), true, kit[i] == sample.hash);
            menu.addSubMenu(t("Назначить на пэд", "Assign to pad"), slots);
        }
        menu.addSeparator();
        menu.addItem(6, t("Показать оригинал в папке", "Reveal original"), !sample.missing);
        if (!padsTab) menu.addItem(5, t("Показать изменённый в папке", "Reveal modified"), !sample.missing);
        menu.addItem(7, t("Показать исходный файл", "Show source file"), !sample.missing);
        if (sample.sourceUrl.startsWith("https://"))
            menu.addItem(9, t("Открыть страницу источника", "Open the source page"));
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&anchor), [safe = Component::SafePointer<Editor>(&owner), sample](int action) {
            if (!safe || !safe->ui_) return;
            auto& ui = *safe->ui_;
            if (action >= 20 && action < 20 + static_cast<int>(drumPadCount)) {
                ui.audio.setDrumPad(static_cast<size_t>(action - 20), sample.hash);
                ui.flash(sample.name + separator + ui.t("пэд ", "pad ") + String(action - 19));
                if (ui.padsTab) ui.refreshPads();
                return;
            }
            switch (action) {
                case 1: ui.toggleFavorite(sample); break;
                case 2:
                case 8:
                    ui.padsTab = false;
                    ui.switchFavoriteFilters(false);
                    ui.similar.reset(); ui.complement.reset();
                    if (action == 2) ui.similar = sample;
                    else ui.complement = sample;
                    ui.filters = {}; ui.search.clear(); ui.libraryTab = true; ui.sortOrder = 1;
                    ui.updateLabels(); ui.refresh();
                    break;
                case 3: ui.showLicense(sample); break;
                case 5: case 6: ui.revealSound(sample, action == 6); break;
                case 7: sample.file.revealToUser(); break;
                case 9: URL(sample.sourceUrl).launchInDefaultBrowser(); break;
                case 10: ui.audio.generateVariations(sample); break;
                default: break;
            }
        });
    }
    void updatePadLabels() {
        for (size_t i = 0; i < drumPads.size(); ++i) {
            auto& pad = drumPads[i];
            pad.setVisible(padsTab);
            const auto name = padRows[i] ? padRows[i]->sample.name :
                requestedKit[i].isNotEmpty() ? t("Файл недоступен", "File unavailable") : t("Свободен", "Empty");
            pad.setButtonText(String(i + 1) + separator + name);
            pad.setTooltip(name);
            stateButton(pad, padRows[i].has_value() && static_cast<size_t>(currentPad) == i);
        }
    }
    void refreshPads() {
        requestedKit = audio.drumKit();
        const auto version = ++padQuery;
        queries.addJob([safe = Component::SafePointer<Editor>(&owner), lib = &audio.library(), kit = requestedKit, version] {
            std::array<std::optional<Match>, drumPadCount> loaded;
            for (size_t i = 0; i < kit.size(); ++i)
                if (auto sample = lib->findSample(kit[i])) loaded[i] = Match{std::move(*sample)};
            MessageManager::callAsync([safe, loaded = std::move(loaded), version]() mutable {
                if (!safe || !safe->ui_ || version != safe->ui_->padQuery) return;
                auto& ui = *safe->ui_;
                ui.padRows = std::move(loaded);
                ui.updatePadLabels(); ui.updatePlayer();
            });
        });
    }
    void hitPad(size_t i) {
        currentPad = static_cast<int>(i);
        updatePadLabels(); updatePlayer();
        if (const auto& row = padRows[i]; row && !row->sample.missing) {
            playingSample = row->sample;
            playingPad = true;
            audio.play(row->sample, true);
        }
    }
    void showPadMenu(size_t i, Component& anchor) {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        menu.addItem(1, t("Очистить пэд", "Clear pad"), requestedKit[i].isNotEmpty());
        menu.addItem(2, t("Открыть одиночные звуки", "Browse one-shots"));
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&anchor), [safe = Component::SafePointer<Editor>(&owner), i](int action) {
            if (!safe || !safe->ui_) return;
            auto& ui = *safe->ui_;
            if (action == 1) { ui.audio.setDrumPad(i, {}); ui.refreshPads(); }
            if (action == 2) {
                ui.switchFavoriteFilters(false);
                ui.filters = {};
                ui.filters.kind = "shot";
                ui.setTab(true);
            }
        });
    }
    void showSorting() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        const StringArray modes{t("По совпадению", "Best match"), t("По названию", "Name"),
            t("По темпу", "Tempo"), t("По длине", "Duration")};
        for (int i = 0; i < modes.size(); ++i) menu.addItem(i + 1, modes[i], true, sortOrder == i + 1);
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&sort), [safe = Component::SafePointer<Editor>(&owner)](int id) {
            if (safe && safe->ui_ && id > 0) { safe->ui_->sortOrder = id; safe->ui_->refresh(); }
        });
    }
    void showInstruments() {
        if (instrumentBrowse) { closeInstrumentBrowse(); return; }
        instrumentBrowse = true;
        instrumentViewport.setViewPosition(0, 0);
        updateLabels();
    }
    void closeInstrumentBrowse() {
        instrumentBrowse = false;
        updateLabels();
    }
    void setInstrument(const String& instrument, const String& role) {
        filters.instrument = instrument;
        filters.drumRole = role;
        closeInstrumentBrowse();
        if (instrumentFilter.isShowing()) instrumentFilter.grabKeyboardFocus();
        refresh();
    }
    void showTypes() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        for (int i = 0; i < typeIds.size(); ++i)
            menu.addItem(i + 1, i == 0 ? "All types" : typeNames[i], true, filters.kind == typeIds[i]);
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&typeFilter), [safe = Component::SafePointer<Editor>(&owner)](int id) {
            if (!safe || !safe->ui_ || id < 1) return;
            auto& ui = *safe->ui_;
            ui.filters.kind = ui.typeIds[id - 1];
            ui.updateLabels(); ui.refresh();
        });
    }
    void showFilterKeys() {
        const auto mode = filters.key.valid() && !filters.eitherMode ? int(filters.key.minor) :
            filters.minorOnly ? int(*filters.minorOnly) : -1;
        auto panel = std::make_unique<KeyPicker>(english_, filters.key.root, mode);
        panel->commit = [this](int root, int selectedMode) {
            filters.key = root >= 0 ? Key{root, selectedMode == 1, 1} : Key{};
            filters.eitherMode = selectedMode < 0;
            filters.minorOnly = root < 0 && selectedMode >= 0 ? std::optional<bool>(selectedMode == 1) : std::nullopt;
            updateLabels(); refresh();
        };
        CallOutBox::launchAsynchronously(std::move(panel), keyFilter.getBounds(), &owner);
    }
    void showSources() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        for (int i = 0; i < sourceIds.size(); ++i)
            menu.addItem(i + 1, i == 0 ? t("Все источники", "All sources") : sourceName(sourceIds[i]), true, filters.source == sourceIds[i]);
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&sourceFilter), [safe = Component::SafePointer<Editor>(&owner)](int id) {
            if (!safe || !safe->ui_ || id < 1) return;
            auto& ui = *safe->ui_;
            ui.filters.source = ui.sourceIds[id - 1];
            ui.updateLabels(); ui.refresh();
        });
    }
    void showBridgeHelp(const Component& anchor) {
        auto form = std::make_unique<Form>(t("Подключить FL Studio", "Connect FL Studio"),
            t("Из файла", "From file"), t("Закрыть", "Close"), 504);
        form->message(t("Добавьте V Takt в Mixer. Для анализа всего проекта поставьте его на Master. Нажмите «Анализ проекта» и запустите проигрывание.",
            "Add V Takt to the Mixer. Use the Master for the whole project. Click Analyze Project and start playback."));
        form->commit = [this] { chooseReference(); return true; };
        CallOutBox::launchAsynchronously(std::move(form), anchor.getBounds(), &owner);
    }
    void showConnections() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        const auto endpoints = audio.bridgeEndpoints();
        if (endpoints.empty() && audio.desktopMode())
            menu.addItem(10000, t("Подключить FL Studio", "Connect FL Studio"));
        if (!endpoints.empty()) {
            menu.addSectionHeader(t("Источник FL Studio", "FL Studio source"));
            for (size_t i = 0; i < endpoints.size(); ++i) {
                const auto& [id, name] = endpoints[i];
                menu.addItem(static_cast<int>(i + 1), (name.isNotEmpty() ? name : t("Mixer", "Mixer")) + separator + id.substring(0, 4));
            }
            menu.addSeparator();
        }
        const auto project = audio.project();
        StringArray known{bpmText(project.bpm), project.key.valid() ? keyName(project.key, english_) : String{}};
        known.removeEmptyStrings();
        const auto detail = known.isEmpty() ? String{} : separator + known.joinIntoString(separator);
        menu.addItem(10001, t("Параметры проекта", "Project settings") + detail);
        menu.addItem(10002, t("Подобрать по аудиофайлу", "Find for an audio file"), !isCapturing(audio.captureStatus()));
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&connection), [safe = Component::SafePointer<Editor>(&owner), endpoints](int id) {
            if (!safe || !safe->ui_ || id < 1) return;
            auto& ui = *safe->ui_;
            if (id == 10000) ui.showBridgeHelp(ui.connection);
            else if (id == 10001) ui.showContext();
            else if (id == 10002) ui.chooseReference();
            else if (static_cast<size_t>(id) <= endpoints.size()) {
                ui.audio.selectBridge(endpoints[static_cast<size_t>(id - 1)].first);
                ui.fileSearch = false;
                ui.refresh();
            }
        });
    }
    void showAppMenu() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        menu.addItem(1, t("Пэды", "Drum pads"));
        menu.addItem(2, english_ ? "Русский" : "English");
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&appMenu), [safe = Component::SafePointer<Editor>(&owner)](int id) {
            if (!safe || !safe->ui_) return;
            auto& ui = *safe->ui_;
            if (id == 1) {
                ui.padsTab = true;
                ui.instrumentBrowse = false;
                ui.similar.reset(); ui.complement.reset();
                ui.updateLabels(); ui.refreshPads();
            } else if (id == 2) {
                auto prefs = ui.audio.preferences();
                prefs.english = !prefs.english;
                ui.audio.setPreferences(prefs);
                ui.updateLabels();
            }
        });
    }
    void showLicense(const Sample& s) {
        const auto label = t("Лицензия и источник", "License and source");
        auto info = (s.license.isNotEmpty() ? s.license : t("Условия использования не указаны", "Usage terms unknown")) +
            "\n" + sourceName(s.source);
        if (s.author.isNotEmpty()) info += "\n" + s.author;
        if (s.licenseUrl.isNotEmpty()) info += "\n" + s.licenseUrl;
        if (s.sourceUrl.isNotEmpty()) info += "\n" + s.sourceUrl;
        if (s.bpmOrigin.isNotEmpty()) info += "\n" + t("Источник BPM: ", "BPM source: ") + originName(s.bpmOrigin);
        if (s.keyOrigin.isNotEmpty()) info += "\n" + t("Источник тона: ", "Key source: ") + originName(s.keyOrigin);
        AlertWindow::showMessageBoxAsync(MessageBoxIconType::InfoIcon, label, info, "OK", &owner);
    }
    String originName(const String& code) const {
        if (code == "manifest") return t("манифест банка", "bank manifest");
        if (code == "filename") return t("имя файла", "file name");
        return t("анализ аудио", "audio analysis");
    }

    StringArray keyList() const {
        StringArray names{t("Автоматически", "Automatic")};
        for (int i = 0; i < 24; ++i) names.add(keyName({i % 12, i >= 12, 1}, english_));
        return names;
    }
    static int keyId(Key key) { return key.valid() ? key.root + (key.minor ? 12 : 0) + 2 : 1; }
    static Key chosenKey(int id) { return id < 2 ? Key{} : Key{(id - 2) % 12, id >= 14, 1.f}; }
    static double readTempo(const TextEditor& field) {
        const auto text = field.getText().trim().replaceCharacter(',', '.');
        if (text.isEmpty()) return 0;
        if (!text.containsOnly("0123456789.") || text.indexOfChar('.') != text.lastIndexOfChar('.')) return -1;
        const auto value = text.getDoubleValue();
        return value >= 30 && value <= 300 ? value : -1;
    }
    void showContext() {
        const auto state = audio.preferences();
        auto form = std::make_unique<Form>(t("Контекст проекта", "Project context"), t("Применить", "Apply"), t("Закрыть", "Close"));
        auto& bpm = form->text(t("Темп", "Tempo"), state.bpm > 0 ? String(state.bpm, 2) : String{}, t("Автоматически", "Automatic"));
        auto& key = form->choices(t("Тональность", "Key"), keyList(), keyId(state.key));
        form->message(t("Ручные значения имеют приоритет. Пустое поле BPM использует данные проекта.", "Manual values take priority. Clear BPM to use the project tempo."));
        form->commit = [this, &bpm, &key, panel = form.get()] {
            const auto value = readTempo(bpm);
            if (value < 0) { panel->message(t("Введите темп от 30 до 300 BPM.", "Enter a tempo from 30 to 300 BPM.")); return false; }
            auto p = audio.preferences();
            p.bpm = value; p.key = chosenKey(key.getSelectedId());
            audio.setPreferences(p);
            updatePlayingFit();
            timerCallback();
            refresh();
            return true;
        };
        CallOutBox::launchAsynchronously(std::move(form), connection.getBounds(), &owner);
    }
    void showTempos() {
        auto form = std::make_unique<Form>(t("Диапазон BPM", "BPM range"), t("Применить", "Apply"), t("Закрыть", "Close"));
        auto& low = form->text(t("BPM от", "Min BPM"), filters.minBpm ? String(filters.minBpm) : String{}, t("30–300", "30–300"));
        auto& high = form->text(t("BPM до", "Max BPM"), filters.maxBpm ? String(filters.maxBpm) : String{}, t("30–300", "30–300"));
        form->message(t("Оставьте поле пустым, чтобы снять ограничение.", "Leave either field blank to remove its limit."));
        form->commit = [this, &low, &high, panel = form.get()] {
            const auto min = readTempo(low), max = readTempo(high);
            if (min < 0 || max < 0 || (min > 0 && max > 0 && min > max)) {
                panel->message(t("Проверьте диапазон темпа 30–300 BPM.", "Check the range of 30–300 BPM."));
                return false;
            }
            filters.minBpm = min; filters.maxBpm = max;
            updateLabels(); refresh();
            return true;
        };
        CallOutBox::launchAsynchronously(std::move(form), bpmFilter.getBounds(), &owner);
    }
    void useReference(const File& file) {
        if (!file.existsAsFile() || !Library::supported(file) || isCapturing(audio.captureStatus())) return;
        setTab(false);
        if (search.getText().isNotEmpty()) search.clear();
        fileSearch = true;
        audio.analyseReference(file);
    }
    void chooseReference() {
        chooser = std::make_unique<FileChooser>(t("Выбрать аудиофайл для поиска", "Choose audio for sound search"),
            File{}, "*.wav;*.wave;*.aif;*.aiff;*.flac", true, false, &owner);
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
            [safe = Component::SafePointer<Editor>(&owner)](const FileChooser& box) {
                if (safe && safe->ui_) safe->ui_->useReference(box.getResult());
            });
    }
    void showImport() {
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        if (audio.library().samplesDirectory() != File{})
            menu.addItem(5, t("Открыть папку сэмплов", "Open sample folder"));
        menu.addItem(1, t("Подключить папку", "Connect a folder"));
        menu.addItem(2, t("Пересканировать папки", "Rescan folders"));
        menu.addItem(3, t("Отчёт индексирования", "Index report"));
        menu.addItem(4, freesoundTitle, !freesoundBusy);
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&import), [safe = Component::SafePointer<Editor>(&owner)](int action) {
            if (!safe || !safe->ui_) return;
            auto& ui = *safe->ui_;
            if (action == 1) ui.chooseFolder();
            if (action == 2) ui.audio.library().rescan();
            if (action == 3) ui.showIndexReport();
            if (action == 4) ui.showFreesound();
            if (action == 5) ui.openSampleFolder();
        });
    }
    void openSampleFolder() {
        const auto folder = audio.library().samplesDirectory();
        if (folder.isDirectory() || folder.createDirectory().wasOk()) folder.startAsProcess();
        else flash(t("Папка сэмплов недоступна · проверьте диск F:", "Sample folder unavailable · check drive F:"));
    }
    void chooseFolder() {
        chooser = std::make_unique<FileChooser>(t("Подключить папку WAV, AIFF и FLAC", "Connect a folder of WAV, AIFF and FLAC files"),
            File{}, String{}, true, false, &owner);
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
            [safe = Component::SafePointer<Editor>(&owner)](const FileChooser& box) {
                if (!safe || !safe->ui_ || !box.getResult().isDirectory()) return;
                safe->ui_->audio.library().addFolder(box.getResult());
            });
    }
    void showIndexReport() {
        const auto scan = audio.library().scanStatus();
        auto details = t("Обработано ", "Processed ") + String(scan.indexed) + " / " + String(scan.total) + "\n" +
            t("Пропущено ", "Skipped ") + String(scan.skipped) + "   " + t("Перемещено ", "Moved ") + String(scan.missing);
        if (scan.examples.size()) details += "\n\n" + scan.examples.joinIntoString("\n");
        AlertWindow::showMessageBoxAsync(MessageBoxIconType::InfoIcon, t("Индекс библиотеки", "Library index"), details, "OK", &owner);
    }

    bool freesoundBusy = false;
    void showFreesound() {
        auto form = std::make_unique<Form>(freesoundTitle, t("Найти", "Search"), t("Закрыть", "Close"), 430);
        auto& term = form->text(t("Поиск", "Search"), {}, t("Например, acoustic snare", "For example, acoustic snare"));
        auto& token = form->text(t("Ключ API", "API token"), {});
        token.setPasswordCharacter(0x2022);
        form->message(t("На Freesound отправляется введённый запрос. Ключ используется один раз.",
            "The typed query is sent to Freesound. The token is used once."));
        form->commit = [this, &term, &token, panel = form.get()] {
            const auto query = term.getText().trim().substring(0, 100);
            const auto secret = token.getText().trim();
            if (query.isEmpty() || secret.isEmpty()) {
                panel->message(t("Введите запрос и ключ API Freesound.", "Enter a query and a Freesound API token."));
                return false;
            }
            if (freesoundBusy) return false;
            freesoundBusy = true;
            flash(t("Ищу CC0 на Freesound…", "Searching Freesound for CC0…"));
            online.addJob([safe = Component::SafePointer<Editor>(&owner), query, secret] {
                auto result = searchFreesound(query, secret);
                MessageManager::callAsync([safe, result = std::move(result)]() mutable {
                    if (safe && safe->ui_) safe->ui_->showOnlineResults(std::move(result));
                });
            });
            return true;
        };
        CallOutBox::launchAsynchronously(std::move(form), import.getBounds(), &owner);
    }
    void showOnlineResults(FreeSoundResult result) {
        freesoundBusy = false;
        if (result.error == FreeSoundResult::auth) { flash(t("Проверьте ключ API Freesound", "Check your Freesound API token")); return; }
        if (result.error == FreeSoundResult::slow) { flash(t("Лимит Freesound · повторите позже", "Freesound limit · try again later")); return; }
        if (result.error == FreeSoundResult::connection) { flash(t("Freesound недоступен · локальная библиотека открыта", "Freesound unavailable · local library stays open")); return; }
        if (result.entries.empty()) { flash(t("Freesound · подходящих CC0 не найдено", "Freesound · no matching CC0 sounds")); return; }
        PopupMenu menu;
        menu.setLookAndFeel(&theme);
        menu.addSectionHeader(t("CC0 · открыть страницу файла", "CC0 · open the sound page"));
        for (size_t i = 0; i < result.entries.size(); ++i)
            menu.addItem(static_cast<int>(i + 1), result.entries[i].name + separator + result.entries[i].uploader);
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(&import), [entries = std::move(result.entries)](int index) {
            if (index > 0 && static_cast<size_t>(index) <= entries.size())
                URL("https://freesound.org/s/" + String(entries[static_cast<size_t>(index - 1)].id) + "/").launchInDefaultBrowser();
        });
    }

    void timerCallback() override {
        const auto prefs = audio.preferences();
        if (english_ != prefs.english) updateLabels();
        const auto now = Time::getMillisecondCounterHiRes();
        const auto statusCode = audio.captureStatus();
        if (statusCode != lastCapture) { lastCapture = statusCode; captureChangedAt = now; }
        const auto p = audio.project();
        const auto hasContext = p.bpm > 0 || p.key.valid() || statusCode == CaptureState::complete;
        if (hasContext != contextKnown) { contextKnown = hasContext; owner.repaint(resultTitle); }
        const auto connected = audio.bridgeConnected();
        connection.setButtonText(String::fromUTF8("FL Studio ▾"));
        stateButton(connection, false);
        if (connected) connection.setColour(TextButton::textColourOffId, live);
        connection.setTooltip(connected
            ? t("FL Studio подключена", "FL Studio connected") + (audio.trackName().isNotEmpty() ? separator + audio.trackName() : String{})
            : t("Подключение и параметры проекта", "Connection and project settings"));
        const auto fingerprint = String(p.bpm, 2) + " " + String(p.key.root) + " " + String(p.key.minor ? 1 : 0) +
            " " + p.source + " " + String(static_cast<int>(statusCode)) + " " + String(int(english_));
        if (fingerprint != contextFingerprint) {
            contextFingerprint = fingerprint;
            StringArray readings{bpmText(p.bpm), p.key.valid() ? keyName(p.key, english_) :
                statusCode == CaptureState::complete ? t("Тональность неясна", "Key unclear") : String{}};
            readings.removeEmptyStrings();
            projectSummary = readings.joinIntoString(separator);
            layout();
            owner.repaint(searchDock);
            if (!libraryTab) refresh();
            if (!isCapturing(statusCode)) updatePlayingFit();
        }
        const auto scan = audio.library().scanStatus();
        if (searchWhen && now > searchWhen) { searchWhen = 0; refresh(); }
        if (now > nextRefresh && lastRevision != audio.library().revision()) {
            lastRevision = audio.library().revision(); nextRefresh = now + 500; refresh();
        }
        const auto active = audio.playback();
        if (active.error.isNotEmpty() && (active.hash != lastPlay.hash || active.error != lastPlay.error)) {
            if (active.error == "missing") flash(t("Сэмпл недоступен", "Sample unavailable"));
            else if (active.error == "length") flash(t("Для прослушивания нужен фрагмент до 120 с", "Preview supports clips up to 120 sec"));
            else flash(t("Не удалось воспроизвести сэмпл", "Could not play sample"));
        }
        if (active.active != lastPlay.active) startTimer(active.active ? 40 : 115);
        if (active.hash != lastPlay.hash || active.active != lastPlay.active || active.busy != lastPlay.busy) {
            lastPlay = active;
            updatePlayer();
            list.updateContent();
        } else lastPlay = active;
        if (pendingReveal) {
            const auto file = currentFile(*pendingReveal, pendingRevealOriginal);
            if (file.existsAsFile()) {
                pendingReveal.reset();
                file.revealToUser();
            } else if (const auto exported = audio.exportStatus(); !exported.busy) {
                if (exported.hash == pendingReveal->hash && exported.error.isNotEmpty())
                    flash(t("Не удалось открыть WAV · проверьте исходный файл", "Could not reveal WAV · check the source file"));
                pendingReveal.reset();
            }
        }
        if (pendingCopy) {
            const auto file = currentFile(*pendingCopy, false);
            if (file.existsAsFile()) { pendingCopy.reset(); notifyCopy(file); }
            else if (const auto exported = audio.exportStatus(); !exported.busy) {
                if (exported.hash == pendingCopy->hash && exported.error.isNotEmpty())
                    flash(t("Не удалось скопировать: проверьте исходный файл", "Could not copy: check the source file"));
                pendingCopy.reset();
            }
        }
        if (pendingDrag) {
            const auto mouseDown = Desktop::getInstance().getMainMouseSource().isDragging();
            if (!dragSource || !mouseDown) pendingDrag.reset();
            else if (const auto file = currentFile(*pendingDrag, pendingDragOriginal); file.existsAsFile()) {
                pendingDrag.reset();
                if (!DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()}, false, dragSource.getComponent()))
                    flash(t("Не удалось перетащить сэмпл", "Could not drag sample"));
            } else if (const auto exported = audio.exportStatus(); !exported.busy && exported.hash == pendingDrag->hash &&
                exported.error.isNotEmpty()) {
                pendingDrag.reset();
                flash(t("Не удалось подготовить сэмпл для переноса", "Could not prepare the sample for transfer"));
            }
        }
        fittedCopy.setButtonText(pendingCopy ? String::fromUTF8("…") :
            now < copiedUntil ? t("Скопировано", "Copied") : t("Копировать", "Copy"));
        if (!padsTab && warmExportAt > 0 && now > warmExportAt && !audio.exportStatus().busy && !lastPlay.busy) {
            warmExportAt = 0;
            if (const auto* row = currentRow(); row && !row->sample.missing && !currentFile(row->sample, false).existsAsFile())
                audio.exportSample(row->sample, false);
        }
        if (padsTab && requestedKit != audio.drumKit()) refreshPads();
        captureButton.setButtonText(isCapturing(statusCode) ? t("Отменить анализ", "Cancel analysis") :
            t("Анализ проекта", "Analyze Project"));
        String message;
        switch (statusCode) {
            case CaptureState::waiting: message = t("Жду воспроизведения · включите фрагмент в FL Studio", "Waiting · start the passage in FL Studio"); break;
            case CaptureState::capturing: message = t("Слушаю · ", "Listening · ") +
                String(roundToInt(audio.captureProgress() * 100)) + "%"; break;
            case CaptureState::ready:
            case CaptureState::analysing: message = t("Анализирую фрагмент…", "Analysing the passage…"); break;
            case CaptureState::complete: break;
            case CaptureState::silence: message = fileSearch ? t("Файл слишком тихий · выберите другой фрагмент", "File is too quiet · choose another clip") :
                t("Вход тихий · проверьте канал микшера и повторите захват", "Quiet input · check the mixer route and retry"); break;
            case CaptureState::interrupted: message = t("Захват прерван · включите фрагмент и повторите", "Capture interrupted · play the passage and retry"); break;
            case CaptureState::expired: message = t("Транспорт молчит · проверьте маршрутизацию и Smart Disable", "No transport · check routing and Smart Disable"); break;
            case CaptureState::cancelled: message = t("Захват отменён · можно начать снова", "Capture cancelled · ready to retry"); break;
            case CaptureState::failed: message = t("Анализ не удался · попробуйте другой фрагмент или WAV", "Analysis failed · try another passage or WAV"); break;
            case CaptureState::idle: break;
        }
        if (!isCapturing(statusCode) && (libraryTab || padsTab || now - captureChangedAt > 6000)) message.clear();
        if (!isCapturing(statusCode) && scan.running && (libraryTab || (rows.empty() && scan.bank)))
            message = t("Индексирую ", "Indexing ") + String(scan.indexed) + " / " + String(scan.total);
        if (transientUntil > now && !isCapturing(statusCode)) message = transient;
        const auto variations = audio.variationsStatus();
        if (variations.busy && !isCapturing(statusCode)) message = t("Создание вариантов · ", "Creating variations · ") + variations.name;
        if (lastVariation != variations.version) {
            lastVariation = variations.version;
            if (variations.count > 0) showCreated();
            if (!variations.error.isEmpty()) flash(t("Часть вариантов не удалось сохранить", "Some variations could not be saved"));
        }
        const auto exports = audio.exportStatus();
        if (exports.error.isNotEmpty() && (pendingCopy || pendingReveal) && !isCapturing(statusCode))
            message = t("Файл недоступен · пересканируйте папку", "File unavailable · rescan the folder");
        status.setText(message, dontSendNotification);
        if (rows.empty() && !padsTab) updateEmptyState();
        owner.repaint(player);
        if (lastPlay.active && list.isVisible()) {
            const auto first = list.getViewport()->getViewPositionY() / list.getRowHeight();
            const auto last = jmin(getNumRows(), first + list.getNumRowsOnScreen() + 2);
            for (int i = first; i < last; ++i)
                if (rows[static_cast<size_t>(i)].sample.hash == lastPlay.hash)
                    if (auto* item = list.getComponentForRowNumber(i)) item->repaint();
        }
    }
    friend class Editor;
};

namespace {
class BridgeEditor final : public AudioProcessorEditor, private Timer {
public:
    explicit BridgeEditor(Processor& processor) : AudioProcessorEditor(processor), audio_(processor) {
        setLookAndFeel(&theme_);
        addAndMakeVisible(launch_);
        launch_.setButtonText(String::fromUTF8("Открыть Loop Meridian"));
        launch_.setColour(TextButton::buttonColourId, brand);
        launch_.setColour(TextButton::textColourOffId, Colours::white);
        launch_.onClick = [] {
            if (const auto app = Library::desktopExecutable(); app.existsAsFile()) app.startAsProcess();
        };
        setSize(424, 204);
        timerCallback();
        startTimer(350);
    }
    ~BridgeEditor() override { setLookAndFeel(nullptr); }
    void paint(Graphics& g) override {
        g.fillAll(Colour(0xff1b1b20));
        g.setColour(Colour(0xff24252a));
        g.fillRect(0, 0, getWidth(), 66);
        g.setColour(Colour(0xff33353b));
        g.drawHorizontalLine(65, 0.0f, static_cast<float>(getWidth()));
        static const auto mark = ImageFileFormat::loadFrom(LoopMeridianMark::LoopMeridianIcon_png,
            LoopMeridianMark::LoopMeridianIcon_pngSize);
        if (mark.isValid()) g.drawImageWithin(mark, 14, 13, 40, 40, RectanglePlacement::centred);

        g.setColour(Colour(0xfff5f5f7)); g.setFont(font(20, true));
        g.drawText("Loop Meridian Bridge", 64, 12, 340, 26, Justification::centredLeft);
        g.setColour(Colour(0xffaeb1c0)); g.setFont(font(12));
        g.drawText(String::fromUTF8("FL Studio · VST3"), 65, 40, 332, 16, Justification::centredLeft);

        const Rectangle<float> card(16, 79, 392, 63);
        g.setColour(Colour(0xff24252b)); g.fillRoundedRectangle(card, 8);
        g.setColour(Colour(0xff36383f)); g.drawRoundedRectangle(card, 8, 1);
        g.setColour(connected_ ? Colour(0xff4ed38a) : Colour(0xff8a91a1));
        g.fillEllipse(29, 94, 8, 8);
        g.setColour(Colour(0xfff5f5f7)); g.setFont(font(14, true));
        g.drawText(String::fromUTF8(connected_ ? "Подключён" : installed_ ? "Ожидает подключения" : "Приложение не установлено"),
            46, 87, 350, 23, Justification::centredLeft);
        g.setColour(Colour(0xffaeb1c0)); g.setFont(font(12));
        const auto track = String::fromUTF8("Канал: ") + (track_.isNotEmpty() ? track_ : String("Mixer")) +
            (bpm_ > 0 ? separator + bpmText(bpm_) : String{}) + (meter_.isNotEmpty() ? separator + meter_ : String{});
        const auto detail = connected_ ? track : String::fromUTF8(installed_ ? "Запустите Loop Meridian для прослушивания и анализа."
            : "Запустите Loop Meridian Setup, чтобы установить приложение.");
        g.drawFittedText(detail, 46, 109, 348, 22, Justification::centredLeft, 1);
    }
    void resized() override { launch_.setBounds(16, 154, 184, 32); }
private:
    void timerCallback() override {
        const auto connected = audio_.bridgeConnected();
        const auto installed = Library::desktopExecutable().existsAsFile();
        const auto track = audio_.trackName();
        const auto project = audio_.project();
        const auto bpm = project.bpm;
        const auto meter = project.features.meter.label();
        if (connected == connected_ && installed == installed_ && track == track_ && bpm == bpm_ && meter == meter_) return;
        connected_ = connected; installed_ = installed; track_ = track; bpm_ = bpm; meter_ = meter;
        launch_.setEnabled(installed_);
        repaint();
    }
    const Colour brand{0xff0a74e0};
    Processor& audio_;
    Theme theme_;
    TextButton launch_;
    bool connected_ = false, installed_ = false;
    String track_, meter_;
    double bpm_ = 0;
};
}

AudioProcessorEditor* makeBridgeEditor(Processor& processor) { return new BridgeEditor(processor); }

Editor::Editor(Processor& processor) : AudioProcessorEditor(processor), ui_(std::make_unique<Impl>(*this, processor)) {
    setResizable(true, !processor.desktopMode());
    setResizeLimits(928, 624, 1320, 900);
    setSize(1088, 704);
    ui_->timerCallback();
}
Editor::~Editor() = default;
void Editor::paint(juce::Graphics& g) { if (ui_) ui_->paint(g); }
void Editor::paintOverChildren(juce::Graphics& g) { if (ui_) ui_->paintOverChildren(g); }
void Editor::resized() { if (ui_) ui_->layout(); }
bool Editor::keyPressed(const juce::KeyPress& key) { return ui_ && ui_->keys(key); }
bool Editor::isInterestedInFileDrag(const juce::StringArray& files) {
    if (!ui_ || files.size() != 1 || !juce::File::isAbsolutePath(files[0])) return false;
    const juce::File input(files[0]);
    return Library::supported(input) && !input.isAChildOf(ui_->audio.library().exportDirectory());
}
void Editor::filesDropped(const juce::StringArray& files, int, int) {
    if (ui_ && isInterestedInFileDrag(files)) ui_->useReference(juce::File(files[0]));
}
}
