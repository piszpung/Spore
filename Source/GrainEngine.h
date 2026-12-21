// Spore v2 - live granular engine (header-only, no JUCE; process() never allocates, locks or blocks).
//
//  capture    the input is written into a ring buffer. Grains only ever look at the "window": the newest `bufferSec`
//             seconds of it. Position 0 = the newest place a grain can read, 1 = the oldest one in the window.
//  freeze     holds the window. Recording goes on for a moment behind the held window ("tail"), so grains that were
//             reading close to the write head finish on real audio, and recording always stops / resumes with a short fade.
//  scheduler  Auto: `density` grains overlap, triggers follow from density and size.
//             Free / Sync: triggers follow the rate (Hz or note division); every trigger starts as many grains as are
//             needed to reach `density` simultaneous ones (at least one).
//  grains     windowed-sinc reading with a band limit that follows the pitch (no aliasing when pitched up), attack / release
//             envelope, optional reverse, own filter ("decay"). All grain settings are latched when the grain starts, so
//             moving a control can not click.
//  voices     in instrument mode every MIDI note owns a scheduler, a pitch and an amplitude envelope.
//
//  Latency: the dry path and the engine have no processing latency. What is heard as delay is the lookback: a grain has to
//  start far enough behind "now" not to overtake the write head. lowLatency reduces that to the physical minimum
//  (about 10 samples, plus (ratio - 1) * grain length for grains that are pitched up).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64)
 #include <emmintrin.h>
 #define SPORE_SSE 1
#elif defined(__ARM_NEON) || defined(__aarch64__)
 #include <arm_neon.h>
 #define SPORE_NEON 1
#endif

namespace spore
{
constexpr double kPi = 3.14159265358979323846;
constexpr float kMaxBufferSec = 10.0f, kMinBufferSec = 0.5f;

struct Rng
{
    uint32_t s = 0x1234567u;
    explicit Rng (uint32_t seed = 1) : s (seed ? seed : 1u) {}
    uint32_t bits() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float next() { return (float) (bits() >> 8) * (1.0f / 16777216.0f); }       // [0,1)
    float range (float a, float b) { return a + (b - a) * next(); }
    float bi() { return next() * 2.0f - 1.0f; }
};

enum class RateMode { Auto, Free, Sync };
enum class BlurMode { Harmonic, Detune, Free };

struct Params
{
    bool  instrument = false;
    // buffer
    float position = 0.0f;      // 0 newest .. 1 oldest
    float scan = 0.0f;          // speed through the window, 1 = original speed forwards
    float bufferSec = 4.0f;
    bool  freeze = false;
    bool  lowLatency = false;
    // grain
    float sizeMs = 230.0f;
    float density = 16.0f;      // simultaneous grains
    RateMode rateMode = RateMode::Auto;
    float rateHz = 8.0f;
    float beats = 0.25f;        // Sync: quarter notes per trigger
    float attack = 0.5f, release = 0.5f;      // share of the grain length
    // pitch
    float semis = 0.0f, cents = 0.0f;
    int   scale = 0, root = 0;
    // texture
    float sprayMs = 270.0f, jitter = 0.5f, blur = 0.2f, reverse = 0.0f, decay = 0.2f;
    BlurMode blurMode = BlurMode::Harmonic;
    // stereo
    float spread = 0.0f, width = 1.0f, randomPan = 0.3f;
    // output
    float mix = 1.0f, gain = 1.0f;
    // note envelope (instrument mode)
    float noteAttackMs = 10.0f, noteReleaseMs = 300.0f;
};

struct HostClock { bool playing = false; double ppq = 0.0, bpm = 120.0; };

// ---- musical scales: bit n set = n semitones above the root belongs to the scale ----
struct Scale { const char* name; uint16_t mask; };
inline constexpr Scale kScales[] = {
    { "Off", 0 }, { "Chromatic", 0xFFF }, { "Major", 0xAB5 }, { "Minor", 0x5AD }, { "Dorian", 0x6AD },
    { "Pentatonic major", 0x295 }, { "Pentatonic minor", 0x4A9 }, { "Fifths", 0x081 }, { "Octaves", 0x001 } };
inline constexpr int kNumScales = (int) (sizeof (kScales) / sizeof (kScales[0]));

// nearest scale tone; `st` is relative to the root (ties go down)
inline float snapToScale (float st, int scale)
{
    if (scale <= 0 || scale >= kNumScales) return st;
    const int base = (int) std::floor (st);
    float best = st, bd = 1e9f;
    for (int n = base - 12; n <= base + 13; ++n)
    {
        const int pc = ((n % 12) + 12) % 12;
        if (! (kScales[scale].mask & (1u << pc))) continue;
        const float d = std::fabs ((float) n - st);
        if (d < bd - 1e-4f) { bd = d; best = (float) n; }
    }
    return best;
}

inline float blurDetuneCents (float b, BlurMode m) { return m == BlurMode::Free ? 1200.0f * b : m == BlurMode::Detune ? 50.0f * b : 22.0f * b; }

struct VizGrain { float pan = 0.0f, place = 0.0f, env = 0.0f; };    // pan -1..1, place 0 oldest .. 1 newest

class Engine
{
public:
    static constexpr int kMaxGrains = 256, kMaxVoices = 16, kChunk = 32, kViz = 64;
    static constexpr int kPeaks = 8192;                 // 2.5 ms each

    // a complete replacement for the ring buffer, built outside the audio thread
    struct Content { std::vector<float> l, r, peaks; int64_t head = 0; };

    ~Engine() { delete pending.exchange (nullptr); delete trash.exchange (nullptr); }

