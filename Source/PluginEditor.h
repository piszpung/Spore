#pragma once

#include <map>
#include <memory>
#include <vector>
#include <juce_audio_processors/juce_audio_processors.h>
#include "Hardware.h"
#include "PluginProcessor.h"

namespace sporeui
{
constexpr float kW = 1040.0f, kH = 660.0f, kHOpen = 886.0f;       // design units; everything scales with the window width

// rendered pictures by kind and pixel size, shared by all controls of one window
class Pictures
{
public:
    enum Kind { KnobImg, BezelImg, GlassImg, KeyUp, KeyDown, MushDim, MushLit };
    const juce::Image& get (Kind, int w, int h);
    void clear() { cache.clear(); }
private:
    std::map<std::tuple<int, int, int>, juce::Image> cache;
    juce::Image dim, lit;
};

class Look : public juce::LookAndFeel_V4
{
public:
    Look();
    void drawComboBox (juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground (juce::Graphics&, int, int) override;
};

struct KnobSpec { const char* id; const char* label; float x, y, d; const char* tip; };

class Knob : public juce::Slider
{
public:
    Knob (SporeAudioProcessor&, Pictures&, const KnobSpec&);
    void paint (juce::Graphics&) override;
    void place (float scale);
    void mouseEnter (const juce::MouseEvent& e) override { juce::Slider::mouseEnter (e); repaint(); }
    void mouseExit (const juce::MouseEvent& e) override { juce::Slider::mouseExit (e); repaint(); }
    void setDim (bool d) { if (d != dim) { dim = d; repaint(); } }
    const KnobSpec spec;
private:
    juce::String valueText();
    SporeAudioProcessor& proc;
    Pictures& pics;
    bool dim = false;
    juce::AudioProcessorValueTreeState::SliderAttachment attachment;
};

// physical push button with a light bar (Freeze)
class KeyButton : public juce::Button
{
public:
    KeyButton (SporeAudioProcessor&, Pictures&);
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void setWaiting (bool w) { if (w != waiting) { waiting = w; repaint(); } }
private:
    Pictures& pics; bool waiting = false;
    juce::AudioProcessorValueTreeState::ButtonAttachment attachment;
};

// small lamp with a caption
class LampButton : public juce::Button
{
public:
    LampButton (const juce::String& caption) : juce::Button (caption) { setClickingTogglesState (true); setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paintButton (juce::Graphics&, bool over, bool down) override;
};

class Dome : public juce::Component
{
public:
    Dome (Pictures& p) : pics (p) { setInterceptsMouseClicks (false, false); }
    void advance (float dt, float level, int grains, bool held);
    void paint (juce::Graphics&) override;
private:
    Pictures& pics; float time = 0.0f, drift = 0.0f, glow = 0.0f, amount = 0.0f, still = 0.0f;
};

class Display : public juce::Component, public juce::SettableTooltipClient
{
public:
    Display (SporeAudioProcessor&);
    void advance();
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    spore::Engine::View view;
    bool dropping = false;
private:
    SporeAudioProcessor& proc;
    std::array<float, 140> wave {};
    juce::ParameterAttachment position;
};
} // namespace sporeui

class SporeEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit SporeEditor (SporeAudioProcessor&);
    ~SporeEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void setAdvanced (bool open);
    void advanceAnimation (float seconds);       // also used by the screenshot tool

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { display.dropping = true; }
    void fileDragExit (const juce::StringArray&) override { display.dropping = false; }
    void filesDropped (const juce::StringArray&, int, int) override;

private:
    struct Choice { std::unique_ptr<juce::ComboBox> box; std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> att; juce::Rectangle<float> r; };

    void timerCallback() override;
    void addChoice (const char* id, juce::Rectangle<float>, const char* tip);
    void applyLimits();
    void updateDimming();
    float scale() const { return (float) getWidth() / sporeui::kW; }

    SporeAudioProcessor& proc;
    sporeui::Look look;
    sporeui::Pictures pics;
    juce::Image plate; juce::uint32 lastResize = 0; bool plateStale = true, open = false;
    std::vector<std::unique_ptr<sporeui::Knob>> knobs;
    std::vector<Choice> choices;
    sporeui::Dome dome;
    sporeui::Display display;
    sporeui::KeyButton freeze;
    sporeui::LampButton lowLatency { "LOW LATENCY" };
    juce::TextButton more;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lowAtt;
    juce::TooltipWindow tips { this, 700 };
    float inLevel = 0.0f, outLevel = 0.0f, ledShown = -1.0f;
    int lastBlurMode = -1; bool moreHot = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SporeEditor)
};
