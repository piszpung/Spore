// Offline tests of the granular engine (no JUCE).  g++ -O2 -std=c++17 tests/test_engine.cpp
// usage: test_engine [group ...]   groups: level safety sched pitch stereo freeze content midi latency pad cost   (none = all)
// The groups are independent of each other, so they can run as parallel processes. Run "cost" on its own: it measures time.
#include "../Source/GrainEngine.h"
#include <chrono>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>

using namespace spore;
static int failures = 0;
static void check (const char* n, bool ok, const char* extra = "") { std::printf ("%s  %s  %s\n", ok ? "PASS" : "FAIL", n, extra); if (! ok) ++failures; }
#define NOTE(...) char b[200]; std::snprintf (b, sizeof b, __VA_ARGS__)

static const double SR = 48000.0;
struct Sig { std::vector<float> l, r; };
static size_t S (double sec) { return (size_t) (sec * SR); }

static Sig noise (double sec, float amp, uint32_t seed = 7)
{
    std::mt19937 g (seed); std::normal_distribution<float> nd (0.0f, 1.0f);
    Sig s; s.l.resize (S (sec)); s.r.resize (S (sec)); float a = 0, c = 0;
    for (size_t i = 0; i < s.l.size(); ++i) { a += 0.3f * (nd (g) - a); c += 0.3f * (nd (g) - c); s.l[i] = amp * a * 1.6f; s.r[i] = amp * c * 1.6f; }
    return s;
}
static Sig sine (double sec, double hz, float amp, double sr = SR)
{
    Sig s; s.l.resize ((size_t) (sec * sr)); for (size_t i = 0; i < s.l.size(); ++i) s.l[i] = amp * (float) std::sin (2 * kPi * hz * (double) i / sr);
    s.r = s.l; return s;
}
static Sig silence (double sec) { Sig s; s.l.assign (S (sec), 0.0f); s.r = s.l; return s; }
static Sig run (Engine& e, const Sig& in, const Params& p, int block = 512, HostClock clk = {})
{
    Sig o; o.l.resize (in.l.size()); o.r.resize (in.l.size());
    for (size_t i = 0; i < in.l.size(); i += (size_t) block)
    {
        const int n = (int) std::min<size_t> ((size_t) block, in.l.size() - i);
        e.process (in.l.data() + i, in.r.data() + i, o.l.data() + i, o.r.data() + i, n, p, clk);
        if (clk.playing) clk.ppq += clk.bpm / 60.0 * n / e.sampleRate();
    }
    return o;
}
static double rms (const std::vector<float>& v, size_t a, size_t b) { double s = 0; b = std::min (b, v.size()); for (size_t i = a; i < b; ++i) s += (double) v[i] * v[i]; return std::sqrt (s / (double) std::max<size_t> (1, b - a)); }
static double dB (double x) { return 20 * std::log10 (std::max (x, 1e-12)); }
static bool bounded (const Sig& s, float lim = 1.0001f) { for (size_t i = 0; i < s.l.size(); ++i) if (! (std::fabs (s.l[i]) <= lim) || ! (std::fabs (s.r[i]) <= lim)) return false; return true; }
static double maxStep (const std::vector<float>& v, size_t a, size_t b) { double m = 0; for (size_t i = a; i + 1 < std::min (b, v.size()); ++i) m = std::max (m, (double) std::fabs (v[i + 1] - v[i])); return m; }