    //==================================================================================================================
    // not real-time: call while process() is not running
    void prepare (double sampleRate, uint32_t seed = 0xC0FFEEu)
    {
        sr = sampleRate;
        int len = 1;
        while ((double) len < ((double) kMaxBufferSec + 2.5) * sr) len <<= 1;     // window + tail + the longest delayed grain
        cap = len; mask = len - 1;
        bufL.assign ((size_t) (cap + kTaps), 0.0f);      // the first kTaps samples are mirrored at the end
        bufR.assign ((size_t) (cap + kTaps), 0.0f);
        const size_t snapSize = (size_t) (kMaxBufferSec * sr) + 1;
        snapL.assign (snapSize, 0.0f); snapR.assign (snapSize, 0.0f);
        slice = std::max (1, (int) std::lround (sr * 0.0025));
        for (int i = 0; i <= kTable; ++i) rise[(size_t) i] = 0.5f - 0.5f * (float) std::cos (kPi * (double) i / (double) kTable);
        rise[kTable + 1] = 1.0f;
        buildSinc();
        seedValue = seed;
        aPow = 1.0f - (float) std::exp (-1.0 / (0.08 * sr));
        aFast = 1.0f - (float) std::exp (-1.0 / (0.004 * sr));
        aGain = 1.0f - (float) std::exp (-1.0 / (0.05 * sr));
        aSmooth = 1.0f - (float) std::exp (-1.0 / (0.015 * sr));
        reset();
    }

    void reset()
    {
        std::fill (bufL.begin(), bufL.end(), 0.0f);
        std::fill (bufR.begin(), bufR.end(), 0.0f);
        for (auto& p : peaks) p.store (0.0f, std::memory_order_relaxed);
        delete pending.exchange (nullptr); delete trash.exchange (nullptr);
        head = heldHead = 0; written = 0; peakAcc = 0.0f;
        held = armed = false; heard = 0; tailLeft = 0; writeGain = 1.0f;
        snapState = 0; snapWanted = false;
        resetPlayback();
    }

    // stops grains and notes but keeps the captured audio
    void resetPlayback()
    {
        rng = Rng (seedValue);
        main = Sched(); scanOff = 0.0; bend = 0.0f; sustain = false; first = true;
        std::fill (hist.begin(), hist.end(), 0.0f); histPos = 0; refS = outS = refF = outF = 0.0f; agc = 1.0f;
        for (auto& g : grains) g.active = false;
        for (auto& v : voices) v = Voice();
        publish();
    }

    double sampleRate() const { return sr; }

    // builds ring-buffer content from audio at any sample rate (any thread that may allocate; not while prepare() runs)
    std::unique_ptr<Content> makeContent (const float* l, const float* r, int n, double srcRate) const
    {
        auto c = std::make_unique<Content>();
        c->l.assign ((size_t) (cap + kTaps), 0.0f); c->r.assign ((size_t) (cap + kTaps), 0.0f); c->peaks.assign (kPeaks, 0.0f);
        const double ratio = srcRate / sr;
        const int m = (int) std::min ((double) kMaxBufferSec * sr, std::floor ((double) n / ratio));
        const int skip = n - (int) std::floor (m * ratio);                       // keep the newest part
        const int edge = std::min (m / 2, (int) (0.003 * sr));
        for (int i = 0; i < m; ++i)
        {
            float vl, vr;
            if (std::fabs (ratio - 1.0) < 1e-9) { vl = l[skip + i]; vr = r[skip + i]; }
            else resampleAt (l, r, n, (double) skip + i * ratio, ratio, vl, vr);
            const float e = edge <= 0 ? 1.0f : std::min (1.0f, std::min ((float) i, (float) (m - 1 - i)) / (float) edge);
            c->l[(size_t) i] = std::isfinite (vl) ? vl * e : 0.0f;
            c->r[(size_t) i] = std::isfinite (vr) ? vr * e : 0.0f;
            auto& pk = c->peaks[(size_t) ((i / slice) % kPeaks)];
            pk = std::max (pk, std::max (std::fabs (c->l[(size_t) i]), std::fabs (c->r[(size_t) i])));
        }
        for (int i = 0; i < kTaps; ++i) { c->l[(size_t) (cap + i)] = c->l[(size_t) i]; c->r[(size_t) (cap + i)] = c->r[(size_t) i]; }
        c->head = m;
        return c;
    }

    // hands content to the audio thread, which fades the playing grains out and swaps it in (any non-audio thread)
    void install (std::unique_ptr<Content> c) { delete pending.exchange (c.release(), std::memory_order_acq_rel); delete trash.exchange (nullptr, std::memory_order_acq_rel); }

    // copy of the held window, newest sample last. Returns false when nothing is held (or the copy is not finished yet).
    bool readHeld (std::vector<float>& l, std::vector<float>& r, uint32_t* generation = nullptr)
    {
        int want = 2;
        if (! snapState.compare_exchange_strong (want, 3, std::memory_order_acq_rel)) return false;
        l.assign (snapL.begin(), snapL.begin() + snapLen); r.assign (snapR.begin(), snapR.begin() + snapLen);
        if (generation != nullptr) *generation = snapGen;
        snapState.store (2, std::memory_order_release);
        return true;
    }
    bool heldCopyPending() const { return snapState.load (std::memory_order_acquire) == 1; }

    // same, straight from the ring buffer: only while process() is not running
    bool readHeldOffline (std::vector<float>& l, std::vector<float>& r) const
    {
        if (const auto* p = pending.load()) { l.assign (p->l.begin(), p->l.begin() + p->head); r.assign (p->r.begin(), p->r.begin() + p->head); return p->head > 0; }
        if (! held) return false;
        const int n = heldLength();
        l.resize ((size_t) n); r.resize ((size_t) n);
        for (int i = 0; i < n; ++i) { const auto k = (size_t) ((heldHead - n + i) & mask); l[(size_t) i] = bufL[k]; r[(size_t) i] = bufR[k]; }
        return n > 0;
    }

