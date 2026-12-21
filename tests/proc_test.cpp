// Headless test of SporeAudioProcessor: layouts, parameters, v1 migration, frozen audio in the state, MIDI, files, real-time safety.
#include "../Source/PluginProcessor.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <thread>

static thread_local bool tCount = false;          // only allocations of the thread that runs processBlock count
static std::atomic<long> gAllocs { 0 };
void* operator new (std::size_t n) { if (tCount) ++gAllocs; if (void* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void* operator new[] (std::size_t n) { if (tCount) ++gAllocs; if (void* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { if (tCount && p != nullptr) ++gAllocs; std::free (p); }
void operator delete[] (void* p) noexcept { if (tCount && p != nullptr) ++gAllocs; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { if (tCount && p != nullptr) ++gAllocs; std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { if (tCount && p != nullptr) ++gAllocs; std::free (p); }

static int failures = 0;
static void check (const char* name, bool ok, const juce::String& extra = {}) { std::printf ("%s  %s  %s\n", ok ? "PASS" : "FAIL", name, extra.toRawUTF8()); if (! ok) ++failures; }

using Proc = SporeAudioProcessor;
static void setP (Proc& p, const char* id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); }

struct Rig
{
    Proc p; double sr, ph = 0; juce::AudioBuffer<float> b; juce::MidiBuffer m; std::vector<float> out;
    Rig (double r = 48000.0, int ins = 2, int outs = 2, int block = 512) : sr (r), b (std::max (ins, outs), block) { p.setPlayConfigDetails (ins, outs, r, block); p.prepareToPlay (r, block); }
    void run (double sec, double hz, float amp = 0.4f)          // hz 0 = silence; keeps the left output
    {
        out.clear();
        for (int k = 0, blocks = (int) (sec * sr / b.getNumSamples()); k < blocks; ++k)
        {
            b.clear(); if (hz > 0) for (int i = 0; i < b.getNumSamples(); ++i) { const float v = amp * (float) std::sin (ph); ph += juce::MathConstants<double>::twoPi * hz / sr; for (int c = 0; c < p.getTotalNumInputChannels(); ++c) b.setSample (c, i, v); }
            p.processBlock (b, m); m.clear(); out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
        }
    }
    double rms() const { double s = 0; const size_t a = out.size() / 2; for (size_t i = a; i < out.size(); ++i) s += (double) out[i] * out[i]; return std::sqrt (s / (double) (out.size() - a)); }
    double hz() const { int z = 0; const size_t a = out.size() / 2; for (size_t i = a; i + 1 < out.size(); ++i) z += (out[i] >= 0) != (out[i + 1] >= 0); return z * 0.5 * sr / (double) (out.size() - a); }
    void clean() { for (auto id : { "blur", "decay", "randompan" }) setP (p, id, 0); setP (p, "spray", 30); setP (p, "mix", 1); }
};
static juce::String num (double v, int d = 3) { return juce::String (v, d); }

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    {
        Proc p; auto lay = [&] (juce::AudioChannelSet i, juce::AudioChannelSet o) { juce::AudioProcessor::BusesLayout l; l.inputBuses.add (i); l.outputBuses.add (o); return p.isBusesLayoutSupported (l); };
        const auto mo = juce::AudioChannelSet::mono(), st = juce::AudioChannelSet::stereo();
        check ("layouts: mono, mono -> stereo, stereo", lay (mo, mo) && lay (mo, st) && lay (st, st) && ! lay (st, mo) && ! lay (st, juce::AudioChannelSet::create5point1()));
        check ("processing latency is zero", p.getLatencySamples() == 0);
        juce::String all; for (auto* q : p.getParameters()) all << q->getName (32) << "=" << q->getText (q->getValue(), 32) << "; "; std::printf ("     %s\n", all.toRawUTF8());
        bool round = true; for (auto* q : p.getParameters()) for (float v : { 0.0f, 0.31f, 0.77f, 1.0f }) { const float w = q->getValueForText (q->getText (v, 64)); if (std::fabs (w - v) > 0.06f && q->getNumSteps() > 100) { round = false; std::printf ("     %s: %f -> %s -> %f\n", q->getName (32).toRawUTF8(), v, q->getText (v, 64).toRawUTF8(), w); } }
        check ("typed values are understood", round);
    }
    for (int ins : { 1, 2 }) for (int outs : { 1, 2 }) { if (ins > outs) continue; Rig r (48000, ins, outs); r.clean(); r.run (2, 330); check ("texture comes out", r.rms() > 0.15 && std::fabs (r.hz() - 330) < 5, juce::String (ins) + " in, " + juce::String (outs) + " out: " + num (r.rms()) + ", " + num (r.hz(), 0) + " Hz"); }

    // a v1 project: plain JUCE xml with 0..1 values
    {
        juce::ValueTree t ("STATE"); auto add = [&] (const char* id, float v) { juce::ValueTree c ("PARAM"); c.setProperty ("id", id, nullptr); c.setProperty ("value", v, nullptr); t.appendChild (c, nullptr); };
        add ("density", 0.5f); add ("size", 0.5f); add ("blur", 0.6f); add ("decay", 0.4f); add ("freeze", 0.0f);
        juce::MemoryBlock mb; if (auto x = t.createXml()) juce::AudioProcessor::copyXmlToBinary (*x, mb); Proc p; p.setStateInformation (mb.getData(), (int) mb.getSize());
        check ("v1 project loads", std::fabs (p.value ("density") - 11.31f) < 0.1f && std::fabs (p.value ("size") - 70.7f) < 0.5f && p.value ("mix") == 1.0f && std::fabs (p.value ("spray") - 510) < 1 && std::fabs (p.value ("randompan") - 0.6f) < 0.01f, num (p.value ("density"), 1) + " grains, " + num (p.value ("size"), 1) + " ms");
        check ("v1 automation curves are unchanged", std::fabs (p.apvts.getParameter ("density")->getValue() - 0.5f) < 1e-3 && std::fabs (p.apvts.getParameter ("size")->getValue() - 0.5f) < 1e-3);
    }

    // frozen audio travels with the project
    juce::MemoryBlock saved;
    {
        Rig a; a.clean(); setP (a.p, "position", 0.4f); a.run (4, 440); setP (a.p, "freeze", 1); a.run (2, 0); const double before = a.rms();
        const auto t0 = juce::Time::getMillisecondCounterHiRes(); a.p.getStateInformation (saved); const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        check ("state contains the frozen sound", saved.getSize() > 50000, juce::String ((int) saved.getSize() / 1024) + " KB, " + num (ms, 0) + " ms");
        for (double sr : { 48000.0, 44100.0, 96000.0 }) for (int late = 0; late < 2; ++late)
        {
            Rig z (sr); if (late) { z.run (1, 1000); } else { z.p.releaseResources(); }
            Proc fresh; Proc& q = late ? z.p : fresh; q.setStateInformation (saved.getData(), (int) saved.getSize());
            if (late) { z.run (2, 0); check ("restored while running", std::fabs (z.hz() - 440) < 6 && std::fabs (z.rms() / before - 1) < 0.25, num (sr, 0) + " Hz: " + num (z.hz(), 1) + " Hz, level " + num (z.rms()) + " / " + num (before)); }
            else
            {
                fresh.setPlayConfigDetails (2, 2, sr, 512); fresh.prepareToPlay (sr, 512); juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer m; std::vector<float> o;
                for (int k = 0; k < (int) (2 * sr / 512); ++k) { b.clear(); fresh.processBlock (b, m); o.insert (o.end(), b.getReadPointer (0), b.getReadPointer (0) + 512); }
                z.out = o; check ("reopened project plays the frozen sound", std::fabs (z.hz() - 440) < 6 && std::fabs (z.rms() / before - 1) < 0.25, num (sr, 0) + " Hz: " + num (z.hz(), 1) + " Hz, level " + num (z.rms()));
                juce::MemoryBlock again; fresh.getStateInformation (again); check ("saving it again keeps the sound", again.getSize() > 50000);
            }
        }
        // the host changes the sample rate / restarts the engine while frozen
        a.p.prepareToPlay (48000, 512); a.run (1, 0); const bool same = a.rms() > 0.1; a.p.setPlayConfigDetails (2, 2, 44100, 512); a.p.prepareToPlay (44100, 512); a.sr = 44100; a.run (1, 0);
        check ("Freeze survives a restart and a sample rate change", same && a.rms() > 0.1 && std::fabs (a.hz() - 440) < 6, num (a.hz(), 1) + " Hz");
        // releasing Freeze: the old sound must not come back with the next save
        setP (a.p, "freeze", 0); a.run (5, 880); setP (a.p, "freeze", 1); a.run (1, 0); juce::MemoryBlock mb; a.p.getStateInformation (mb); Rig y; y.p.setStateInformation (mb.getData(), (int) mb.getSize()); y.run (2, 0); check ("a new Freeze replaces the stored sound", std::fabs (y.hz() - 880) < 8, num (y.hz(), 1) + " Hz");
    }
    // damaged states
    {
        Proc p; setP (p, "density", 30); std::mt19937 g (9); p.setStateInformation ("garbage!", 8); bool ok = std::fabs (p.value ("density") - 30) < 0.1f;
        for (int k = 0; k < 60; ++k) { juce::MemoryBlock c (saved); if (k % 2) c.setSize (g() % c.getSize()); else for (int j = 0; j < 40; ++j) static_cast<char*> (c.getData())[(k < 30 ? g() % 64 : g() % c.getSize())] = (char) g(); p.setStateInformation (c.getData(), (int) c.getSize()); }
        Rig r; check ("damaged states neither crash nor hang", ok);
    }

    // MIDI
    {
        Rig r; r.clean(); setP (r.p, "mode", 1); r.run (3, 500); check ("MIDI mode is silent without notes", r.rms() < 1e-6); setP (r.p, "freeze", 1); r.run (0.5, 0);
        r.m.addEvent (juce::MidiMessage::noteOn (1, 72, 0.8f), 100); r.run (2, 0); check ("C5 plays an octave up", std::fabs (r.hz() - 1000) < 15 && r.rms() > 0.05, num (r.hz(), 0) + " Hz"); r.m.addEvent (juce::MidiMessage::noteOff (1, 72), 0); r.run (2, 0); check ("note off", r.rms() < 1e-4);
        // sample accurate: the first sound comes after the event, inside the same block
        r.m.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 400); r.run (0.011, 0); size_t i = 0; while (i < r.out.size() && r.out[i] == 0.0f) ++i; check ("notes start inside the block", i >= 400 && i < 512, juce::String ((int) i));
    }
    // audio file
    {
        const auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("spore_test", ".wav"); juce::AudioBuffer<float> b (1, 44100); for (int i = 0; i < 44100; ++i) b.setSample (0, i, 0.5f * (float) std::sin (i * juce::MathConstants<double>::twoPi * 700 / 44100));
        { std::unique_ptr<juce::OutputStream> os = f.createOutputStream(); if (auto w = juce::WavAudioFormat().createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (44100).withNumChannels (1).withBitsPerSample (16))) w->writeFromAudioSampleBuffer (b, 0, 44100); }
        Rig r; r.clean(); const bool ok = r.p.loadFile (f); r.run (2, 0); check ("a dropped audio file is loaded and frozen", ok && r.p.isFrozen() && std::fabs (r.hz() - 700) < 8, num (r.hz(), 0) + " Hz"); f.deleteFile();
    }

    // real-time safety: no heap use inside processBlock while parameters, notes and states change - the states from another thread
    {
        Rig r (48000, 2, 2, 256); std::mt19937 g (5); std::atomic<bool> stop { false }; long calls = 0; bool finite = true; std::atomic<int> saves { 0 };
        juce::MemoryBlock c; std::thread host ([&] { while (! stop) { juce::MemoryBlock mb; r.p.getStateInformation (mb); if (++saves % 3 == 0) r.p.setStateInformation (saved.getData(), (int) saved.getSize()); juce::Thread::sleep (3); } });
        const auto& ps = r.p.getParameters();
        const auto end = juce::Time::getMillisecondCounter() + 6000;
        while (juce::Time::getMillisecondCounter() < end)
        {
            for (int i = 0; i < 256; ++i) for (int ch = 0; ch < 2; ++ch) r.b.setSample (ch, i, (float) (g() % 2000) / 2500.0f - 0.4f);
            if (calls % 10 == 0) for (int k = 0; k < 4; ++k) ps[(int) (g() % (unsigned) ps.size())]->setValueNotifyingHost ((float) (g() % 1000) / 999.0f);
            setP (r.p, "gain", 0); setP (r.p, "mix", 1);
            r.m.clear(); if (calls % 7 == 0) r.m.addEvent (juce::MidiMessage::noteOn (1, 40 + (int) (g() % 40), 0.7f), (int) (g() % 256)); if (calls % 9 == 0) r.m.addEvent (juce::MidiMessage::allNotesOff (1), 3);
            tCount = true; r.p.processBlock (r.b, r.m); tCount = false; ++calls;
            for (int i = 0; i < 256; ++i) if (! (std::fabs (r.b.getSample (0, i)) <= 1.42f)) finite = false;
        }
        stop = true; host.join();
        check ("no heap use in processBlock", gAllocs.load() == 0, juce::String (calls) + " blocks, " + juce::String (saves.load()) + " saves / loads meanwhile, allocations: " + juce::String ((int) gAllocs.load())); check ("output stays finite and bounded meanwhile", finite);
    }
    std::printf ("%s (%d failures)\n", failures ? "SOME TESTS FAILED" : "ALL TESTS PASSED", failures);
    return failures ? 1 : 0;
}
