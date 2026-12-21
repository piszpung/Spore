#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
// v1 stored these two as 0..1. The curves are unchanged, so automation recorded with v1 still means the same.
float grainCount (float d) { return 2.0f * std::pow (32.0f, juce::jlimit (0.0f, 1.0f, d)); }
float grainMs (float s)    { return 10.0f * std::pow (50.0f, juce::jlimit (0.0f, 1.0f, s)); }

juce::NormalisableRange<float> logRange (float lo, float hi)
{
    return { lo, hi,
             [] (float a, float b, float u) { return a * std::pow (b / a, juce::jlimit (0.0f, 1.0f, u)); },
             [] (float a, float b, float v) { return std::log (juce::jlimit (a, b, v) / a) / std::log (b / a); },
             [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
}

constexpr juce::uint32 kMagic = 0x32525053;      // "SPR2"
}

juce::AudioProcessorValueTreeState::ParameterLayout SporeAudioProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    using Range = NormalisableRange<float>;

    auto add = [&] (const char* id, const char* name, Range r, float def, auto text, int hint = 2, float typed = 1.0f)      // typed: factor from the displayed to the stored value
    {
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, hint }, name, r, def,
            AudioParameterFloatAttributes().withStringFromValueFunction ([text] (float v, int) { return String (text (v)); })
                                           .withValueFromStringFunction ([typed] (const String& s) { return s.trimStart().getFloatValue() * typed; })));
    };
    auto addPct = [&] (const char* id, const char* name, float def, int hint = 2)
    {
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, hint }, name, Range (0.0f, 1.0f, 0.0001f), def,
            AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; })
                                           .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue() / 100.0f; })));
    };
    auto choice = [&] (const char* id, const char* name, StringArray items, int def) { l.add (std::make_unique<AudioParameterChoice> (ParameterID { id, 2 }, name, items, def)); };
    auto toggle = [&] (const char* id, const char* name, int hint = 2) { l.add (std::make_unique<AudioParameterBool> (ParameterID { id, hint }, name, false)); };

    auto ms   = [] (float v) { return (v < 9.95f ? String (v, 1) : String (roundToInt (v))) + " ms"; };
    auto sign = [] (float v, int dec) { return (v > 0.0f ? "+" : "") + (dec == 0 ? String (roundToInt (v)) : String (v, dec)); };
    Range skewed (0.0f, 2000.0f, 0.1f); skewed.setSkewForCentre (250.0f);
    Range noteA (1.0f, 5000.0f, 0.1f); noteA.setSkewForCentre (200.0f);
    Range noteR (5.0f, 10000.0f, 0.1f); noteR.setSkewForCentre (600.0f);

    // v1 parameters keep their id, version hint and curve
    add ("density", "Density", logRange (2.0f, 64.0f), 16.0f, [] (float v) { return String (roundToInt (v)) + " grains"; }, 1);
    add ("size", "Size", logRange (10.0f, 500.0f), 230.0f, ms, 1);
    addPct ("blur", "Blur", 0.2f, 1);
    addPct ("decay", "Decay", 0.2f, 1);
    toggle ("freeze", "Freeze", 1);

    choice ("mode", "Mode", { "Effect", "MIDI" }, JucePlugin_IsSynth ? 1 : 0);
    addPct ("position", "Position", 0.0f);
    add ("scan", "Scan", Range (-2.0f, 2.0f, 0.001f), 0.0f, [sign] (float v) { return std::fabs (v) < 0.005f ? String ("Off") : sign (v, 2) + " x"; });
    add ("buffer", "Buffer Length", Range (spore::kMinBufferSec, spore::kMaxBufferSec, 0.01f), 4.0f, [] (float v) { return String (v, 1) + " s"; });
    toggle ("lowlatency", "Low Latency");
    choice ("ratemode", "Rate Mode", { "Auto", "Free", "Sync" }, 0);
    add ("rate", "Rate", logRange (0.5f, 50.0f), 8.0f, [] (float v) { return String (v, v < 10.0f ? 2 : 1) + " Hz"; });
    choice ("division", "Division", { "1/1", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32" }, 6);
    addPct ("attack", "Attack", 0.5f);
    addPct ("release", "Release", 0.5f);
    add ("pitch", "Pitch", Range (-24.0f, 24.0f, 1.0f), 0.0f, [sign] (float v) { return sign (v, 0) + " st"; });
    add ("fine", "Fine", Range (-100.0f, 100.0f, 0.1f), 0.0f, [sign] (float v) { return sign (v, 0) + " ct"; });
    StringArray scales; for (const auto& s : spore::kScales) scales.add (s.name);
    choice ("scale", "Quantize", scales, 0);
    choice ("root", "Root", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0);
    add ("spray", "Spray", skewed, 150.0f, ms);
    addPct ("jitter", "Jitter", 0.5f);
    choice ("blurmode", "Blur Mode", { "Harmonic", "Detune", "Free" }, 0);
    addPct ("reverse", "Reverse", 0.0f);
    addPct ("spread", "Spread", 0.0f);
    add ("width", "Width", Range (0.0f, 2.0f, 0.001f), 1.0f, [] (float v) { return String (roundToInt (v * 100.0f)) + " %"; }, 2, 0.01f);
    addPct ("randompan", "Random Pan", 0.3f);
    addPct ("mix", "Dry / Wet", JucePlugin_IsSynth ? 1.0f : 0.5f);
    add ("gain", "Output Gain", Range (-24.0f, 12.0f, 0.1f), 0.0f, [sign] (float v) { return sign (v, 1) + " dB"; });
    add ("noteattack", "Note Attack", noteA, 10.0f, ms);
    add ("noterelease", "Note Release", noteR, 300.0f, ms);
    return l;
}

SporeAudioProcessor::SporeAudioProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), ! JucePlugin_IsSynth)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    auto g = [this] (const char* id) { auto* p = apvts.getRawParameterValue (id); jassert (p != nullptr); return p; };
    raw = { g ("mode"), g ("position"), g ("scan"), g ("buffer"), g ("freeze"), g ("lowlatency"), g ("size"), g ("density"), g ("ratemode"), g ("rate"), g ("division"),
            g ("attack"), g ("release"), g ("pitch"), g ("fine"), g ("scale"), g ("root"), g ("spray"), g ("jitter"), g ("blur"), g ("blurmode"), g ("reverse"), g ("decay"),
            g ("spread"), g ("width"), g ("randompan"), g ("mix"), g ("gain"), g ("noteattack"), g ("noterelease") };
    apvts.addParameterListener ("freeze", this);
    rate = 48000.0;
    engine.prepare (rate);         // the display and the state functions work before the host calls prepareToPlay
}