    //==================================================================================================================
    // MIDI (audio thread, between process() calls)
    void noteOn (int note, float velocity)
    {
        for (auto& v : voices) if (v.stage != Off && v.stage != Release && v.note == note) v.stage = Release;
        int pick = -1; uint64_t oldest = ~0ull;
        for (int i = 0; i < kMaxVoices; ++i) if (voices[(size_t) i].stage == Off) { pick = i; break; }
        if (pick < 0) for (int i = 0; i < kMaxVoices; ++i) if (voices[(size_t) i].stage == Release && voices[(size_t) i].born < oldest) { oldest = voices[(size_t) i].born; pick = i; }
        if (pick < 0) for (int i = 0; i < kMaxVoices; ++i) if (voices[(size_t) i].born < oldest) { oldest = voices[(size_t) i].born; pick = i; }
        auto& v = voices[(size_t) pick];
        for (auto& g : grains) if (g.active && g.voice == pick) { g.voice = -1; g.gain *= v.env * v.vel; g.ref *= sq (v.env * v.vel); kill (g); }   // stolen: 5 ms fade
        v = Voice(); v.note = note; v.vel = 0.25f + 0.75f * std::clamp (velocity, 0.0f, 1.0f); v.stage = Attack; v.born = ++births;
    }
    void noteOff (int note)
    {
        for (auto& v : voices) if (v.note == note && (v.stage == Attack || v.stage == Hold)) { if (sustain) v.pedal = true; else v.stage = Release; }
    }
    void setSustain (bool on)
    {
        sustain = on;
        if (! on) for (auto& v : voices) if (v.pedal) { v.pedal = false; if (v.stage != Off) v.stage = Release; }
    }
    void setBend (float semitones) { bend = semitones; }
    void allNotesOff() { sustain = false; for (auto& v : voices) if (v.stage != Off) { v.pedal = false; v.stage = Release; } }
    int activeVoices() const { int c = 0; for (const auto& v : voices) c += v.stage != Off ? 1 : 0; return c; }

    //==================================================================================================================
    // in and out may be the same arrays
    void process (const float* inL, const float* inR, float* outL, float* outR, int n, const Params& p, const HostClock& clock = {})
    {
        if (first) { sMix = p.mix; sGain = p.gain; sWidth = p.width; first = false; }
        updateFreeze (p);
        updateSnapshot (n);
        const bool swapping = updateInstall();
        if (! p.instrument) { for (auto& v : voices) if (v.stage != Off) v.stage = Release; }

        double syncInc = 0.0;
        if (p.rateMode == RateMode::Sync)
        {
            syncInc = std::max (1.0, clock.bpm) / 60.0 / sr / std::max (0.01, (double) p.beats);
            if (clock.playing && ! p.instrument)
            {
                const double want = clock.ppq / std::max (0.01, (double) p.beats);
                // follow the host grid; a jump (loop, relocation) re-reads it
                if (std::fabs (want - main.phase) > 1e-6) { if (std::fabs (want - main.phase) > 0.02) main.index = (int64_t) std::floor (want - 1e-6); main.phase = want; }
            }
        }

        for (int done = 0; done < n;)
        {
            const int c = std::min (kChunk, n - done);
            const float* xl = inL + done; const float* xr = inR + done;
            float dryL[kChunk], dryR[kChunk];
            for (int i = 0; i < c; ++i) { dryL[i] = std::isfinite (xl[i]) ? xl[i] : 0.0f; dryR[i] = std::isfinite (xr[i]) ? xr[i] : 0.0f; }
            record (dryL, dryR, c, p);

            updateScan (p, c);
            runVoices (p, c);
            if (! swapping) schedule (p, c, syncInc);

            float wl[kChunk] = {}, wr[kChunk] = {}, ref[kChunk] = {};
            for (auto& g : grains) if (g.active) render (g, wl, wr, ref, c);
            for (int i = 0; i < kMaxVoices; ++i)
            {
                auto& v = voices[(size_t) i];
                if (v.stage == Release && v.env < 1.0e-4f) { v.stage = Off; for (auto& g : grains) if (g.voice == i) g.active = false; }
            }

            for (int i = 0; i < c; ++i)
            {
                // Aligned grains add up coherently, louder than the random-phase estimate behind the per-grain gain. A slow
                // follower keeps the texture at the loudness of the material it is made from.
                refS += aPow * (ref[i] - refS);
                outS += aPow * (wl[i] * wl[i] + wr[i] * wr[i] - outS);
                // A second, fast follower only pulls down: aligned grains that set in after a gap would overshoot otherwise.
                refF += aFast * (ref[i] - refF);
                outF += aFast * (wl[i] * wl[i] + wr[i] * wr[i] - outF);
                if (refS > 1e-9f && outS > 1e-9f)
                {
                    float want = std::sqrt (refS / outS);
                    if (outF > 1e-9f) want = std::min (want, 1.4f * std::sqrt (refF / outF));
                    want = std::clamp (want, 0.06f, 1.5f);
                    agc += (want < agc ? aFast : aGain) * (want - agc);
                }
                float l = wl[i] * agc, r = wr[i] * agc;
                hist[(size_t) (histPos++ & kHistMask)] = 0.5f * (l + r);

                sMix += aSmooth * (p.mix - sMix); sGain += aSmooth * (p.gain - sGain); sWidth += aSmooth * (p.width - sWidth);
                const float m = 0.5f * (l + r), s = 0.5f * (l - r) * sWidth;
                l = softClip (m + s); r = softClip (m - s);                       // only the wet path is limited: dry stays untouched
                float gd, gw; mixGains (sMix, gd, gw);
                outL[done + i] = (dryL[i] * gd + l * gw) * sGain;
                outR[done + i] = (dryR[i] * gd + r * gw) * sGain;
            }
            done += c;
        }
        // values that decay towards zero must not get stuck as denormals
        if (refS < 1e-15f) refS = 0.0f;
        if (outS < 1e-15f) outS = 0.0f;
        if (refF < 1e-15f) refF = 0.0f;
        if (outF < 1e-15f) outF = 0.0f;
        winNow = window (p);
        publish();
    }

    // equal power between, exactly dry / wet at the ends
    static void mixGains (float mix, float& dry, float& wet)
    {
        if (mix <= 1e-4f) { dry = 1.0f; wet = 0.0f; return; }
        if (mix >= 0.9999f) { dry = 0.0f; wet = 1.0f; return; }
        dry = std::cos (mix * (float) (kPi / 2.0)); wet = std::sin (mix * (float) (kPi / 2.0));
    }

    int activeGrains() const { int c = 0; for (const auto& g : grains) c += g.active && g.delay <= 0 ? 1 : 0; return c; }
    bool isHeld() const { return held; }

