// Offline ray marcher for the mushroom inside the glass dome (standalone, C++17, no dependencies).
//   render_mushroom <size> <samples per axis> <dim.bmp> <lit.bmp>
// It writes the same picture twice: with the inner light low and high. The plug-in fades between them with the sound.
// Convert the results to Assets/mushroom_dim.jpg and Assets/mushroom_lit.jpg (quality 92).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

struct V { float x = 0, y = 0, z = 0; };
static V operator+ (V a, V b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static V operator- (V a, V b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static V operator* (V a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static V operator* (V a, V b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
static float dot (V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float len (V a) { return std::sqrt (dot (a, a)); }
static V norm (V a) { return a * (1.0f / std::max (1e-9f, len (a))); }
static V cross (V a, V b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static float cl (float x, float a = 0, float b = 1) { return std::min (b, std::max (a, x)); }
static float ss (float a, float b, float x) { x = cl ((x - a) / (b - a)); return x * x * (3 - 2 * x); }
static float mixf (float a, float b, float t) { return a + (b - a) * t; }
static V mixv (V a, V b, float t) { return a + (b - a) * t; }
static float smin (float a, float b, float k) { const float h = cl (0.5f + 0.5f * (b - a) / k); return mixf (b, a, h) - k * h * (1 - h); }
static float smax (float a, float b, float k) { return -smin (-a, -b, k); }

static float h3 (int x, int y, int z) { uint32_t h = (uint32_t) x * 374761393u + (uint32_t) y * 668265263u + (uint32_t) z * 2147483647u; h = (h ^ (h >> 13)) * 1274126177u; return (float) ((h ^ (h >> 16)) & 0xffffff) / 16777215.0f; }
static float noise (V p)
{
    const float fx = std::floor (p.x), fy = std::floor (p.y), fz = std::floor (p.z); const int X = (int) fx, Y = (int) fy, Z = (int) fz;
    float x = p.x - fx, y = p.y - fy, z = p.z - fz; x = x * x * (3 - 2 * x); y = y * y * (3 - 2 * y); z = z * z * (3 - 2 * z);
    auto L = [&] (int k) { return mixf (mixf (h3 (X, Y, Z + k), h3 (X + 1, Y, Z + k), x), mixf (h3 (X, Y + 1, Z + k), h3 (X + 1, Y + 1, Z + k), x), y); };
    return mixf (L (0), L (1), z);
}
static float fbm (V p, int o) { float s = 0, a = 0.5f; for (int i = 0; i < o; ++i) { s += a * noise (p); p = p * 2.03f + V { 3.1f, 1.7f, 5.3f }; a *= 0.5f; } return s; }

// ---- scene. y up, ground at 0. The stem bends a little, the cap sits tilted on top of it. ----
static const float kCapY = 1.50f;
static float bendX (float y) { const float t = y / kCapY; return 0.16f * t * t - 0.05f * std::sin (t * 3.0f); }
static float bendZ (float y) { return 0.03f * std::sin (y * 2.2f); }

static V toCap (V p)               // cap space: origin at the centre of the rim plane
{
    p = p - V { bendX (kCapY), kCapY, bendZ (kCapY) };
    const float a = -0.13f, c = std::cos (a), s = std::sin (a); p = { c * p.x - s * p.y, s * p.x + c * p.y, p.z };
    const float b = 0.16f, d = std::cos (b), e = std::sin (b); return { p.x, d * p.y - e * p.z, e * p.y + d * p.z };
}
static float ellipsoid (V p, V r) { const float k0 = len ({ p.x / r.x, p.y / r.y, p.z / r.z }), k1 = len ({ p.x / (r.x * r.x), p.y / (r.y * r.y), p.z / (r.z * r.z) }); return k0 * (k0 - 1) / std::max (1e-6f, k1); }

struct Hit { float d; int id; };          // 0 cap top, 1 gills, 2 stem, 3 ground
static Hit map (V p)
{
    // cap
    V q = toCap (p);
    const float ang = std::atan2 (q.z, q.x), rad = std::sqrt (q.x * q.x + q.z * q.z);
    const float wob = 0.022f * std::sin (ang * 3 + 0.7f) + 0.013f * std::sin (ang * 7 + 2.1f) + 0.006f * std::sin (ang * 13);
    q.y -= wob * ss (0.3f, 0.8f, rad);
    float outer = ellipsoid (q - V { 0, -0.06f, 0 }, { 0.80f, 0.66f, 0.80f });
    outer = smin (outer, ellipsoid (q - V { 0, 0.47f, 0 }, { 0.25f, 0.21f, 0.25f }), 0.20f);          // soft umbo
    const float inner = ellipsoid (q - V { 0, -0.17f, 0 }, { 0.775f, 0.50f, 0.775f });
    float cap = smax (outer, -(q.y + 0.05f + 0.05f * ss (0.45f, 0.8f, rad)), 0.03f);
    cap = smax (cap, -inner, 0.025f);
    Hit h { cap, 0 };
    // gills: thin radial blades that fill the hollow of the cap
    const float n = 84.0f, a = std::fabs (std::fmod (ang * n / 6.2831853f + 1000.0f, 1.0f) - 0.5f) / n * 6.2831853f * rad;
    float gill = std::max (a - 0.0045f - 0.004f * ss (0.2f, 0.8f, rad), inner - 0.012f);
    gill = std::max (gill, -(q.y + 0.055f + 0.10f * (1 - ss (0.10f, 0.72f, rad)) * -1.0f));
    gill = std::max (gill, rad - 0.765f);
    if (gill * 0.7f < h.d) h = { gill * 0.7f, 1 };
    // stem
    { const V s = p - V { bendX (p.y), 0, bendZ (p.y) }; const float t = cl (p.y / kCapY), r = mixf (0.135f, 0.070f, std::pow (t, 0.55f)) + 0.05f * std::exp (-std::max (0.0f, p.y) * 7.0f) + 0.02f * ss (0.85f, 1.05f, t);
      const float sa = std::atan2 (s.z, s.x), fib = 0.0035f * std::sin (sa * 17 + 5 * noise ({ sa * 2, p.y * 2.5f, 0 }));
      float d = std::sqrt (s.x * s.x + s.z * s.z) - r + fib; d = std::max (d, p.y - kCapY - 0.22f);
      // the thin torn ring on the stem
      const float ry = p.y - 1.06f + 0.030f * std::sin (sa * 3 + 1) + 0.5f * std::max (0.0f, len ({ s.x, 0, s.z }) - 0.08f);
      const float ring = std::max (std::fabs (ry) - 0.008f, len ({ s.x, 0, s.z }) - 0.175f - 0.012f * std::sin (sa * 9));
      d = smin (d, ring * 0.7f, 0.03f);
      if (d * 0.85f < h.d) h = { d * 0.85f, 2 }; }
    // ground: a low dark mound
    { const float g = p.y + 0.10f * (p.x * p.x + p.z * p.z) - 0.035f * fbm (p * 3.0f, 3) - 0.02f * noise (p * 14.0f); if (g * 0.7f < h.d) h = { g * 0.7f, 3 }; }
    return h;
}
static V normalAt (V p, float e) { const V a { 1, -1, -1 }, b { -1, -1, 1 }, c { -1, 1, -1 }, d { 1, 1, 1 }; return norm (a * map (p + a * e).d + b * map (p + b * e).d + c * map (p + c * e).d + d * map (p + d * e).d); }
static float shadow (V p, V dir, float tmax, float k) { float r = 1, t = 0.015f; for (int i = 0; i < 48 && t < tmax; ++i) { const float d = map (p + dir * t).d; r = std::min (r, k * d / t); if (r < 0.005f) return 0; t += cl (d, 0.012f, 0.12f); } return cl (r); }
static float ao (V p, V n) { float s = 0, w = 1; for (int i = 1; i <= 5; ++i) { const float h = 0.035f * (float) i; s += w * (h - map (p + n * h).d); w *= 0.72f; } return cl (1 - 2.2f * s); }

struct Px { V dim, lit; };
static Px shade (V ro, V rd)
{
    const V lampPos { bendX (1.2f) + 0.02f, 1.16f, 0.36f };                  // the warm light lives under the cap
    const V amber { 1.0f, 0.50f, 0.16f }, key = norm ({ -0.55f, 0.85f, 0.45f }), rim = norm ({ 0.75f, 0.45f, -0.75f });
    float t = 0; Hit h { 0, -1 }; bool hit = false;
    for (int i = 0; i < 220 && t < 12; ++i) { h = map (ro + rd * t); if (h.d < 0.0006f * t * 0.4f) { hit = true; break; } t += h.d * 0.85f; }

    V base, glow;            // light from outside / light from the lamp
    if (hit)
    {
        const V p = ro + rd * t; V n = normalAt (p, 0.0016f); const V v = rd * -1.0f;
        V alb; float gloss = 24, spec = 0.05f, trans = 0;
        if (h.id == 0)
        {
            const V q = toCap (p); const float rad = std::sqrt (q.x * q.x + q.z * q.z), ang = std::atan2 (q.z, q.x);
            const float fibre = fbm ({ std::cos (ang) * 26, std::sin (ang) * 26, rad * 3 }, 4), blot = fbm (p * 5.0f, 4);
            alb = mixv ({ 0.095f, 0.040f, 0.022f }, { 0.27f, 0.145f, 0.080f }, ss (0.12f, 0.85f, rad + 0.45f * (fibre - 0.5f)));
            alb = alb * (0.62f + 0.75f * blot);
            n = norm (n + V { fibre - 0.47f, 0.3f * (blot - 0.47f), noise (p * 40.0f) - 0.5f } * 0.22f); gloss = 38; spec = 0.20f; trans = 0.55f * ss (0.35f, 0.82f, rad);
        }
        else if (h.id == 1) { alb = { 0.50f, 0.33f, 0.20f }; trans = 0.45f; }
        else if (h.id == 2) { const float f = fbm ({ p.x * 9, p.y * 2.5f, p.z * 9 }, 4); alb = mixv ({ 0.40f, 0.29f, 0.19f }, { 0.76f, 0.63f, 0.47f }, f + 0.1f) * mixf (0.55f, 1.0f, ss (0.0f, 0.5f, p.y)); trans = 0.35f; spec = 0.08f; }
        else { const float f = fbm (p * 9.0f, 4); alb = mixv ({ 0.018f, 0.014f, 0.010f }, { 0.075f, 0.058f, 0.040f }, f); n = norm (n + V { noise (p * 30.0f) - 0.5f, 0, noise (p * 31.0f + V { 9, 9, 9 }) - 0.5f } * 0.5f); }

        const float occ = ao (p, n), ks = shadow (p + n * 0.004f, key, 4, 9);
        const V half = norm (key + v);
        const float kd = std::max (0.0f, dot (n, key)) * ks, sp = std::pow (std::max (0.0f, dot (n, half)), gloss) * spec * ks;
        const float rd2 = std::pow (cl (1 - dot (n, v)), 3.0f) * std::max (0.0f, dot (n, rim) * 0.7f + 0.3f);
        base = alb * (V { 0.90f, 0.86f, 0.80f } * (0.42f * kd) + V { 0.036f, 0.034f, 0.032f } * occ) + V { 1, 0.95f, 0.88f } * sp + V { 0.60f, 0.52f, 0.44f } * (rd2 * 0.40f * occ);

        V L = lampPos - p; const float dist = len (L); L = L * (1 / dist); const float att = 1 / (0.10f + dist * dist * 1.9f);
        const float ls = shadow (p + n * 0.006f, L, dist, 5), ld = std::max (0.0f, dot (n, L)) * ls;
        // light that seeps through thin tissue: thin = little material behind the surface along the lamp direction
        float thick = 0; for (int i = 1; i <= 6; ++i) thick += std::max (0.0f, -map (p - n * (0.03f * (float) i)).d); const float thin = std::exp (-thick * 7.0f);
        const V red = alb * V { 1.25f, 0.62f, 0.32f };
        glow = alb * amber * (att * (0.60f * ld + 0.06f * occ)) + red * amber * (att * trans * thin * 0.62f);
        if (h.id == 1) glow = glow + V { 1.0f, 0.47f, 0.13f } * (0.085f * att * (0.12f + 0.88f * occ));
    }
    // dark warm haze behind and in front of everything
    { const float far = hit ? t : 8.0f; const V w = lampPos - ro; const float along = cl (dot (w, rd), 0, far), miss = len (w - rd * along);
      const float hz = 0.0085f / (0.05f + miss * miss * 2.6f);
      glow = glow + V { 1.0f, 0.46f, 0.15f } * hz;
      if (! hit) { const float g = std::exp (-3.0f * std::fabs (rd.y + 0.10f)); base = V { 0.0045f, 0.0036f, 0.0030f } * (0.4f + g); glow = glow + V { 0.10f, 0.046f, 0.016f } * (0.05f * g); }
      else { if (h.id == 3) { const V p = ro + rd * t; const float f = ss (0.35f, 1.25f, std::sqrt (p.x * p.x + p.z * p.z)); base = mixv (base, { 0.0035f, 0.0028f, 0.0023f }, f); glow = glow * (1 - 0.9f * f); } } }
    return { base + glow * 0.42f, base * 1.05f + glow * 1.7f };
}
static float tone (float x) { x *= 1.12f; x = x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f); return std::pow (cl (x), 1 / 2.2f); }

static void bmp (const char* f, int n, const std::vector<V>& im)
{
    const int row = (n * 3 + 3) & ~3, size = 54 + row * n; std::vector<uint8_t> b ((size_t) size, 0); auto w32 = [&] (int o, int v) { for (int i = 0; i < 4; ++i) b[(size_t) (o + i)] = (uint8_t) (v >> (8 * i)); };
    b[0] = 'B'; b[1] = 'M'; w32 (2, size); w32 (10, 54); w32 (14, 40); w32 (18, n); w32 (22, n); b[26] = 1; b[28] = 24;
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x)
    {
        const V c = im[(size_t) (y * n + x)]; auto* p = &b[(size_t) (54 + (n - 1 - y) * row + x * 3)]; const float d = h3 (x, y, 5) - 0.5f;       // dither: no banding in the dark
        p[2] = (uint8_t) cl (tone (c.x) * 255 + 0.5f + d, 0, 255); p[1] = (uint8_t) cl (tone (c.y) * 255 + 0.5f + d, 0, 255); p[0] = (uint8_t) cl (tone (c.z) * 255 + 0.5f + d, 0, 255);
    }
    if (FILE* o = std::fopen (f, "wb")) { std::fwrite (b.data(), 1, b.size(), o); std::fclose (o); }
}

int main (int argc, char** argv)
{
    if (argc < 5) return 2;
    const int n = std::atoi (argv[1]), aa = std::atoi (argv[2]); std::vector<V> dim ((size_t) (n * n)), lit = dim;
    const V eye { 0.25f, 0.42f, 5.4f }, at { 0.09f, 1.03f, 0 }, f = norm (at - eye), r = norm (cross (f, { 0, 1, 0 })), u = cross (r, f); const float zoom = 3.75f;
    std::atomic<int> next { 0 }; std::vector<std::thread> pool;
    for (unsigned k = 0; k < std::max (1u, std::thread::hardware_concurrency() / 2); ++k) pool.emplace_back ([&] {          // half the cores: the machine stays usable
        for (int y; (y = next++) < n;) for (int x = 0; x < n; ++x)
        {
            V a, b;
            for (int j = 0; j < aa; ++j) for (int i = 0; i < aa; ++i)
            {
                const float px = (((float) x + ((float) i + 0.5f) / (float) aa) / (float) n * 2 - 1), py = 1 - ((float) y + ((float) j + 0.5f) / (float) aa) / (float) n * 2;
                const Px c = shade (eye, norm (f * zoom + r * px + u * py)); auto lim = [] (V v) { return V { std::min (v.x, 4.0f), std::min (v.y, 4.0f), std::min (v.z, 4.0f) }; }; a = a + lim (c.dim); b = b + lim (c.lit);
            }
            dim[(size_t) (y * n + x)] = a * (1.0f / (float) (aa * aa)); lit[(size_t) (y * n + x)] = b * (1.0f / (float) (aa * aa));
        } });
    for (auto& t : pool) t.join();
    bmp (argv[3], n, dim); bmp (argv[4], n, lit);
}