SporeAudioProcessor::~SporeAudioProcessor() { apvts.removeParameterListener ("freeze", this); }

// may be called from the audio thread (automation): no lock here
void SporeAudioProcessor::parameterChanged (const juce::String&, float v) { if (v < 0.5f) restoredValid = false; }

bool SporeAudioProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    if (out != mono && out != stereo) return false;
    if (in.isDisabled()) return JucePlugin_IsSynth;
    return in == mono || (in == stereo && out == stereo);
}

double SporeAudioProcessor::getTailLengthSeconds() const
{
    return isFrozen() ? std::numeric_limits<double>::infinity() : (double) raw.buffer->load() + 0.5;
}

void SporeAudioProcessor::prepareToPlay (double sampleRate, int)
{
    const juce::ScopedLock sl (stateLock);
    Audio keep;
    if (isFrozen())
    {
        if (sampleRate == rate) { engine.resetPlayback(); return; }     // the ring buffer stays valid
        if (restoredValid) keep = restored;
        else if (engine.readHeldOffline (keep.l, keep.r)) keep.rate = rate;
    }
    if (sampleRate != rate) { engine.prepare (sampleRate); rate = sampleRate; }
    else engine.reset();
    if (! keep.empty()) installAudio (std::move (keep));
}

void SporeAudioProcessor::readParams (spore::Params& p) const
{
    p.instrument = raw.mode->load() > 0.5f;
    p.position = raw.position->load(); p.scan = raw.scan->load(); p.bufferSec = raw.buffer->load();
    p.freeze = raw.freeze->load() > 0.5f; p.lowLatency = raw.lowLatency->load() > 0.5f;
    p.sizeMs = raw.size->load(); p.density = raw.density->load();
    p.rateMode = (spore::RateMode) juce::roundToInt (raw.rateMode->load()); p.rateHz = raw.rate->load();
    p.beats = kBeats[juce::jlimit (0, (int) std::size (kBeats) - 1, juce::roundToInt (raw.division->load()))];
    p.attack = raw.attack->load(); p.release = raw.release->load();
    p.semis = raw.pitch->load(); p.cents = raw.fine->load();
    p.scale = juce::roundToInt (raw.scale->load()); p.root = juce::roundToInt (raw.root->load());
    p.sprayMs = raw.spray->load(); p.jitter = raw.jitter->load(); p.blur = raw.blur->load(); p.blurMode = (spore::BlurMode) juce::roundToInt (raw.blurMode->load());
    p.reverse = raw.reverse->load(); p.decay = raw.decay->load();
    p.spread = raw.spread->load(); p.width = raw.width->load(); p.randomPan = raw.randomPan->load();
    p.mix = raw.mix->load(); p.gain = juce::Decibels::decibelsToGain (raw.gain->load(), -100.0f);
    p.noteAttackMs = raw.noteAttack->load(); p.noteReleaseMs = raw.noteRelease->load();
}