    //==================================================================================================================
    // display data: lock-free, any thread
    struct View
    {
        int numGrains = 0; std::array<VizGrain, kViz> grains;
        float windowSec = 0.0f, lookbackMs = 0.0f, playhead = 1.0f; bool held = false, armed = false;
    };
    void getView (View& v) const
    {
        const auto rl = std::memory_order_relaxed;
        v.numGrains = std::clamp (vCount.load (rl), 0, kViz);
        for (int i = 0; i < v.numGrains; ++i) v.grains[(size_t) i] = { vPan[(size_t) i].load (rl), vPlace[(size_t) i].load (rl), vEnv[(size_t) i].load (rl) };
        v.windowSec = vWin.load (rl); v.lookbackMs = vLook.load (rl); v.playhead = vPlay.load (rl); v.held = vHeld.load (rl); v.armed = vArmed.load (rl);
    }
    // n peak values across the window, oldest first
    void getWaveform (float* out, int n) const
    {
        const int64_t h = vHead.load (std::memory_order_relaxed);
        const double w = (double) vWin.load (std::memory_order_relaxed) * sr / slice, h0 = (double) h / slice;
        for (int i = 0; i < n; ++i)
        {
            const auto a = (int64_t) std::floor (h0 - w + w * i / n), b = std::max (a + 1, (int64_t) std::floor (h0 - w + w * (i + 1) / n));
            float m = 0.0f;
            for (auto k = a; k < b; ++k) if (k >= 0) m = std::max (m, peaks[(size_t) (k & (kPeaks - 1))].load (std::memory_order_relaxed));
            out[i] = m;
        }
    }

private:
    static constexpr int kTable = 512, kTaps = 64, kPhases = 128, kBanks = 7, kHistMask = 8191;
    static constexpr int kBankTaps[kBanks] = { 16, 24, 32, 48, 64, 64, 64 };      // the steeper the band limit, the longer the kernel
    enum Stage { Off, Attack, Hold, Release };

    struct Sched { double countdown = 0.0, phase = 0.0; int64_t index = -1; };
    struct Voice { Stage stage = Off; int note = 60; float vel = 1.0f, env = 0.0f; bool pedal = false; uint64_t born = 0; Sched sched; float ramp[kChunk] = {}; };
    struct Grain
    {
        bool active = false, filt = false, hp = false, dying = false;
        int voice = -1, delay = 0, age = 0, len = 1, bank = 0;
        double pos = 0.0, rate = 1.0;
        float invA = 1.0f, invR = 1.0f, relAt = 1.0f, damp = 1.0f, dampMul = 1.0f, dead = 1.0f;
        float gL = 1.0f, gR = 1.0f, gain = 1.0f, ref = 1.0f, env = 0.0f, pan = 0.0f;
        float lf0 = 0.0f, dlf = 0.0f, qMax = 0.707f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, k = 1.4f;
        float s1L = 0.0f, s2L = 0.0f, s1R = 0.0f, s2R = 0.0f;
    };

    static float sq (float x) { return x * x; }
    static void kill (Grain& g) { g.dying = true; }

    //==================================================================================================================
    // capture
    void record (const float* l, const float* r, int n, const Params& p)
    {
        if (held && tailLeft <= 0) return;
        const float step = (float) (1.0 / (0.005 * sr));
        for (int i = 0; i < n; ++i)
        {
            if (held)
            {
                if (tailLeft <= 0) break;
                --tailLeft;
                writeGain = std::min (writeGain, (float) tailLeft * step);
            }
            else writeGain = std::min (1.0f, writeGain + step);
            const float a = l[i] * writeGain, b = r[i] * writeGain;
            const auto k = (size_t) (head & mask);
            bufL[k] = a; bufR[k] = b;
            if (k < (size_t) kTaps) { bufL[k + (size_t) cap] = a; bufR[k + (size_t) cap] = b; }
            const float pk = std::max (std::fabs (a), std::fabs (b));
            peakAcc = std::max (peakAcc, pk);
            if ((heard > 0 || pk > 0.001f) && heard < INT64_MAX) ++heard;
            peaks[(size_t) ((head / slice) & (kPeaks - 1))].store (peakAcc, std::memory_order_relaxed);
            ++head; ++written;
            if (head % slice == 0) peakAcc = 0.0f;
        }
        if (armed && (double) heard >= (double) p.bufferSec * sr) hold();
    }

    void hold()
    {
        armed = false; held = true; heldHead = head;
        tailLeft = (int) (0.55 * sr);                 // longer than the longest grain
        snapWanted = true;
    }

    void updateFreeze (const Params& p)
    {
        if (p.freeze && ! held && ! armed)
        {
            // Freeze with nothing captured yet (e.g. an old project): wait for sound, fill the window, then hold it.
            if (heard == 0) armed = true; else hold();
        }
        else if (! p.freeze)
        {
            armed = false;
            if (held)
            {
                held = false; tailLeft = 0; snapWanted = false;
                int s = 2;
                if (! snapState.compare_exchange_strong (s, 0) && s == 1) snapState.store (0);
            }
        }
    }

    int heldLength() const { return (int) std::min<int64_t> (written - (head - heldHead), (int64_t) (kMaxBufferSec * sr)); }

    // copies the held window, a piece per block, to memory that other threads may read
    void updateSnapshot (int n)
    {
        if (snapWanted)
        {
            int s = 0;
            bool ok = snapState.compare_exchange_strong (s, 1, std::memory_order_acq_rel);
            if (! ok && s == 2) ok = snapState.compare_exchange_strong (s, 1, std::memory_order_acq_rel);
            if (! ok && s == 1) ok = true;
            if (ok) { snapWanted = false; snapPos = 0; snapLen = std::max (0, heldLength()); }
        }
        if (snapState.load (std::memory_order_relaxed) != 1) return;
        const int todo = std::min (snapLen - snapPos, std::max (8192, n * 16));
        for (int i = 0; i < todo; ++i)
        {
            const auto k = (size_t) ((heldHead - snapLen + snapPos + i) & mask);
            snapL[(size_t) (snapPos + i)] = bufL[k]; snapR[(size_t) (snapPos + i)] = bufR[k];
        }
        snapPos += todo;
        if (snapPos >= snapLen) { ++snapGen; snapState.store (snapLen > 0 ? 2 : 0, std::memory_order_release); }
    }

