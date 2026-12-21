#pragma once

#include <atomic>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "GrainEngine.h"

// The same processor is built twice: "Spore" (audio effect with a MIDI input) and "Spore Keys" (instrument, starts in MIDI mode).
class SporeAudioProcessor : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener
{
public:
    SporeAudioProcessor();
    ~SporeAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    juce::AudioProcessorValueTreeState apvts { *this, nullptr, "STATE", createLayout() };

    // puts the first 10 s of an audio file into the buffer and freezes it (message thread)
    bool loadFile (const juce::File&);
    static juce::String loadableFiles() { return "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3"; }

    // ---- for the editor (any thread, lock-free) ----
    void getView (spore::Engine::View& v) const { engine.getView (v); }
    void getWaveform (float* out, int n) const { engine.getWaveform (out, n); }
    float takeInputPeak()  { return inPeak.exchange (0.0f); }
    float takeOutputPeak() { return outPeak.exchange (0.0f); }
    float value (const char* id) const { return apvts.getRawParameterValue (id)->load(); }
    bool isFrozen() const { return raw.freeze->load() > 0.5f; }

    static constexpr float kBeats[] = { 4.0f, 2.0f, 1.0f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };

private:
    struct Audio { std::vector<float> l, r; double rate = 0.0; bool empty() const { return l.empty(); } };

    void parameterChanged (const juce::String&, float) override;
    void readParams (spore::Params&) const;
    void handleMidi (const juce::MidiMessage&);
    bool currentHeldAudio (Audio&);
    void installAudio (Audio);                         // stateLock must be held
    static bool encode (const Audio&, juce::MemoryBlock&, float& scale);
    static bool decode (const void*, size_t, double rate, float scale, Audio&);

    spore::Engine engine;
    std::atomic<float> inPeak { 0.0f }, outPeak { 0.0f };
    double rate = 0.0;

    struct Raw
    {
        std::atomic<float> *mode, *position, *scan, *buffer, *freeze, *lowLatency, *size, *density, *rateMode, *rate, *division, *attack, *release,
            *pitch, *fine, *scale, *root, *spray, *jitter, *blur, *blurMode, *reverse, *decay, *spread, *width, *randomPan, *mix, *gain, *noteAttack, *noteRelease;
    } raw {};

    // Only touched by non-audio threads. `restored` is audio that came from a project or a file; it stays the truth about the
    // frozen buffer until Freeze is released.
    juce::CriticalSection stateLock;
    Audio restored;
    std::atomic<bool> restoredValid { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SporeAudioProcessor)
};