void SporeAudioProcessor::handleMidi (const juce::MidiMessage& m)
{
    if (m.isNoteOn()) engine.noteOn (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff()) engine.noteOff (m.getNoteNumber());
    else if (m.isSustainPedalOn()) engine.setSustain (true);
    else if (m.isSustainPedalOff()) engine.setSustain (false);
    else if (m.isPitchWheel()) engine.setBend (2.0f * (float) (m.getPitchWheelValue() - 8192) / 8192.0f);
    else if (m.isAllNotesOff() || m.isAllSoundOff()) engine.allNotesOff();
}

void SporeAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    if (n <= 0 || outs <= 0) return;

    for (int c = ins; c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);          // hosts may leave garbage there

    spore::Params p;
    readParams (p);
    spore::HostClock clock;
    if (p.rateMode == spore::RateMode::Sync)
        if (auto* head = getPlayHead())
            if (const auto pos = head->getPosition())
            {
                if (const auto bpm = pos->getBpm()) clock.bpm = *bpm;
                if (const auto ppq = pos->getPpqPosition()) { clock.ppq = *ppq; clock.playing = pos->getIsPlaying(); }
            }

    inPeak.store (std::max (inPeak.load (std::memory_order_relaxed), ins > 0 ? buffer.getMagnitude (0, n) : 0.0f), std::memory_order_relaxed);

    // Channels: a mono input feeds both sides; a mono output gets the mean of both.
    constexpr int kMax = 256;
    float l[kMax], r[kMax];
    auto it = midi.cbegin();
    for (int at = 0; at < n;)
    {
        int end = std::min (n, at + kMax);
        for (; it != midi.cend(); ++it)
        {
            const auto e = *it;
            if (e.samplePosition > at) { end = std::min (end, e.samplePosition); break; }
            if (p.instrument) handleMidi (e.getMessage());
        }
        const int c = end - at;
        const float* a = buffer.getReadPointer (0, at);
        const float* b = ins > 1 ? buffer.getReadPointer (1, at) : a;
        if (ins > 0) { std::copy (a, a + c, l); std::copy (b, b + c, r); } else { std::fill (l, l + c, 0.0f); std::fill (r, r + c, 0.0f); }
        engine.process (l, r, l, r, c, p, clock);
        clock.ppq += clock.bpm / 60.0 * c / rate;
        if (outs > 1) { std::copy (l, l + c, buffer.getWritePointer (0, at)); std::copy (r, r + c, buffer.getWritePointer (1, at)); }
        else { float* o = buffer.getWritePointer (0, at); for (int i = 0; i < c; ++i) o[i] = 0.5f * (l[i] + r[i]); }
        at = end;
    }
    outPeak.store (std::max (outPeak.load (std::memory_order_relaxed), buffer.getMagnitude (0, n)), std::memory_order_relaxed);
}