static void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl = std::polar (1.0, -2 * kPi / (double) len);
        for (size_t i = 0; i < n; i += len) { std::complex<double> w (1); for (size_t j = 0; j < len / 2; ++j) { auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}
struct Spec
{
    std::vector<double> e; double tot = 0;
    Spec (const std::vector<float>& x, size_t from)
    {
        const size_t n = 65536; std::vector<std::complex<double>> a (n);
        for (size_t i = 0; i < n; ++i) a[i] = (double) x[from + i] * (0.42 - 0.5 * std::cos (2 * kPi * (double) i / (double) n) + 0.08 * std::cos (4 * kPi * (double) i / (double) n));
        fft (a); e.resize (n / 2); for (size_t k = 1; k < n / 2; ++k) { e[k] = std::norm (a[k]); tot += e[k]; }
    }
    double frac (double lo, double hi) const { double s = 0; for (size_t k = 1; k < e.size(); ++k) { const double f = (double) k * SR / 65536.0; if (f >= lo && f <= hi) s += e[k]; } return s / std::max (tot, 1e-30); }
    double near (double f, double pct = 3) const { return frac (f * (1 - pct / 100), f * (1 + pct / 100)); }
    double conc() const { std::vector<double> v; double t = 0, top = 0; for (size_t k = 28; k < 13654; ++k) { v.push_back (e[k]); t += e[k]; } std::sort (v.rbegin(), v.rend()); for (size_t i = 0; i < v.size() / 100; ++i) top += v[i]; return top / t; }
};
// plain texture: nothing random except the trigger times
static Params clean() { Params p; p.blur = 0; p.decay = 0; p.sprayMs = 30; p.randomPan = 0; return p; }

static void level()
{
    Engine e; e.prepare (SR); const Sig in = noise (5.0, 0.2f); const double ref = rms (in.l, S (1), S (5));
    double lo = 99, hi = -99;
    for (float den : { 2.0f, 11.0f, 64.0f }) for (float sz : { 10.0f, 70.0f, 500.0f }) for (float bl : { 0.0f, 1.0f })
    {
        e.reset(); Params p = clean(); p.density = den; p.sizeMs = sz; p.blur = bl; p.sprayMs = 30 + 800 * bl; p.randomPan = bl;
        const double d = dB (rms (run (e, in, p).l, S (1), S (5)) / ref); lo = std::min (lo, d); hi = std::max (hi, d);
    }
    { NOTE ("%.1f .. %.1f dB", lo, hi); check ("wet loudness follows the input", lo > -4 && hi < 3, b); }

    // envelopes, rhythm and bursts must not raise the level either
    double worst = 0, peak = 0;
    const Sig tone = sine (4.0, 200, 0.35f);
    for (float at : { 0.0f, 0.5f, 1.0f }) for (float hz : { 2.0f, 12.0f, 40.0f }) for (float spr : { 0.0f, 400.0f }) for (float d : { 0.0f, 1.0f })
    {
        e.reset(); Params p = clean(); p.rateMode = RateMode::Free; p.rateHz = hz; p.attack = at; p.release = 0.3f; p.sprayMs = spr; p.jitter = 0; p.density = 64; p.decay = d;
        const Sig o = run (e, tone, p); worst = std::max (worst, rms (o.l, S (1), S (4)) / rms (tone.l, S (1), S (4)));
        for (size_t i = S (0.5); i < o.l.size(); ++i) peak = std::max (peak, (double) std::fabs (o.l[i]));
    }
    { NOTE ("loudest %+.1f dB rms, peak %.2f (input 0.35)", dB (worst), peak); check ("bursts of 64 grains stay under control", dB (worst) < 3 && peak < 0.95, b); }

    e.reset(); Params p; p.mix = 0; Sig o = run (e, in, p); double diff = 0; for (size_t i = 0; i < o.l.size(); ++i) diff = std::max (diff, (double) std::fabs (o.l[i] - in.l[i]));
    check ("mix 0 is the untouched input", diff == 0.0);
    e.reset(); p = Params(); p.mix = 0.5f; o = run (e, in, p); const double half = dB (rms (o.l, S (1), S (5)) / ref);
    { NOTE ("%+.1f dB", half); check ("mix 50 % keeps the loudness", std::fabs (half) < 2, b); }
}

static void safety()
{
    std::mt19937 g (3); std::uniform_real_distribution<float> u (0, 1); auto R = [&] (float a, float c) { return a + (c - a) * u (g); };
    const Sig in = noise (2.0, 1.0f); bool ok = true; Engine e; e.prepare (SR);
    for (int t = 0; t < 40; ++t)
    {
        e.reset(); Params p; Sig o; o.l.resize (in.l.size()); o.r = o.l; HostClock clk { u (g) < 0.5f, 0, 90 + 100.0 * u (g) };
        for (size_t i = 0; i < in.l.size();)
        {
            if (u (g) < 0.1f)
            {
                p.position = u (g); p.scan = R (-2, 2); p.bufferSec = R (0.5f, 10); p.freeze = u (g) < 0.4f; p.lowLatency = u (g) < 0.5f; p.sizeMs = R (10, 500); p.density = R (2, 64);
                p.rateMode = (RateMode) (int) R (0, 2.99f); p.rateHz = R (0.5f, 50); p.attack = u (g); p.release = u (g); p.semis = R (-24, 24); p.cents = R (-100, 100); p.scale = (int) R (0, 8.9f);
                p.sprayMs = R (0, 2000); p.jitter = u (g); p.blur = u (g); p.blurMode = (BlurMode) (int) R (0, 2.99f); p.reverse = u (g); p.decay = u (g); p.spread = u (g); p.width = R (0, 2); p.randomPan = u (g);
                p.instrument = u (g) < 0.4f; p.noteAttackMs = R (0, 200); p.noteReleaseMs = R (5, 500);
            }
            if (u (g) < 0.1f) e.noteOn ((int) R (30, 90), u (g));
            if (u (g) < 0.1f) e.noteOff ((int) R (30, 90));
            const int n = (int) std::min<size_t> (1 + (size_t) (u (g) * 700), in.l.size() - i);
            e.process (in.l.data() + i, in.r.data() + i, o.l.data() + i, o.r.data() + i, n, p, clk); if (clk.playing) clk.ppq += clk.bpm / 60 * n / SR;
            i += (size_t) n;
        }
        ok = ok && bounded (o);
    }
    check ("40 random runs (all controls, modes, notes, odd blocks): finite, within +-1", ok);

    Sig bad = noise (1.0, 0.2f); bad.l[1000] = NAN; bad.r[2000] = INFINITY; e.reset(); check ("NaN / Inf at the input do not get through", bounded (run (e, bad, Params())));

    for (double r2 : { 22050.0, 44100.0, 96000.0, 192000.0 })
    {
        Engine e2; e2.prepare (r2); Params p; p.density = 64; p.sizeMs = 500; p.blur = 1; p.decay = 0.7f; p.semis = 12; p.bufferSec = 10;
        const Sig x = sine (1.5, 500, 0.3f, r2); const Sig o = run (e2, x, p); NOTE ("%.0f Hz", r2); check ("sample rate", bounded (o) && rms (o.l, o.l.size() / 2, o.l.size()) > 0.02, b);
    }

    // clicks: dense short grains, moving every control on a pure tone
    double worst = 0; const Sig tone = sine (4.0, 220, 0.5f);
    for (float sz : { 10.0f, 40.0f }) for (float bl : { 0.0f, 1.0f }) { e.reset(); Params p = clean(); p.density = 64; p.sizeMs = sz; p.blur = bl; worst = std::max (worst, maxStep (run (e, tone, p).l, S (1), S (4))); }
    { NOTE ("largest step %.3f (tone itself 0.014)", worst); check ("no clicks from grains", worst < 0.1, b); }
    e.reset(); Params p = clean(); p.mix = 0.5f; worst = 0;
    for (int k = 0; k < 200; ++k) { p.mix = (float) (k % 3) / 2; p.gain = 0.3f + 0.7f * (float) (k % 2); p.width = (float) (k % 5) / 2.5f; p.position = (float) (k % 7) / 7; p.sizeMs = 100 + 40 * (float) (k % 6); worst = std::max (worst, maxStep (run (e, sine (0.02, 200, 0.5f), p).l, 0, S (1))); }
    { NOTE ("largest step %.3f", worst); check ("no zipper noise from jumping controls", worst < 0.1, b); }
}

static void sched()
{
    Engine e; e.prepare (SR); const Sig in = noise (5.0, 0.2f);
    for (float den : { 2.0f, 11.3f, 64.0f })
    {
        e.reset(); Params p = clean(); p.density = den; p.sizeMs = 100; double acc = 0; int c = 0; std::vector<float> a (256), d (256);
        for (size_t i = 0; i + 256 <= in.l.size(); i += 256) { e.process (in.l.data() + i, in.r.data() + i, a.data(), d.data(), 256, p); if (i > S (1)) { acc += e.activeGrains(); ++c; } }
        NOTE ("density %.1f -> %.1f grains", den, acc / c); check ("Density = simultaneous grains", std::fabs (acc / c - den) < 0.15 * den + 0.7, b);
    }
    // onsets of the output envelope on a steady tone
    auto onsets = [] (const std::vector<float>& x) { std::vector<double> t; bool on = false; for (size_t i = 0; i + 48 < x.size(); i += 48) { const double v = rms (x, i, i + 48); if (! on && v > 0.03) { on = true; t.push_back ((double) i / SR); } else if (on && v < 0.004) on = false; } return t; };
    const Sig tone = sine (6.0, 1000, 0.4f);
    Params p = clean(); p.rateMode = RateMode::Free; p.rateHz = 5; p.sizeMs = 60; p.density = 2; p.jitter = 0; p.sprayMs = 0; p.attack = 0.05f; e.reset();   // spray 0: two random-phase copies of a sine could cancel
    auto on = onsets (run (e, tone, p).l);
    { NOTE ("%d onsets in 6 s", (int) on.size()); check ("Rate 5 Hz fires 5 times a second", std::abs ((int) on.size() - 30) <= 1, b); }
    p.jitter = 1; e.reset(); auto oj = onsets (run (e, tone, p).l); auto dev = [] (const std::vector<double>& t) { double m = 0; for (size_t i = 3; i < t.size(); ++i) m = std::max (m, std::fabs (t[i] - t[i - 1] - 0.2)); return m; };
    { NOTE ("interval deviation %.1f ms -> %.1f ms", dev (on) * 1e3, dev (oj) * 1e3); check ("Jitter moves the triggers", dev (on) < 0.003 && dev (oj) > 0.015, b); }
    p.jitter = 0; p.rateMode = RateMode::Sync; p.beats = 0.5f; HostClock clk { true, 0.13, 120 }; e.reset(); on = onsets (run (e, tone, p, 333, clk).l);
    double off = 0; for (size_t i = 1; i < on.size(); ++i) { const double beat = (0.13 + on[i] * 2.0) / 0.5; off = std::max (off, std::fabs (beat - std::round (beat))); }
    { NOTE ("%d onsets, worst distance from the 1/8 grid %.0f %%", (int) on.size(), off * 100); check ("Sync lands on the host grid", std::abs ((int) on.size() - 24) <= 1 && off < 0.06, b); }

    // position: the captured material changes from 400 Hz to 1200 Hz two seconds before the end
    Sig two = sine (4.0, 400, 0.4f); const Sig up = sine (4.0, 1200, 0.4f); for (size_t i = S (2); i < two.l.size(); ++i) two.l[i] = two.r[i] = up.l[i];
    for (float pos : { 0.0f, 0.3f, 0.7f, 1.0f })
    {
        e.reset(); Params q = clean(); q.sizeMs = 100; q.sprayMs = 0; q.position = pos; run (e, two, q); q.freeze = true; const Sig o = run (e, silence (3), q); const Spec s (o.l, S (1));
        NOTE ("position %.1f: 400 Hz %.2f, 1200 Hz %.2f", pos, s.near (400), s.near (1200)); check ("Position reaches the whole buffer", pos < 0.5f ? s.near (1200) > 0.95 : s.near (400) > 0.95, b);
    }
    { e.reset(); Params q = clean(); q.sizeMs = 100; q.sprayMs = 0; q.scan = 1; run (e, two, q); q.freeze = true; run (e, silence (0.01), q); const Sig o = run (e, silence (8), q);
      int hiN = 0, loN = 0; for (double t = 0.2; t < 6.4; t += 0.1) { double z = 0; for (size_t i = S (t); i < S (t + 0.1); ++i) z += (o.l[i] >= 0) != (o.l[i + 1] >= 0); (z / 0.2 > 800 ? hiN : loN)++; }
      NOTE ("%d windows high, %d low", hiN, loN); check ("Scan travels through the buffer", hiN > 20 && loN > 20, b); }
}

static void pitch()
{
    Engine e; e.prepare (SR); const Sig in = sine (4.0, 1000, 0.2f);      // quiet enough to stay clear of the limiter
    auto spec = [&] (const Params& p) { e.reset(); return Spec (run (e, in, p).l, S (2)); };
    Params p = clean(); p.sizeMs = 150;
    for (float st : { -12.0f, 0.0f, 7.0f, 24.0f }) { p.semis = st; const double f = 1000 * std::pow (2, st / 12.0), v = spec (p).near (f); NOTE ("%+.0f st -> %.1f %% at %.0f Hz", st, v * 100, f); check ("Pitch transposes", v > 0.97, b); }
    p.semis = 0; p.cents = 50; p.sizeMs = 400; { const auto s = spec (p); const double f = 1000 * std::pow (2, 50 / 1200.0); NOTE ("%.2f within 1 %% of %.1f Hz", s.near (f, 1), f); check ("Fine works in cents", s.near (f, 1) > 0.95, b); } p.cents = 0; p.sizeMs = 230;

    p.sprayMs = 800; p.blur = 1;
    { const auto s = spec (p); double set = 0; for (double r : { 0.5, 0.6674, 0.7492, 1.0, 1.3348, 1.4983, 2.0 }) set += s.near (1000 * r); NOTE ("%.0f %% on octave / fourth / fifth, %.0f %% moved", set * 100, (1 - s.near (1000)) * 100); check ("Blur Harmonic uses musical intervals only", set > 0.9 && s.near (1000) < 0.6, b); }
    p.blurMode = BlurMode::Detune; { const auto s = spec (p); NOTE ("%.1f %% within +-4 %%, %.1f %% within +-0.3 %%", s.near (1000, 4) * 100, s.near (1000, 0.3) * 100); check ("Blur Detune stays around the note", s.near (1000, 4) > 0.97 && s.near (1000, 0.3) < 0.7, b); }
    p.blurMode = BlurMode::Free; { const auto s = spec (p); double set = 0; for (double r : { 0.5, 0.6674, 0.7492, 1.0, 1.3348, 1.4983, 2.0 }) set += s.near (1000 * r, 1.5); NOTE ("%.0f %% on the harmonic lines, %.0f %% inside +-1200 ct", set * 100, s.frac (480, 2080) * 100); check ("Blur Free is a continuous +-1200 ct range", set < 0.5 && s.frac (480, 2080) > 0.97, b); }
    p.scale = 5; p.sizeMs = 400; { const auto s = spec (p); double set = 0; for (int o = -1; o <= 1; ++o) for (int d : { 0, 2, 4, 7, 9 }) set += s.near (1000 * std::pow (2, o + d / 12.0), 1.5); NOTE ("%.0f %% on the scale", set * 100); check ("Quantize puts random pitches on the scale", set > 0.9, b); }
    check ("snapToScale", snapToScale (1, 2) == 0 && snapToScale (6, 2) == 5 && snapToScale (-1, 2) == -1 && snapToScale (3.4f, 1) == 3 && snapToScale (3.4f, 0) == 3.4f && snapToScale (8, 8) == 12);

    // two octaves up from 8 kHz would land at 32 kHz: must vanish instead of folding back
    { e.reset(); Params q = clean(); q.semis = 24; const Sig hi = sine (3, 8000, 0.5f); const double v = rms (run (e, hi, q).l, S (1), S (3)); NOTE ("alias level %.0f dB", dB (v / 0.35)); check ("no aliasing when pitched up", dB (v / 0.35) < -35, b); }

    // reverse: a rising sweep must come out falling
    { Sig sw; for (size_t i = 0; i < S (0.5); ++i) { const double t = (double) i / SR; sw.l.push_back (0.5f * (float) std::sin (2 * kPi * (300 * t + 2700 * t * t))); } sw.r = sw.l;
      auto zc = [] (const std::vector<float>& x, size_t a, size_t n) { int z = 0; for (size_t i = a; i < a + n; ++i) z += (x[i] >= 0) != (x[i + 1] >= 0); return z; };
      for (float rv : { 0.0f, 1.0f }) { e.reset(); Params q = clean(); q.bufferSec = 0.5f; q.sizeMs = 400; q.rateMode = RateMode::Free; q.rateHz = 2; q.density = 2; q.jitter = 0; q.sprayMs = 0; q.position = 0.5f; q.reverse = rv; q.attack = q.release = 0.05f;
        // stop writing the moment the sweep ends, then start clean
        run (e, sw, q); q.freeze = true; run (e, silence (0.005), q); e.resetPlayback(); const Sig o = run (e, silence (0.5), q); const int a = zc (o.l, S (0.05), S (0.05)), c = zc (o.l, S (0.3), S (0.05));
        NOTE ("reverse %.0f: %d -> %d crossings", rv, a, c); check ("Reverse plays grains backwards", rv > 0 ? a > c * 1.3 : c > a * 1.3, b); } }

    { const Sig ns = noise (4, 0.2f); Params q; q.sizeMs = 100; q.decay = 0; e.reset(); const double h0 = Spec (run (e, ns, q).l, S (2)).frac (3000, 20000); q.decay = 1; e.reset(); const double h1 = Spec (run (e, ns, q).l, S (2)).frac (3000, 20000); NOTE ("energy above 3 kHz %.2f -> %.2f", h0, h1); check ("Decay darkens the grains", h1 < h0 * 0.7, b); }
}

static void stereo()
{
    Engine e; e.prepare (SR); const Sig in = sine (4, 300, 0.4f);
    auto swing = [&] (Params p) { p.density = 2; p.sizeMs = 60; e.reset(); const Sig o = run (e, in, p); double m = 0; int c = 0; for (size_t i = S (1); i + 960 < o.l.size(); i += 960) { m += std::fabs (dB ((rms (o.l, i, i + 960) + 1e-6) / (rms (o.r, i, i + 960) + 1e-6))); ++c; } return m / c; };
    Params p = clean(); const double none = swing (p); p.spread = 1; const double sp = swing (p); p.spread = 0; p.randomPan = 1; const double rp = swing (p); p.width = 0; const double w0 = swing (p);
    { NOTE ("mean |L/R|: off %.2f, Spread %.1f, Random Pan %.1f, Width 0 %.2f dB", none, sp, rp, w0); check ("Spread, Random Pan and Width", none < 0.01 && sp > 3 && rp > 3 && w0 < 0.01, b); }
    Params q = clean(); const Sig ns = noise (3, 0.2f); auto side = [&] (float w) { q.width = w; e.reset(); const Sig o = run (e, ns, q); std::vector<float> s (o.l.size()); for (size_t i = 0; i < s.size(); ++i) s[i] = o.l[i] - o.r[i]; return rms (s, S (1), S (3)); };
    const double s1 = side (1), s2 = side (2); { NOTE ("side level x%.2f", s2 / s1); check ("Width 200 % doubles the side signal", std::fabs (s2 / s1 - 2) < 0.1, b); }
}

static void freeze()
{
    Engine e; e.prepare (SR); Params p = clean(); p.sizeMs = 100;
    run (e, sine (3, 440, 0.4f), p); p.freeze = true; const Sig o = run (e, sine (10, 1500, 0.4f), p); const Spec s (o.l, S (6));
    const double a = rms (o.l, S (1), S (2)), z = rms (o.l, S (8), S (9)); { NOTE ("%.3f -> %.3f", a, z); check ("Freeze sustains", a > 0.15 && std::fabs (dB (z / a)) < 1.5, b); }
    check ("Freeze ignores new input, also at the edge of the window", s.near (440, 5) > 0.99 && s.near (1500) < 1e-4);
    { NOTE ("largest step %.3f (tone 0.079)", maxStep (o.l, 0, S (1))); check ("no click when Freeze engages", maxStep (o.l, 0, S (1)) < 0.09, b); }
    p.freeze = false; const Sig o2 = run (e, sine (5, 1500, 0.4f), p); check ("release: follows the input again", Spec (o2.l, S (2)).near (1500) > 0.95);
    // the seam between the held and the new audio, read by grains later on
    size_t at = 0; auto cont = [&] (double sec) { Sig x; for (size_t i = 0; i < S (sec); ++i, ++at) x.l.push_back (0.5f * (float) std::sin (2 * kPi * 100 * (double) at / SR)); x.r = x.l; return x; };   // one unbroken tone
    e.reset(); Params q = clean(); q.sizeMs = 60; q.sprayMs = 0; run (e, cont (3.0011), q); double worst = 0; for (int k = 0; k < 12; ++k) { q.freeze = true; worst = std::max (worst, maxStep (run (e, cont (0.7 + 0.0007 * k), q).l, 0, S (2))); q.freeze = false; q.position = 0.1f * (float) (k % 3); worst = std::max (worst, maxStep (run (e, cont (0.4013), q).l, 0, S (2))); }
    { NOTE ("largest step %.4f (tone 0.0065)", worst); check ("no click at the seam after Freeze is released", worst < 0.02, b); }

    e.reset(); q = clean(); q.freeze = true; q.bufferSec = 1; run (e, silence (1), q); Engine::View v; e.getView (v); const bool armed = v.armed && ! v.held; const Sig o3 = run (e, sine (1.5, 600, 0.4f), q); e.getView (v); const Sig o4 = run (e, silence (3), q);
    check ("Freeze on an empty buffer waits for sound, then holds it", armed && v.held && rms (o4.l, S (1), S (3)) > 0.1);
    (void) o3;
}

static void content()
{
    Engine e; e.prepare (SR); Params p = clean(); p.bufferSec = 2; run (e, sine (3, 440, 0.4f), p); p.freeze = true; run (e, silence (0.5), p);
    std::vector<float> l, r; const bool got = e.readHeld (l, r); { NOTE ("%.2f s, rms %.3f", l.size() / SR, rms (l, 0, l.size())); check ("held audio can be read back", got && l.size() == S (3) && std::fabs (rms (l, 0, l.size()) - 0.283) < 0.01, b); }
    std::vector<float> l2, r2; e.readHeldOffline (l2, r2); check ("snapshot equals the ring buffer", l == l2 && r == r2);

    for (double r3 : { 48000.0, 44100.0, 96000.0 })
    {
        Engine f; f.prepare (r3); f.install (f.makeContent (l.data(), r.data(), (int) l.size(), SR)); Params q = p; Sig z; z.l.assign ((size_t) (3 * r3), 0); z.r = z.l; const Sig o = run (f, z, q);
        int zc = 0; const size_t a = o.l.size() / 2; for (size_t i = a; i + 1 < o.l.size(); ++i) zc += (o.l[i] >= 0) != (o.l[i + 1] >= 0); const double hz = zc / 2.0 / ((double) (o.l.size() - a) / r3);
        NOTE ("into %.0f Hz: %.1f Hz, rms %.3f", r3, hz, rms (o.l, a, o.l.size())); check ("restored audio plays at the right pitch", std::fabs (hz - 440) < 4 && rms (o.l, a, o.l.size()) > 0.15, b);
    }
    // swapping while it plays
    p.freeze = true; const Sig a = run (e, silence (0.5), p); e.install (e.makeContent (l.data(), r.data(), (int) l.size(), 24000.0)); const Sig o = run (e, silence (2), p); (void) a;
    { NOTE ("largest step %.4f", maxStep (o.l, 0, S (2))); check ("no click when content is swapped", maxStep (o.l, 0, S (2)) < 0.03, b); }
    check ("... and the new content plays", Spec (o.l, S (0.6)).near (220, 6) > 0.9);
}

static void midi()
{
    Engine e; e.prepare (SR); Params p = clean(); p.instrument = true; p.sizeMs = 120; p.noteAttackMs = 5; p.noteReleaseMs = 100;
    const Sig idle = run (e, sine (3, 500, 0.4f), p); check ("no notes, no sound", rms (idle.l, 0, S (3)) == 0.0);
    p.freeze = true; run (e, silence (0.1), p);
    e.noteOn (60, 0.8f); e.noteOn (67, 0.8f); e.noteOn (72, 0.8f); const Sig o = run (e, silence (3), p); const Spec s (o.l, S (1));
    { NOTE ("500 Hz %.2f, 749 Hz %.2f, 1000 Hz %.2f", s.near (500), s.near (749.2), s.near (1000)); check ("a chord: every note has its own pitch", s.near (500) > 0.12 && s.near (749.2) > 0.12 && s.near (1000) > 0.12 && s.near (500) + s.near (749.2) + s.near (1000) > 0.95, b); }
    e.noteOff (60); e.noteOff (67); const Spec s2 (run (e, silence (3), p).l, S (1)); check ("released notes stop, the held one goes on", s2.near (1000) > 0.97 && e.activeVoices() == 1);
    e.setSustain (true); e.noteOff (72); run (e, silence (1), p); const bool heldByPedal = e.activeVoices() == 1; e.setSustain (false); const Sig rel = run (e, silence (1), p); check ("sustain pedal", heldByPedal && e.activeVoices() == 0 && rms (rel.l, S (0.5), S (1)) < 1e-4);
    { e.noteOn (60, 1); e.setBend (2); const Spec sb (run (e, silence (3), p).l, S (1)); check ("pitch bend", sb.near (500 * std::pow (2, 2 / 12.0), 2) > 0.95); e.setBend (0); e.allNotesOff(); run (e, silence (1), p); }
    p.scale = 2; p.root = 0; { e.noteOn (61, 1); const Spec sq (run (e, silence (3), p).l, S (1)); check ("Quantize moves C# to C in C major", sq.near (500, 2) > 0.95); e.allNotesOff(); run (e, silence (1), p); } p.scale = 0;
    e.setBend (-24);          // low notes: a click stands out from the tone's own slope
    double w = 0; for (int k = 0; k < 40; ++k) { e.noteOn (40 + k, 0.5f); w = std::max (w, maxStep (run (e, silence (0.02), p).l, 0, S (1))); } { NOTE ("%d voices, largest step %.3f", e.activeVoices(), w); check ("40 held notes: voices are stolen without clicks", e.activeVoices() == 16 && w < 0.08, b); }
    p.instrument = false; run (e, silence (1), p); check ("leaving instrument mode releases the notes", e.activeVoices() == 0);
}

static void latency()
{
    // onset: silence, then a tone. How long until the wet output reacts?
    Sig in = silence (1); const Sig t = sine (1, 1000, 0.5f); in.l.insert (in.l.end(), t.l.begin(), t.l.end()); in.r = in.l;
    double ms[2][2];
    for (int low = 0; low < 2; ++low) for (int up = 0; up < 2; ++up)
    {
        Engine e; e.prepare (SR); Params p = clean(); p.sprayMs = 0; p.sizeMs = 200; p.density = 32; p.attack = 0.02f; p.lowLatency = low != 0; p.semis = up ? 12.0f : 0.0f;
        const Sig o = run (e, in, p, 64); size_t i = S (1); while (i < o.l.size() && std::fabs (o.l[i]) < 0.02f) ++i; ms[low][up] = ((double) i / SR - 1) * 1000;
    }
    { NOTE ("normal %.0f ms, low latency %.1f ms; +12 st: %.0f / %.0f ms", ms[0][0], ms[1][0], ms[0][1], ms[1][1]);
    check ("Low latency mode reacts at once at the original pitch", ms[1][0] < 5 && ms[0][0] > 150 && ms[1][1] < ms[0][1] - 100, b); }
    Engine e; e.prepare (SR); Params p = clean(); p.sprayMs = 0; p.lowLatency = true; const Sig o = run (e, sine (3, 440, 0.4f), p); p.freeze = true; const Sig f = run (e, silence (2), p);
    { NOTE ("live %.3f, frozen %.3f, rms %.3f", maxStep (o.l, S (1), S (3)), maxStep (f.l, 0, S (2)), rms (f.l, S (1), S (2))); check ("Low latency + Freeze: grains at the write head finish cleanly", maxStep (f.l, 0, S (2)) < 0.05 && rms (f.l, S (1), S (2)) > 0.1, b); }
}

static void pad()
{
    Sig s; s.l.resize (S (7)); const double f[5] = { 110, 164.8, 220, 261.6, 329.6 };
    for (size_t i = 0; i < s.l.size(); ++i) { double v = 0; for (double ff : f) for (int h = 1; h <= 6; ++h) v += std::sin (2 * kPi * ff * h * (double) i / SR + ff) / h; s.l[i] = (float) (v * 0.08); } s.r = s.l;
    const double ref = rms (s.l, S (2), S (7));
    auto t = [&] (const char* n, const Params& p, double want) { Engine e; e.prepare (SR); const Sig o = run (e, s, p); const double d = dB (rms (o.l, S (2), S (7)) / ref), c = Spec (o.l, S (3)).conc(); NOTE ("tonal concentration %.3f, level %+.1f dB", c, d); check (n, c > want && std::fabs (d) < 2, b); };
    t ("defaults: a held chord stays a clean pad (v1: 0.94)", Params(), 0.7);
    t ("blur 0 / decay 0: practically the same chord (v1: 0.998)", clean(), 0.97);
    Params p = clean(); p.semis = 7; t ("transposed +7: still steady", p, 0.95);
}

static void cost()
{
    auto time = [] (const char* name, const Params& p, int notes, double limit)
    {
        Engine e; e.prepare (SR); const Sig in = noise (5.0, 0.2f); run (e, in, p, 256); for (int k = 0; k < notes; ++k) e.noteOn (55 + k, 1);
        double best = 1e9; for (int k = 0; k < 3; ++k) { const auto t0 = std::chrono::steady_clock::now(); run (e, in, p, 256); best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count()); }
        NOTE ("%s: %.1f %% of one core", name, best / 5 * 100); check ("cost", best / 5 * 100 < limit, b);
    };
    Params p; time ("defaults", p, 0, 8); p.density = 64; p.sizeMs = 450; p.blur = 1; p.decay = 1; time ("64 long grains, all pitched and filtered", p, 0, 15);
    p.sizeMs = 25; time ("64 short grains (most triggers)", p, 0, 15); p.sizeMs = 230; p.instrument = true; time ("8 notes, 192 grains", p, 8, 40);
}

int main (int argc, char** argv)
{
    const struct { const char* n; void (*f)(); } all[] = { { "level", level }, { "safety", safety }, { "sched", sched }, { "pitch", pitch }, { "stereo", stereo }, { "freeze", freeze }, { "content", content }, { "midi", midi }, { "latency", latency }, { "pad", pad }, { "cost", cost } };
    for (const auto& g : all) { bool want = argc < 2; for (int i = 1; i < argc; ++i) want = want || std::strcmp (argv[i], g.n) == 0; if (want) { std::printf ("-- %s\n", g.n); g.f(); } }
    std::printf ("%s (%d failures)\n", failures ? "SOME TESTS FAILED" : "ALL TESTS PASSED", failures);
    return failures ? 1 : 0;
}
