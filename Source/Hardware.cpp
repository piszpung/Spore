#include "Hardware.h"

#include <cmath>
#include <thread>

namespace hw
{
namespace
{
constexpr float kPi = 3.14159265f;

float clamp01 (float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
float mix (float a, float b, float t) { return a + (b - a) * t; }
float smooth (float a, float b, float x) { x = clamp01 ((x - a) / (b - a)); return x * x * (3.0f - 2.0f * x); }
float gauss (float x) { return std::exp (-x * x); }

juce::uint32 hash (juce::uint32 h) { h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; h *= 3266489917u; h ^= h >> 16; return h; }
float rnd (int x, int y, juce::uint32 seed = 0) { return (float) (hash ((juce::uint32) x * 2654435761u + hash ((juce::uint32) y * 668265263u + seed)) & 0xffffff) / 16777215.0f; }

// smooth value noise, -0.5 .. 0.5
float vnoise (float x, float y, juce::uint32 seed)
{
    const float fx = std::floor (x), fy = std::floor (y); const int X = (int) fx, Y = (int) fy; float u = x - fx, v = y - fy; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v);
    return mix (mix (rnd (X, Y, seed), rnd (X + 1, Y, seed), u), mix (rnd (X, Y + 1, seed), rnd (X + 1, Y + 1, seed), u), v) - 0.5f;
}

// signed distance to a rounded rectangle and its outward normal
float roundRect (float x, float y, const juce::Rectangle<float>& r, float corner, float& nx, float& ny)
{
    const float px = x - r.getCentreX(), py = y - r.getCentreY(), qx = std::fabs (px) - r.getWidth() * 0.5f + corner, qy = std::fabs (py) - r.getHeight() * 0.5f + corner;
    const float sx = px < 0 ? -1.0f : 1.0f, sy = py < 0 ? -1.0f : 1.0f;
    if (qx > 0 && qy > 0) { const float l = std::sqrt (qx * qx + qy * qy); nx = sx * qx / l; ny = sy * qy / l; return l - corner; }
    if (qx > qy) { nx = sx; ny = 0; return qx - corner; }
    nx = 0; ny = sy; return qy - corner;
}

juce::PixelARGB argb (float r, float g, float b, float a = 1.0f)      // straight colour, premultiplied here
{
    auto q = [] (float v) { return (juce::uint8) (clamp01 (v) * 255.0f + 0.5f); };
    a = clamp01 (a); return { q (a), q (std::min (clamp01 (r), 1.0f) * a), q (clamp01 (g) * a), q (clamp01 (b) * a) };
}

// rows in parallel; at most four helper threads for a few milliseconds
template <typename F> void rows (int h, F f)
{
    const int k = juce::jlimit (1, 4, juce::SystemStats::getNumCpus() / 2);
    if (h < 200 || k == 1) { for (int y = 0; y < h; ++y) f (y); return; }
    std::vector<std::thread> t; for (int i = 0; i < k; ++i) t.emplace_back ([&, i] { for (int y = h * i / k; y < h * (i + 1) / k; ++y) f (y); });
    for (auto& x : t) x.join();
}

template <typename F> juce::Image make (int w, int h, F pixel)
{
    juce::Image img (juce::Image::ARGB, std::max (1, w), std::max (1, h), true, juce::SoftwareImageType());
    juce::Image::BitmapData d (img, juce::Image::BitmapData::writeOnly);
    rows (d.height, [&] (int y) { auto* p = reinterpret_cast<juce::PixelARGB*> (d.getLinePointer (y)); for (int x = 0; x < d.width; ++x) p[x] = pixel (x, y); });
    return img;
}

// light reflected by turned metal: bright wedges that stay with the lamp, not with the knob
float turned (float ang, float spread = 1.0f)
{
    auto lobe = [&] (float at, float w) { float d = std::fabs (std::remainder (ang - at, 2.0f * kPi)); return gauss (d / (w * spread)); };
    return 0.95f * lobe (-2.05f, 0.42f) + 0.62f * lobe (1.10f, 0.38f) + 0.20f * lobe (-0.35f, 0.30f) + 0.14f * lobe (2.75f, 0.30f);
}

struct Rgb { float r, g, b; };
}

//======================================================================================================================
juce::Image renderPlate (const Plate& pl, float s)
{
    const int W = juce::roundToInt (pl.w * s), H = juce::roundToInt (pl.h * s);
    const juce::Rectangle<float> body (7.0f, 6.0f, pl.w - 14.0f, pl.h - 15.0f);

    // Brushing: white noise dragged along x with three lengths. One row per physical pixel, so it stays fine at every scale.
    std::vector<float> brush ((size_t) (W * H));
    rows (H, [&] (int y)
    {
        juce::Random r ((juce::int64) hash ((juce::uint32) y * 7919u + 17u));
        const float row = r.nextFloat() - 0.5f, k1 = 1.0f - std::exp (-1.0f / (14.0f * s)), k2 = 1.0f - std::exp (-1.0f / (90.0f * s));
        float a = 0, b = 0; for (int i = 0; i < (int) (260 * s); ++i) { const float n = r.nextFloat() - 0.5f; a += k1 * (n - a); b += k2 * (n - b); }
        const float g1 = std::sqrt (2.0f / k1), g2 = std::sqrt (2.0f / k2);
        for (int x = 0; x < W; ++x) { const float n = r.nextFloat() - 0.5f; a += k1 * (n - a); b += k2 * (n - b); brush[(size_t) (y * W + x)] = 0.46f * a * g1 + 0.20f * b * g2 + 0.16f * row + 0.34f * n; }
    });

    const juce::Point<float> screws[] = { { 29, 28 }, { pl.w - 29, 28 }, { 29, pl.h - 31 }, { pl.w - 29, pl.h - 31 } };
    const float slot[] = { 0.5f, 2.2f, 1.25f, 2.9f };

    auto img = make (W, H, [&] (int ix, int iy)
    {
        const float x = ((float) ix + 0.5f) / s, y = ((float) iy + 0.5f) / s;
        float nx, ny; const float de = roundRect (x, y, body, 13.0f, nx, ny);
        const float aa = 0.6f / s;
        const float desk = 0.020f + 0.012f * gauss ((y - pl.h) / 60.0f);
        if (de > aa * 2) { const float sh = smooth (0.0f, 12.0f, de); const float v = desk * mix (0.25f, 1.0f, sh); return argb (v * 1.05f, v, v * 0.95f); }

        // ---- steel ----
        const float br = brush[(size_t) (iy * W + ix)];
        const float cloud = vnoise (x / 210.0f, y / 120.0f, 1) + 0.5f * vnoise (x / 70.0f, y / 38.0f, 2);
        const float u = x / pl.w, v = y / 660.0f;
        // two soft boxes above the unit, stretched by the brushing into broad horizontal bands
        float light = 0.62f * gauss ((v - 0.05f - 0.05f * u) / 0.24f) * mix (0.75f, 1.0f, gauss ((u - 0.36f) / 0.42f))
                    + 0.30f * gauss ((v - 0.62f + 0.07f * u) / 0.20f) * gauss ((u - 0.70f) / 0.50f) + 0.10f;
        light *= 1.0f + 0.22f * cloud;
        float lum = 0.112f + 0.235f * light;
        lum *= 1.0f + br * (0.20f + 0.26f * light);
        lum += 0.05f * std::max (0.0f, br - 0.55f) * light;                       // single bright fibres
        const float vig = 1.0f - 0.42f * smooth (0.30f, 0.78f, std::sqrt ((u - 0.5f) * (u - 0.5f) * 0.9f + (y / pl.h - 0.46f) * (y / pl.h - 0.46f) * 0.8f)); lum *= vig;
        const float age = clamp01 (0.5f + 1.1f * vnoise (x / 150.0f, y / 90.0f, 7) + 0.5f * vnoise (x / 26.0f, y / 16.0f, 8));
        Rgb c { lum * mix (1.0f, 1.05f, age), lum * mix (0.985f, 0.975f, age), lum * mix (0.965f, 0.885f, age) };
        auto mul = [&] (float m) { c.r *= m; c.g *= m; c.b *= m; };
        auto add = [&] (float a) { c.r += a; c.g += a * 0.965f; c.b += a * 0.91f; };

        // stains and pits, barely visible
        { const float pit = vnoise (x / 3.1f, y / 2.7f, 21) * vnoise (x / 60.0f, y / 45.0f, 22); if (pit > 0.115f) mul (1.0f - 2.6f * (pit - 0.115f)); }

        // ---- outer edge: a 3 unit chamfer, bright where it faces the lamp ----
        if (de > -4.2f)
        {
            const float in = smooth (-4.2f, -3.4f, de), up = -ny * 0.85f - nx * 0.30f;
            add (in * (up > 0 ? 0.30f * up * (0.75f + 0.5f * br) : 0.0f) * mix (0.55f, 1.0f, gauss ((u - 0.4f) / 0.4f)));
            mul (1.0f - in * (up < 0 ? 0.62f * -up : 0.0f));
            mul (mix (1.0f, 0.25f, smooth (-0.9f, 0.0f, de)));
        }
        else if (de > -6.0f) mul (1.0f - 0.22f * smooth (-6.0f, -4.2f, de));

        // ---- milled pockets ----
        for (const auto& q : pl.recesses)
        {
            float mx, my; const float d = roundRect (x, y, q.r, q.corner, mx, my);
            if (d > 3.0f) continue;
            if (d > 0.0f) { const float rim = smooth (1.9f, 0.2f, d); add (rim * (my > 0 ? 0.105f * my : 0.012f) * (0.8f + 0.5f * br)); if (my < 0) mul (1.0f - 0.30f * rim * -my); }        // lip: catches light at the lower edge
            else
            {
                const float in = -d, top = in * 1.0f;
                mul (mix (1.0f, 0.66f / (0.55f + 0.45f * q.depth), smooth (0.0f, 1.2f, in)));
                const float above = y - q.r.getY(), left = x - q.r.getX();
                mul (1.0f - 0.62f * std::exp (-above / (5.0f + 5.0f * q.depth)) - 0.20f * std::exp (-left / 7.0f) - 0.16f * std::exp (-top / 3.0f));       // shadow of the upper edge
                add (0.030f * std::exp (-(q.r.getBottom() - y) / 2.2f));
            }
        }

        // ---- contact shadows: a tight dark one and a wide soft one, away from the lamp ----
        float shade = 1.0f;
        for (const auto& k : pl.rounds)
        {
            const float dx = x - k.c.x, dy = y - k.c.y, reach = k.radius * 1.9f + 14.0f; if (std::fabs (dx) > reach || std::fabs (dy) > reach) continue;
            const float d1 = std::sqrt (dx * dx + dy * dy) - k.radius, ox = dx - k.radius * 0.13f, oy = dy - k.radius * 0.30f, d2 = std::sqrt (ox * ox + oy * oy) - k.radius;
            shade *= (1.0f - 0.72f * k.shadow * (d1 <= 0 ? 1.0f : std::exp (-d1 / (k.radius * 0.07f + 1.0f)))) * (1.0f - 0.66f * k.shadow * smooth (k.radius * 0.62f, -k.radius * 0.25f, d2));
        }
        mul (shade);

        // ---- slotted screws in countersunk holes ----
        for (int i = 0; i < 4; ++i)
        {
            const float dx = x - screws[i].x, dy = y - screws[i].y, d = std::sqrt (dx * dx + dy * dy); if (d > 14.0f) continue;
            const float R = 7.4f;
            if (d > R + 1.6f) { mul (1.0f - 0.45f * std::exp (-(d - R - 1.6f) / 1.8f)); if (dy > 0) add (0.05f * gauss ((d - R - 2.4f) / 0.7f) * dy / d); continue; }
            if (d > R) { const float t = 0.020f; c = { t, t * 0.95f, t * 0.9f }; continue; }
            const float a = std::atan2 (dy, dx), groove = 0.5f + 0.5f * std::sin (d * 7.0f);
            float m = 0.080f + 0.20f * turned (a, 1.25f) * (0.80f + 0.25f * groove); m *= mix (1.0f, 0.45f, smooth (R - 1.6f, R, d)); if (dy < 0) m += 0.10f * gauss ((d - R + 1.4f) / 0.6f) * -dy / R;
            const float sl = slot[i], ca = std::cos (sl), sa = std::sin (sl), across = -dx * sa + dy * ca;
            if (std::fabs (across) < 1.75f) { const float g = smooth (1.75f, 1.0f, std::fabs (across)); m = mix (m, 0.018f, g); m += 0.10f * gauss ((across - 1.5f) / 0.4f) * (ca > 0 ? 1.0f : 0.4f); }
            c = { m * 1.04f, m * 0.97f, m * 0.88f };
        }

        const float grain = (rnd (ix, iy, 99) - 0.5f) * 0.010f; c.r += grain; c.g += grain; c.b += grain;
        const float a = smooth (aa, -aa, de); return argb (mix (0.012f, c.r, a), mix (0.011f, c.g, a), mix (0.010f, c.b, a));
    });

    // a few long hairline scratches
    juce::Graphics g (img); juce::Random r (4711);
    g.addTransform (juce::AffineTransform::scale (s));
    juce::Path clip; clip.addRoundedRectangle (body.reduced (6), 9.0f); g.reduceClipRegion (clip);
    for (int i = 0; i < 26; ++i)
    {
        const float x = r.nextFloat() * pl.w, y = r.nextFloat() * pl.h, l = 14.0f + 90.0f * r.nextFloat() * r.nextFloat(), a = (r.nextFloat() - 0.5f) * (i % 4 == 0 ? 1.6f : 0.22f);
        bool inside = false; for (const auto& q : pl.recesses) inside = inside || q.r.contains (x, y); if (inside) continue;
        g.setColour (juce::Colour (232, 216, 192).withAlpha (0.020f + 0.045f * r.nextFloat())); g.drawLine (x, y, x + l * std::cos (a), y + l * std::sin (a), 0.55f);
    }
    return img;
}

//======================================================================================================================
juce::Image renderKnob (int px)
{
    const float R = (float) px * 0.5f, aa = 1.2f / R;
    // concentric turning marks
    std::vector<float> groove ((size_t) px + 2); for (int i = 0; i < px + 2; ++i) groove[(size_t) i] = rnd (i, 3, 5) - 0.5f;
    return make (px, px, [&] (int ix, int iy)
    {
        const float x = ((float) ix + 0.5f - R) / R, y = ((float) iy + 0.5f - R) / R, d = std::sqrt (x * x + y * y);
        if (d > 1.0f) return argb (0, 0, 0, 0);
        const float a = std::atan2 (y, x), up = -(0.88f * y + 0.40f * x) / std::max (0.001f, d);         // how much this side faces the lamp
        float m, warm = 1.0f;
        if (d > 0.80f)                                       // grip: fine vertical knurling on a steep, dark wall
        {
            const float n = px > 60 ? 96.0f : 56.0f, k = std::sin (a * n), t = (d - 0.80f) / 0.20f;
            m = 0.075f + 0.150f * std::max (0.0f, up) + 0.090f * turned (a);
            m *= 1.0f + 0.42f * k * smooth (0.0f, 0.25f, t) * smooth (1.0f, 0.8f, t);
            m *= mix (1.0f, 0.38f, smooth (0.55f, 1.0f, t)); m *= mix (0.45f, 1.0f, smooth (0.0f, 0.22f, t));
            m += 0.07f * std::max (0.0f, up) * gauss ((t - 0.62f) / 0.12f);
        }
        else if (d > 0.735f)                                 // polished chamfer
        {
            const float t = (d - 0.735f) / 0.065f; m = 0.13f + 0.58f * std::pow (std::max (0.0f, up), 2.2f) + 0.15f * std::pow (std::max (0.0f, -up), 5.0f);
            m *= 0.55f + 0.45f * std::sin (kPi * clamp01 (t));
        }
        else                                                 // turned face, slightly dished
        {
            const float g = groove[(size_t) (d * R)] * 0.55f + groove[(size_t) (d * R * 0.37f)] * 0.45f;
            const float dish = d / 0.735f;
            const float tl = turned (a + 0.10f * g, 0.92f);
            m = 0.120f + 0.400f * tl * mix (0.55f, 1.0f, smooth (0.0f, 0.35f, dish)) * (1.0f + 0.50f * g) + 0.020f * g;
            m *= 1.0f - 0.22f * y;                             // falls off towards the bottom
            m += 0.030f * gauss ((d - 0.04f) / 0.05f);
            m *= mix (1.0f, 0.72f, smooth (0.90f, 1.0f, dish)); warm = 1.02f;
        }
        m += (rnd (ix, iy, 31) - 0.5f) * 0.012f;
        return argb (m * 1.05f * warm, m * 0.985f, m * 0.90f, smooth (1.0f, 1.0f - aa, d));
    });
}

juce::Image renderBezel (int px, float inner)
{
    const float R = (float) px * 0.5f, aa = 1.4f / R;
    std::vector<float> groove ((size_t) px + 2); for (int i = 0; i < px + 2; ++i) groove[(size_t) i] = rnd (i, 9, 5) - 0.5f;
    return make (px, px, [&] (int ix, int iy)
    {
        const float x = ((float) ix + 0.5f - R) / R, y = ((float) iy + 0.5f - R) / R, d = std::sqrt (x * x + y * y);
        if (d > 1.0f || d < inner - aa) return argb (0, 0, 0, 0);
        const float a = std::atan2 (y, x), up = -(0.88f * y + 0.40f * x) / d, t = (d - inner) / (1.0f - inner);
        float m;
        if (t > 0.86f)      m = 0.09f + 0.34f * std::pow (std::max (0.0f, up), 1.6f) + 0.05f * std::max (0.0f, -up);          // outer chamfer
        else if (t > 0.36f) { const float g = groove[(size_t) (d * R)]; m = 0.105f + 0.340f * turned (a, 0.85f) * (1.0f + 0.5f * g) + 0.022f * g; m *= mix (0.72f, 1.0f, smooth (0.36f, 0.46f, t)); }
        else if (t > 0.27f) m = 0.07f + 0.30f * std::pow (std::max (0.0f, -up), 1.8f) + 0.03f;                                  // inner chamfer faces the other way
        else                m = 0.016f + 0.02f * std::max (0.0f, -up) * t;                                                      // rubber seat of the glass
        m += (rnd (ix, iy, 33) - 0.5f) * 0.010f;
        return argb (m * 1.06f, m * 0.985f, m * 0.89f, smooth (1.0f, 1.0f - aa, d) * smooth (inner - aa, inner, d));
    });
}

juce::Image renderGlass (int px)
{
    const float R = (float) px * 0.5f, aa = 1.3f / R;
    return make (px, px, [&] (int ix, int iy)
    {
        const float x = ((float) ix + 0.5f - R) / R, y = ((float) iy + 0.5f - R) / R, d2 = x * x + y * y, d = std::sqrt (d2);
        if (d > 1.0f) return argb (0, 0, 0, 0);
        // a shallow convex lens: its normal leans outwards, the reflected ray tells which lamp is seen there
        const float nx = x * 0.80f, ny = y * 0.80f, nz = std::sqrt (std::max (0.0f, 1.0f - nx * nx - ny * ny));
        const float rx = 2.0f * nz * nx, ry = 2.0f * nz * ny, rz = 2.0f * nz * nz - 1.0f;
        const float fres = 0.045f + 0.955f * std::pow (1.0f - nz, 4.0f);

        auto box = [] (float u, float v, float cx, float cy, float w, float h, float soft) { return smooth (w + soft, w, std::fabs (u - cx)) * smooth (h + soft, h, std::fabs (v - cy)); };
        float refl = 0.0f;
        const float c = std::cos (0.30f), s = std::sin (0.30f), u = rx * c + ry * s, v = -rx * s + ry * c;
        refl += 0.34f * box (u, v, -0.40f, -0.80f, 0.34f, 0.070f, 0.035f) * smooth (0.05f, -0.42f, u) * smooth (0.99f, 0.80f, d);      // long soft box, upper left
        refl += 0.040f * box (u, v, -0.42f, -0.60f, 0.24f, 0.020f, 0.06f);                                                         // its second reflection inside the glass
        refl += 0.050f * box (u, v, 0.74f, 0.52f, 0.05f, 0.10f, 0.22f);                                                             // small lamp, lower right
        refl += 0.26f * fres * smooth (0.2f, -0.9f, ry) + 0.05f * gauss ((d - 0.965f) / 0.012f) * (0.4f + std::max (0.0f, -y));
        juce::ignoreUnused (rz);

        const float amber = 0.30f * gauss ((d - 0.955f) / 0.030f) * smooth (0.15f, 0.95f, y) + 0.05f * gauss ((d - 0.90f) / 0.08f) * smooth (0.0f, 0.9f, y);        // the inner light, bent at the lower rim
        const float dark = clamp01 (0.92f * smooth (0.70f, 1.0f, d) * (1.0f - 0.25f * smooth (0.0f, 1.0f, y)) + 0.06f);

        // premultiplied: absorb first, then add light
        const float cover = smooth (1.0f, 1.0f - aa, d), al = clamp01 (dark + refl * 0.75f + amber * 0.6f);
        const float r = refl * 0.98f + amber * 1.0f, g = refl * 0.94f + amber * 0.52f, b = refl * 0.87f + amber * 0.17f;
        auto q = [&] (float t) { return (juce::uint8) (std::min (clamp01 (t), al) * cover * 255.0f + 0.5f); };
        return juce::PixelARGB ((juce::uint8) (al * cover * 255.0f + 0.5f), q (r), q (g), q (b));
    });
}

juce::Image renderKey (int w, int h, bool down)
{
    const float s = (float) h / 46.0f; const juce::Rectangle<float> body (1.0f, 1.0f, (float) w - 2.0f, (float) h - 2.0f);
    return make (w, h, [&] (int ix, int iy)
    {
        const float x = (float) ix + 0.5f, y = (float) iy + 0.5f; float nx, ny; const float d = roundRect (x, y, body, 6.0f * s, nx, ny);
        if (d > 1.0f) return argb (0, 0, 0, 0);
        const float v = y / (float) h, u = x / (float) w, up = -ny * 0.9f - nx * 0.25f, line = rnd (0, iy, 3) - 0.5f + 0.5f * vnoise (x / (30.0f * s), y * 1.7f, 4);
        float m = down ? 0.070f + 0.035f * v : 0.120f + 0.10f * gauss ((v - 0.16f) / 0.34f) * mix (0.7f, 1.0f, gauss ((u - 0.35f) / 0.4f)) - 0.028f * v;
        m *= 1.0f + 0.17f * line;
        const float e = smooth (-3.2f * s, -1.6f * s, d);
        m += e * (down ? 0.03f * std::max (0.0f, -up) : 0.17f * std::max (0.0f, up)); m *= 1.0f - e * (down ? 0.45f * std::max (0.0f, up) : 0.45f * std::max (0.0f, -up));
        m *= mix (1.0f, 0.3f, smooth (-0.9f * s, 0.2f, d));
        if (down) m *= 1.0f - 0.4f * std::exp (-y / (5.0f * s));
        return argb (m * 1.05f, m * 0.98f, m * 0.89f, smooth (0.7f, -0.7f, d));
    });
}
} // namespace hw