    // returns true while new content waits for the playing grains to fade out
    bool updateInstall()
    {
        if (pending.load (std::memory_order_acquire) == nullptr || trash.load (std::memory_order_acquire) != nullptr) return false;
        bool any = false;
        for (auto& g : grains) if (g.active) { if (g.delay > 0) g.active = false; else { kill (g); any = true; } }
        if (any) return true;
        auto* c = pending.exchange (nullptr, std::memory_order_acq_rel);
        if (c == nullptr) return false;
        if ((int64_t) c->l.size() == cap + kTaps)
        {
            bufL.swap (c->l); bufR.swap (c->r);
            for (int i = 0; i < kPeaks; ++i) peaks[(size_t) i].store (c->peaks[(size_t) i], std::memory_order_relaxed);
            head = heldHead = written = heard = c->head;
            held = true; armed = false; tailLeft = 0; writeGain = 0.0f; peakAcc = 0.0f; scanOff = 0.0; snapWanted = true;
        }
        trash.store (c, std::memory_order_release);           // freed by the next install() / reset()
        return false;
    }

    // length of the readable window in samples
    double window (const Params& p) const
    {
        const double have = (double) (held ? written - (head - heldHead) : written);
        return std::max (0.1 * sr, std::min ((double) std::clamp (p.bufferSec, kMinBufferSec, kMaxBufferSec) * sr, have));
    }

    void updateScan (const Params& p, int n)
    {
        if (std::fabs (p.scan) < 0.005f) { scanOff = 0.0; return; }        // no scan: Position is exact again
        scanOff += (double) p.scan * n / window (p);
        scanOff -= std::floor (scanOff);
    }
    double place (const Params& p) const                    // 0 newest .. 1 oldest, with scan
    {
        double x = std::clamp ((double) p.position, 0.0, 1.0);
        if (scanOff != 0.0) { x -= scanOff; x -= std::floor (x); }
        return x;
    }

    //==================================================================================================================
    // voices and scheduling
    void runVoices (const Params& p, int n)
    {
        const float up = (float) (1.0 / (std::max (1.0, (double) p.noteAttackMs) * 0.001 * sr));
        const float dn = (float) std::exp (-5.0 / (std::max (5.0, (double) p.noteReleaseMs) * 0.001 * sr));
        for (auto& v : voices)
        {
            if (v.stage == Off) continue;
            for (int i = 0; i < n; ++i)
            {
                if (v.stage == Attack) { v.env += up; if (v.env >= 1.0f) { v.env = 1.0f; v.stage = Hold; } }
                else if (v.stage == Release) v.env *= dn;
                v.ramp[i] = v.env * v.vel;
            }
        }
    }

    void schedule (const Params& p, int n, double syncInc)
    {
        if (! p.instrument) { trigger (main, p, n, syncInc, -1, std::min (p.density, 0.75f * kMaxGrains)); return; }
        const int active = std::max (1, activeVoices());
        const float dens = std::min (p.density, 0.75f * (float) kMaxGrains / (float) active);
        for (int i = 0; i < kMaxVoices; ++i)
        {
            auto& v = voices[(size_t) i];
            if (v.stage == Attack || v.stage == Hold || (v.stage == Release && v.env > 0.01f)) trigger (v.sched, p, n, syncInc, i, dens);
        }
    }

    void trigger (Sched& s, const Params& p, int n, double syncInc, int voice, float dens)
    {
        const double L = std::max (64.0, (double) p.sizeMs * 0.001 * sr);
        if (p.rateMode == RateMode::Auto)
        {
            s.index = -1; s.phase = 0.0;
            const double gap = L / (double) std::max (1.0f, dens);
            s.countdown = std::min (s.countdown, gap * 2.0);              // a density jump takes effect at once
            for (int i = 0; i < n; ++i)
            {
                s.countdown -= 1.0;
                while (s.countdown <= 0.0)
                {
                    spawn (p, L, dens, 1, i, n, 0, voice);
                    s.countdown += std::max (1.0, gap * (1.0 + (double) (p.jitter * rng.bi())));
                }
            }
            return;
        }
        const double inc = p.rateMode == RateMode::Sync ? syncInc : (double) std::max (0.05f, p.rateHz) / sr;
        const double period = 1.0 / inc;
        s.countdown = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const auto idx = (int64_t) std::floor (s.phase + 1e-9);
            if (idx > s.index)            // never backwards: a tiny correction to the host grid must not fire twice
            {
                s.index = idx;
                const double overlap = L / period;
                const int burst = std::clamp ((int) std::lround (dens / std::max (1.0, overlap)), 1, 64);
                for (int b = 0; b < burst; ++b)
                {
                    const int delay = (int) (std::min (period * 0.5, sr) * (double) (p.jitter * rng.next()));
                    spawn (p, L, (float) std::max (1.0, overlap), burst, i, n, delay, voice);
                }
            }
            s.phase += inc;
        }
    }

    // Interval (semitones) that Blur gives a grain. A continuous random pitch turns any tone into noise, so Harmonic only uses
    // octaves, fourths and fifths, opened one after another; Free is the continuous +-1200 cents range (with Quantize: random
    // notes of the scale); Detune never leaves the note.
    float blurInterval (const Params& p)
    {
        const float b = p.blur;
        if (p.blurMode == BlurMode::Detune || b <= 0.0f) return 0.0f;
        if (p.blurMode == BlurMode::Free) return 12.0f * b * rng.bi();
        struct Iv { float st, w, gate; };
        static constexpr Iv iv[] = { { -12.0f, 1.0f, 0.20f }, { 12.0f, 1.0f, 0.20f }, { -5.0f, 0.6f, 0.38f }, { 5.0f, 0.7f, 0.38f },
                                     { -7.0f, 0.8f, 0.55f }, { 7.0f, 1.0f, 0.55f } };
        float w[6], total = 2.6f;
        for (int i = 0; i < 6; ++i) { w[i] = iv[i].w * std::clamp ((b - iv[i].gate) / 0.12f, 0.0f, 1.0f); total += w[i]; }
        float pick = rng.next() * total;
        for (int i = 0; i < 6; ++i) { if (pick < w[i]) return iv[i].st; pick -= w[i]; }
        return 0.0f;
    }

