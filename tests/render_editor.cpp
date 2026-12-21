// Renders the Spore window to PNGs (headless).  usage: render_editor <outdir>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <cstdio>
#include <random>

static void shot (SporeEditor& ed, const juce::File& f, float scale)
{
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    juce::Image img = ed.createComponentSnapshot (ed.getLocalBounds(), true, scale);
    const double first = juce::Time::getMillisecondCounterHiRes() - t0;
    const auto t1 = juce::Time::getMillisecondCounterHiRes(); ed.createComponentSnapshot (ed.getLocalBounds(), true, scale); const double again = juce::Time::getMillisecondCounterHiRes() - t1;
    f.deleteFile(); juce::FileOutputStream out (f); juce::PNGImageFormat().writeImageToStream (img, out);
    std::printf ("%s  %d x %d  first paint %.0f ms, repaint of everything %.0f ms\n", f.getFileName().toRawUTF8(), img.getWidth(), img.getHeight(), first, again);
}

static void run (SporeEditor& ed, SporeAudioProcessor& p, float seconds, bool silent = false)
{
    static std::mt19937 rng (11); static double phase = 0.0; static int n = 0;
    juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer m; std::normal_distribution<float> nd (0.0f, 1.0f);
    for (int f = 0; f < (int) (seconds * 30.0f); ++f)
    {
        for (int blk = 0; blk < 3; ++blk)
        {
            for (int i = 0; i < 512; ++i, ++n)
            {
                const float e = 0.25f + 0.75f * std::exp (-(float) (n % 26000) / 9000.0f) * (0.6f + 0.4f * (float) std::sin (n * 0.00004));
                const float v = silent ? 0.0f : e * (0.30f * ((float) std::sin (phase) + 0.5f * (float) std::sin (phase * 2.01) + 0.3f * (float) std::sin (phase * 3.02)) + 0.03f * nd (rng));
                phase += juce::MathConstants<double>::twoPi * 196.0 / 48000.0; b.setSample (0, i, v); b.setSample (1, i, v);
            }
            p.processBlock (b, m);
        }
        ed.advanceAnimation (1.0f / 30.0f);
    }
}

int main (int argc, char** argv)
{
    if (argc < 2) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    SporeAudioProcessor proc; proc.setPlayConfigDetails (2, 2, 48000.0, 512); proc.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> base (proc.createEditor());
    auto& ed = *dynamic_cast<SporeEditor*> (base.get()); const juce::File dir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    ed.setSize (1040, 660); run (ed, proc, 0.3f, true); shot (ed, dir.getChildFile ("1_idle.png"), 1.0f);
    run (ed, proc, 5.0f); shot (ed, dir.getChildFile ("2_playing.png"), 1.5f);
    proc.apvts.getParameter ("freeze")->setValueNotifyingHost (1.0f); proc.apvts.getParameter ("position")->setValueNotifyingHost (0.45f);
    run (ed, proc, 2.0f, true); ed.setAdvanced (true); run (ed, proc, 0.2f, true); shot (ed, dir.getChildFile ("3_frozen_open.png"), 1.5f);
    ed.setAdvanced (false); ed.setSize (624, 396); shot (ed, dir.getChildFile ("4_small.png"), 1.0f);
    return 0;
}