juce::AudioProcessorEditor* SporeAudioProcessor::createEditor() { return new SporeEditor (*this); }

//======================================================================================================================
// frozen audio
void SporeAudioProcessor::installAudio (Audio a)
{
    engine.install (engine.makeContent (a.l.data(), a.r.data(), (int) a.l.size(), a.rate));
    restored = std::move (a);
    restoredValid = true;
}

bool SporeAudioProcessor::currentHeldAudio (Audio& a)
{
    if (! isFrozen()) return false;
    if (restoredValid) { a = restored; return ! a.empty(); }
    for (int i = 0; i < 40 && engine.heldCopyPending(); ++i) juce::Thread::sleep (10);      // the audio thread is just finishing its copy
    a.rate = rate;
    if (! engine.readHeld (a.l, a.r)) return false;
    const auto keep = (size_t) ((double) raw.buffer->load() * rate);                          // only what grains can reach
    if (a.l.size() > keep) { a.l.erase (a.l.begin(), a.l.end() - (std::ptrdiff_t) keep); a.r.erase (a.r.begin(), a.r.end() - (std::ptrdiff_t) keep); }
    return ! a.empty();
}

bool SporeAudioProcessor::loadFile (const juce::File& file)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (file));
    if (rd == nullptr || rd->sampleRate < 1000.0 || rd->numChannels < 1) return false;
    const int n = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (spore::kMaxBufferSec * rd->sampleRate));
    if (n < (int) (0.05 * rd->sampleRate)) return false;
    juce::AudioBuffer<float> b (2, n); b.clear();
    if (! rd->read (&b, 0, n, 0, true, true)) return false;
    Audio a; a.rate = rd->sampleRate;
    a.l.assign (b.getReadPointer (0), b.getReadPointer (0) + n); a.r.assign (b.getReadPointer (1), b.getReadPointer (1) + n);

    auto set = [this] (const char* id, float v) { auto* p = apvts.getParameter (id); p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (v)); p->endChangeGesture(); };
    set ("buffer", juce::jlimit (spore::kMinBufferSec, spore::kMaxBufferSec, (float) (n / rd->sampleRate)));
    set ("freeze", 1.0f);
    const juce::ScopedLock sl (stateLock);
    installAudio (std::move (a));
    return true;
}

bool SporeAudioProcessor::encode (const Audio& a, juce::MemoryBlock& out, float& scale)
{
    // 24-bit FLAC, normalised so that audio above 0 dBFS survives
    scale = 0.0f;
    for (size_t i = 0; i < a.l.size(); ++i) scale = std::max (scale, std::max (std::fabs (a.l[i]), std::fabs (a.r[i])));
    if (scale <= 0.0f) return false;
    juce::AudioBuffer<float> b (2, (int) a.l.size());
    for (int i = 0; i < b.getNumSamples(); ++i) { b.setSample (0, i, a.l[(size_t) i] / scale * 0.999f); b.setSample (1, i, a.r[(size_t) i] / scale * 0.999f); }
    scale /= 0.999f;
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::MemoryOutputStream> (out, false);
    auto w = juce::FlacAudioFormat().createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());       // the true rate is stored next to it
}