    void spawn (const Params& p, double L, float overlap, int burst, int off, int chunk, int delay, int voice)
    {
        Grain* slot = nullptr;
        for (auto& g : grains) if (! g.active) { slot = &g; break; }
        if (slot == nullptr) return;
        Grain& g = *slot;
        g = Grain();
        g.voice = voice; g.delay = off + delay;

        // ---- pitch: transposition + interval, snapped to the scale, then detune ----
        float st = p.semis + blurInterval (p);
        if (voice >= 0)
        {
            const float root = (float) p.root;
            st = snapToScale ((float) voices[(size_t) voice].note + st - root, p.scale) + root - 60.0f + bend;
        }
        else st = snapToScale (st, p.scale);                       // the incoming pitch counts as the root
        const float detune = p.blurMode == BlurMode::Free ? 0.0f : rng.bi() * blurDetuneCents (p.blur, p.blurMode);
        const double rate = std::clamp (std::pow (2.0, ((double) st + (double) (p.cents + detune) / 100.0) / 12.0), 1.0 / 32.0, 16.0);
        const bool rev = p.reverse > 0.0f && rng.next() < p.reverse;

        // ---- place: the grain covers [D - used, D] samples behind the newest sample ----
        const double W = window (p), now = held ? (double) heldHead : (double) (head - chunk + off + 1);
        g.bank = rate <= 1.001 ? 0 : std::clamp ((int) std::ceil (std::log2 (rate) * 2.0 - 1e-6), 1, kBanks - 1);
        const double guard = kBankTaps[g.bank] / 2 + 2;           // the kernel must not touch samples that are not written yet
        double len = std::min (L, (W - 3.0 * guard) / rate);
        const double used = rate * len;
        double minD = used + guard;
        if (! held && ! rev) minD = p.lowLatency ? std::max (0.0, (rate - 1.0) * len) + guard : used + 0.02 * sr + guard;
        const double maxD = std::max (minD, W - guard);
        double D = minD + place (p) * (maxD - minD) + (double) (p.sprayMs * rng.bi()) * 0.001 * sr;
        for (int k = 0; k < 8 && (D < minD || D > maxD); ++k) D = D < minD ? 2.0 * minD - D : 2.0 * maxD - D;       // reflect at the edges
        D = std::clamp (D, minD, maxD);
        g.len = std::max (32, (int) len);
        g.rate = rev ? -rate : rate;
        g.pos = std::floor (now - (rev ? D - used : D));
        if (! rev && len > 0.02 * sr) alignToTexture (g.pos, now - minD, rate, off + delay);
        lookback += 0.1f * ((float) ((now - g.pos) / sr * 1000.0) - lookback);

        // ---- stereo place ----
        ++panCount;
        const float seq = (float) (2.0 * (panCount * 0.6180339887 - std::floor (panCount * 0.6180339887)) - 1.0);
        g.pan = std::clamp (p.spread * seq + p.randomPan * rng.bi(), -1.0f, 1.0f);
        const float th = (float) (kPi / 4.0) * (1.0f + g.pan);
        g.gL = 1.41421356f * std::cos (th); g.gR = 1.41421356f * std::sin (th);

        // ---- envelope: edges never shorter than 1.5 ms ----
        const float d = std::clamp (p.decay, 0.0f, 1.0f), edge = std::min (0.5f, (float) (0.0015 * sr / g.len));
        float a = std::max (edge, p.attack * (1.0f - 0.7f * d)), r = std::max (edge, p.release);
        if (a + r > 1.0f) { const float s = 1.0f / (a + r); a *= s; r *= s; }
        g.invA = 1.0f / a; g.invR = 1.0f / r; g.relAt = 1.0f - r;
        const float damp = 2.5f * d;
        g.dampMul = std::exp (-damp / (float) g.len);
        float msq = 0.0f;
        for (int i = 0; i < 16; ++i) { const float u = ((float) i + 0.5f) / 16.0f; msq += sq (shape (g, u) * std::exp (-damp * u)); }
        msq = std::max (0.02f, msq / 16.0f);

        // ---- level: overlapping grains add up in power; copies of the same spot add up in amplitude ----
        const float same = burst > 1 ? std::clamp (1.0f - p.sprayMs / 5.0f - p.blur * 4.0f, 0.0f, 1.0f) : 0.0f;
        const float ideal = std::min (1.0f + 0.8f * d, 1.0f / std::sqrt (msq * std::max (1.0f, overlap))) / std::sqrt ((float) burst);
        g.gain = ideal * std::pow ((float) burst, -0.5f * same);
        g.ref = std::pow ((float) burst, same);                      // keeps the follower from correcting twice

        if (d > 0.02f)
        {
            g.filt = true;
            g.hp = rng.next() < 0.15f;
            const float f0 = g.hp ? 60.0f : std::min (9000.0f, (float) (0.45 * sr));
            const float f1 = g.hp ? f0 * std::pow (1200.0f / f0, d) : f0 * std::pow (180.0f / f0, d);
            g.lf0 = std::log (f0); g.dlf = std::log (f1 / f0);
            g.qMax = 0.707f + 1.8f * d * rng.range (0.4f, 1.0f);
        }
        g.active = true;
    }

    // The grain may start up to 20 ms later than planned: at the spot whose previous 10 ms look most like what is playing now.
    // Grains that continue the same waveform keep a held chord a steady pad. Coarse search first, then around the best hit.
    void alignToTexture (double& pos, double latest, double rate, int offset) const
    {
        const int step = std::max (1, (int) std::lround (sr / 12000.0)), S = (int) (0.010 * sr) / (2 * step) * (2 * step), maxShift = (int) (0.020 * sr);
        if (offset > (int) (0.02 * sr)) return;                      // starts too far in the future to compare
        const auto p0 = (int64_t) std::floor (pos);
        int best = -1; float bc = 0.25f;
        auto score = [&] (int sh, int st)
        {
            float xy = 0.0f, yy = 1e-12f, xx = 1e-12f;
            for (int k = 0; k < S; k += st)
            {
                const float x = hist[(size_t) ((histPos - S + k) & kHistMask)];
                const auto q = (size_t) ((p0 + sh + (int64_t) std::floor ((k - S - offset) * rate)) & mask);
                const float y = bufL[q] + bufR[q];
                xy += x * y; yy += y * y; xx += x * x;
            }
            return xx < 1e-8f ? 0.0f : xy / std::sqrt (xx * yy);
        };
        for (int sh = 0; sh <= maxShift && (double) (p0 + sh) <= latest; sh += 2 * step) { const float c = score (sh, 2 * step); if (c > bc) { bc = c; best = sh; } }
        if (best < 0) return;
        int fine = best; bc = -1.0f;
        for (int sh = std::max (0, best - 2 * step); sh <= best + 2 * step && (double) (p0 + sh) <= latest; ++sh) { const float c = score (sh, step); if (c > bc) { bc = c; fine = sh; } }
        pos = (double) (p0 + fine);
    }

    //==================================================================================================================
    // rendering
    float riseAt (float x) const
    {
        const float t = std::clamp (x, 0.0f, 1.0f) * (float) kTable; const int i = (int) t;
        return rise[(size_t) i] + (rise[(size_t) i + 1] - rise[(size_t) i]) * (t - (float) i);
    }
    float shape (const Grain& g, float u) const { return u > g.relAt ? riseAt ((1.0f - u) * g.invR) : riseAt (u * g.invA); }

    void render (Grain& g, float* wl, float* wr, float* ref, int n)
    {
        int i = 0;
        if (g.delay > 0) { const int s = std::min (n, g.delay); g.delay -= s; i = s; if (i >= n) return; }
        const float invLen = 1.0f / (float) g.len, deadStep = (float) (1.0 / (0.005 * sr));
        const float* ramp = g.voice >= 0 ? voices[(size_t) g.voice].ramp : nullptr;
        const bool plain = g.rate == 1.0 || g.rate == -1.0;
        float w = 0.0f;
        for (; i < n; ++i)
        {
            float yl, yr;
            const auto i0 = (int64_t) std::floor (g.pos);
            if (plain) { yl = bufL[(size_t) (i0 & mask)]; yr = bufR[(size_t) (i0 & mask)]; }
            else readSinc (g.bank, i0, (float) (g.pos - (double) i0), yl, yr);

            const float u = (float) g.age * invLen;
            if (g.filt)
            {
                if ((g.age & 15) == 0) updateFilter (g, u);
                yl = svf (g, yl, g.s1L, g.s2L); yr = svf (g, yr, g.s1R, g.s2R);
            }
            w = shape (g, u) * g.damp * g.gain;
            g.damp *= g.dampMul;
            if (ramp != nullptr) w *= ramp[i];
            if (g.dying) { g.dead -= deadStep; if (g.dead <= 0.0f) { g.active = false; break; } w *= g.dead; }
            const float a = yl * w * g.gL, b = yr * w * g.gR;
            wl[i] += a; wr[i] += b; ref[i] += (a * a + b * b) * g.ref;
            g.pos += g.rate;
            if (++g.age >= g.len) { g.active = false; break; }
        }
        g.env = w;
    }

    void updateFilter (Grain& g, float u) const
    {
        const float fc = std::min (std::exp (g.lf0 + g.dlf * u), (float) (0.45 * sr));
        const float s = std::sin ((float) kPi * u);
        const float q = 0.707f + (g.qMax - 0.707f) * s * s;               // resonance swells mid-life
        const float gg = std::tan ((float) kPi * fc / (float) sr);
        g.k = 1.0f / q; g.a1 = 1.0f / (1.0f + gg * (gg + g.k)); g.a2 = gg * g.a1; g.a3 = gg * g.a2;
    }
    static float svf (const Grain& g, float x, float& ic1, float& ic2)
    {
        const float v3 = x - ic2, v1 = g.a1 * ic1 + g.a2 * v3, v2 = ic2 + g.a2 * ic1 + g.a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        return g.hp ? x - g.k * v1 - v2 : v2;
    }
    static float softClip (float x)
    {
        const float a = std::fabs (x);
        if (a <= 0.8f) return x;
        const float y = 0.8f + 0.2f * std::tanh ((a - 0.8f) / 0.2f);
        return x < 0.0f ? -y : y;
    }