bool SporeAudioProcessor::decode (const void* data, size_t size, double rate, float scale, Audio& a)
{
    if (! (rate >= 1000.0 && rate <= 1.0e6) || ! std::isfinite (scale)) return false;
    std::unique_ptr<juce::AudioFormatReader> rd (juce::FlacAudioFormat().createReaderFor (new juce::MemoryInputStream (data, size, false), true));
    if (rd == nullptr || rd->lengthInSamples <= 0 || (double) rd->lengthInSamples > 11.0 * rate) return false;
    juce::AudioBuffer<float> b (2, (int) rd->lengthInSamples); b.clear();
    if (! rd->read (&b, 0, b.getNumSamples(), 0, true, true)) return false;
    b.applyGain (scale);
    a.rate = rate; a.l.assign (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples()); a.r.assign (b.getReadPointer (1), b.getReadPointer (1) + b.getNumSamples());
    return true;
}

//======================================================================================================================
// State: "SPR2", xml size, xml, flac size, sample rate, scale, flac. v1 states are plain JUCE xml.
void SporeAudioProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto tree = apvts.copyState();
    tree.setProperty ("version", 2, nullptr);
    juce::MemoryBlock xml, flac;
    if (auto x = tree.createXml()) copyXmlToBinary (*x, xml);

    const juce::ScopedLock sl (stateLock);
    Audio a; float scale = 0.0f;
    if (! currentHeldAudio (a) || ! encode (a, flac, scale)) flac.reset();

    juce::MemoryOutputStream o (dest, false);
    o.writeInt ((int) kMagic);
    o.writeInt ((int) xml.getSize()); o.write (xml.getData(), xml.getSize());
    o.writeInt ((int) flac.getSize()); o.writeDouble (a.rate); o.writeFloat (scale); o.write (flac.getData(), flac.getSize());
}

void SporeAudioProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size < 8) return;
    juce::MemoryInputStream in (data, (size_t) size, false);
    const bool v2 = (juce::uint32) in.readInt() == kMagic;
    const auto* bytes = static_cast<const char*> (data);
    std::unique_ptr<juce::XmlElement> xml;
    Audio audio;
    if (v2)
    {
        const int xs = in.readInt();
        if (xs <= 0 || xs > size - 8) return;
        xml = getXmlFromBinary (bytes + 8, xs);
        in.setPosition (8 + xs);
        if (in.getNumBytesRemaining() >= 16)
        {
            const int fs = in.readInt(); const double r = in.readDouble(); const float scale = in.readFloat();
            if (fs > 0 && fs <= in.getNumBytesRemaining()) decode (bytes + in.getPosition(), (size_t) fs, r, scale, audio);
        }
    }
    else xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return;

    auto tree = juce::ValueTree::fromXml (*xml);
    if (! v2)
    {
        // v1: density / size were 0..1, blur also controlled the pan and the read range, the output was always wet
        auto get = [&] (const char* id, float def) { const auto c = tree.getChildWithProperty ("id", id); return c.isValid() ? (float) c.getProperty ("value", def) : def; };
        auto set = [&] (const char* id, float v) { auto c = tree.getChildWithProperty ("id", id); if (! c.isValid()) { c = juce::ValueTree ("PARAM"); c.setProperty ("id", id, nullptr); tree.appendChild (c, nullptr); } c.setProperty ("value", v, nullptr); };
        const float blur = get ("blur", 0.3f);
        set ("density", grainCount (get ("density", 0.6f))); set ("size", grainMs (get ("size", 0.8f)));
        set ("spray", 30.0f + 800.0f * blur); set ("randompan", blur); set ("mix", 1.0f); set ("mode", 0.0f);
    }
    apvts.replaceState (tree);

    const juce::ScopedLock sl (stateLock);
    restoredValid = false;
    if (isFrozen() && ! audio.empty()) installAudio (std::move (audio));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SporeAudioProcessor(); }