    // ---- Kaiser-windowed sinc (16 to 64 taps), 128 phases with linear interpolation; bank b is band-limited for ratios up to 2^(b/2) ----
    static double bessel0 (double x) { double s = 1.0, t = 1.0; for (int k = 1; k < 30; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; } return s; }
    static double kernel (double x, double cut, int taps)               // x in samples from the centre
    {
        const double r = x / (taps / 2.0);
        if (std::fabs (r) >= 1.0) return 0.0;
        const double sinc = std::fabs (x) < 1e-9 ? cut : std::sin (kPi * x * cut) / (kPi * x);
        return sinc * bessel0 (7.0 * std::sqrt (1.0 - r * r)) / bessel0 (7.0);
    }
    void buildSinc()
    {
        sinc.assign ((size_t) (kBanks * (kPhases + 1) * kTaps), 0.0f);
        for (int b = 0; b < kBanks; ++b)
            for (int ph = 0; ph <= kPhases; ++ph)
            {
                const double cut = std::pow (2.0, -0.5 * b), f = (double) ph / kPhases;
                const int taps = kBankTaps[b];
                double sum = 0.0, c[kTaps];
                for (int t = 0; t < taps; ++t) { c[t] = kernel ((double) (t - (taps / 2 - 1)) - f, cut, taps); sum += c[t]; }
                for (int t = 0; t < taps; ++t) sinc[(size_t) ((b * (kPhases + 1) + ph) * kTaps + t)] = (float) (c[t] / sum);
            }
    }
    void readSinc (int bank, int64_t i0, float f, float& l, float& r) const
    {
        const float x = f * (float) kPhases; const int ph = std::min (kPhases - 1, (int) x); const float t = x - (float) ph;
        const float* c0 = sinc.data() + (size_t) ((bank * (kPhases + 1) + ph) * kTaps); const float* c1 = c0 + kTaps;
        const int taps = kBankTaps[bank];
        const auto k = (size_t) ((i0 - (taps / 2 - 1)) & mask);
        const float* a = bufL.data() + k; const float* b = bufR.data() + k;
#if SPORE_SSE
        const __m128 vt = _mm_set1_ps (t);
        __m128 sl = _mm_setzero_ps(), sr_ = _mm_setzero_ps();
        for (int i = 0; i < taps; i += 4)
        {
            const __m128 q0 = _mm_loadu_ps (c0 + i), q = _mm_add_ps (q0, _mm_mul_ps (vt, _mm_sub_ps (_mm_loadu_ps (c1 + i), q0)));
            sl = _mm_add_ps (sl, _mm_mul_ps (q, _mm_loadu_ps (a + i)));
            sr_ = _mm_add_ps (sr_, _mm_mul_ps (q, _mm_loadu_ps (b + i)));
        }
        const __m128 lo = _mm_unpacklo_ps (sl, sr_), hi = _mm_unpackhi_ps (sl, sr_), s = _mm_add_ps (lo, hi), z = _mm_add_ps (s, _mm_movehl_ps (s, s));
        l = _mm_cvtss_f32 (z); r = _mm_cvtss_f32 (_mm_shuffle_ps (z, z, 1));
#elif SPORE_NEON
        float32x4_t sl = vdupq_n_f32 (0.0f), sr_ = sl;
        for (int i = 0; i < taps; i += 4)
        {
            const float32x4_t q0 = vld1q_f32 (c0 + i), q = vmlaq_n_f32 (q0, vsubq_f32 (vld1q_f32 (c1 + i), q0), t);
            sl = vmlaq_f32 (sl, q, vld1q_f32 (a + i)); sr_ = vmlaq_f32 (sr_, q, vld1q_f32 (b + i));
        }
        l = vaddvq_f32 (sl); r = vaddvq_f32 (sr_);
#else
        l = r = 0.0f;
        for (int i = 0; i < taps; ++i) { const float q = c0[i] + t * (c1[i] - c0[i]); l += q * a[i]; r += q * b[i]; }
#endif
    }
    // offline resampling (loading audio that was stored at another sample rate)
    static void resampleAt (const float* l, const float* r, int n, double pos, double ratio, float& ol, float& orr)
    {
        const double cut = std::min (1.0, 1.0 / ratio); const auto i0 = (int) std::floor (pos);
        double a = 0.0, b = 0.0, s = 0.0;
        for (int t = -(kTaps / 2 - 1); t <= kTaps / 2; ++t)
        {
            const double c = kernel ((double) (i0 + t) - pos, cut, kTaps); s += c;
            const int k = std::clamp (i0 + t, 0, n - 1);
            a += c * l[k]; b += c * r[k];
        }
        ol = (float) (a / s); orr = (float) (b / s);
    }

    void publish()
    {
        const auto rl = std::memory_order_relaxed;
        const double h = held ? (double) heldHead : (double) head;
        int c = 0;
        for (const auto& g : grains)
        {
            if (! g.active || g.delay > 0) continue;
            vPan[(size_t) c].store (g.pan, rl); vEnv[(size_t) c].store (std::min (1.0f, g.env / std::max (1e-6f, g.gain)), rl);
            vPlace[(size_t) c].store ((float) std::clamp (1.0 - (h - g.pos) / std::max (1.0, winNow), 0.0, 1.0), rl);
            if (++c >= kViz) break;
        }
        vCount.store (c, rl); vHead.store ((int64_t) h, rl); vWin.store ((float) (winNow / sr), rl);
        vLook.store (lookback, rl); vHeld.store (held, rl); vArmed.store (armed, rl);
        vPlay.store ((float) (1.0 - lookback * 0.001 * sr / std::max (1.0, winNow)), rl);
    }

    double sr = 48000.0;
    int64_t cap = 0, mask = 0, head = 0, heldHead = 0, written = 0, heard = 0;
    std::vector<float> bufL, bufR, sinc;
    int slice = 120, tailLeft = 0;
    bool held = false, armed = false, first = true, sustain = false;
    float writeGain = 1.0f, peakAcc = 0.0f;
    double scanOff = 0.0, winNow = 48000.0;
    Rng rng; uint32_t seedValue = 1; uint32_t panCount = 0; uint64_t births = 0;
    Sched main;
    float bend = 0.0f, lookback = 0.0f;
    std::vector<float> hist = std::vector<float> (kHistMask + 1, 0.0f);
    int64_t histPos = 0;
    float refS = 0.0f, outS = 0.0f, refF = 0.0f, outF = 0.0f, agc = 1.0f, aPow = 0.001f, aFast = 0.01f, aGain = 0.001f, aSmooth = 0.001f, sMix = 1.0f, sGain = 1.0f, sWidth = 1.0f;
    std::array<float, kTable + 2> rise {};
    std::vector<Grain> grains = std::vector<Grain> ((size_t) kMaxGrains);
    std::array<Voice, kMaxVoices> voices;

    // exchange with other threads
    std::atomic<Content*> pending { nullptr }, trash { nullptr };
    std::vector<float> snapL, snapR;
    std::atomic<int> snapState { 0 };         // 0 none, 1 audio thread is copying, 2 ready, 3 being read
    bool snapWanted = false; int snapPos = 0, snapLen = 0; uint32_t snapGen = 0;
    std::array<std::atomic<float>, kPeaks> peaks {};
    std::array<std::atomic<float>, kViz> vPan {}, vPlace {}, vEnv {};
    std::atomic<int> vCount { 0 }; std::atomic<int64_t> vHead { 0 };
    std::atomic<float> vWin { 0.0f }, vLook { 0.0f }, vPlay { 1.0f };
    std::atomic<bool> vHeld { false }, vArmed { false };
};

} // namespace spore
