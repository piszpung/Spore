#include "PluginEditor.h"
#include "BinaryData.h"

using juce::Colour;
using juce::Graphics;
using juce::Rectangle;

namespace sporeui
{
namespace
{
const Colour kAmber { 0xffffa53f }, kText { 0xffa79a88 }, kValue { 0xffd6c9b4 }, kFaint { 0xff766c5f };

const juce::Rectangle<float> kPanel { 40, 438, 960, 180 }, kScreen { 352, 480, 312, 96 }, kDrawer { 40, 664, 960, 190 };
const juce::Rectangle<float> kFreeze { 706, 492, 92, 46 };
constexpr float kDomeX = 520, kDomeY = 220, kDomeR = 160, kGlass = 0.845f;
const juce::Rectangle<float> kLed { 905, 34, 90, 30 };

// ---- controls. Main panel first; the drawer holds the rest ----
constexpr float kRow = 724, kD = 38;
const KnobSpec kKnobs[] = {
    { "size",        "SIZE",       128, 232, 96, "Length of a grain" },
    { "density",     "DENSITY",    272, 232, 96, "How many grains sound at the same time" },
    { "pitch",       "PITCH",      768, 232, 96, "Transposition in semitones" },
    { "blur",        "BLUR",       912, 232, 96, "Random pitch per grain. What it does depends on Blur Mode: musical intervals, slight detune, or a free range of up to +-1200 cents" },
    { "position",    "POSITION",   102, 518, 52, "Where grains read: 0 % = the newest sound, 100 % = the oldest sound in the buffer" },
    { "spray",       "SPRAY",      194, 518, 52, "Scatters the grains around Position" },
    { "decay",       "DECAY",      286, 518, 52, "Grains fade and darken over their life, through their own moving filter" },
    { "mix",         "DRY / WET",  900, 514, 104, "Balance between the input and the grains (equal power)" },
    // drawer
    { "scan",        "SCAN",        88, kRow, kD, "Moves the reading place through the buffer. 1 x = original speed" },
    { "buffer",      "LENGTH",     152, kRow, kD, "How much of the past the buffer holds" },
    { "rate",        "RATE",       228, kRow, kD, "Grain triggers per second (Rate Mode: Free). Density still sets how many grains overlap" },
    { "attack",      "ATTACK",     292, kRow, kD, "Fade-in, as a share of the grain" },
    { "release",     "RELEASE",    356, kRow, kD, "Fade-out, as a share of the grain" },
    { "fine",        "FINE",       466, kRow, kD, "Fine tuning in cents" },
    { "jitter",      "JITTER",     576, kRow, kD, "Randomises when grains start" },
    { "reverse",     "REVERSE",    640, kRow, kD, "Share of grains that play backwards" },
    { "spread",      "SPREAD",     716, kRow, kD, "Fans successive grains out between left and right" },
    { "randompan",   "RND PAN",    780, kRow, kD, "Puts every grain at a random place" },
    { "width",       "WIDTH",      844, kRow, kD, "Stereo width of the wet signal, 0 = mono" },
    { "gain",        "GAIN",       940, kRow, kD, "Output level" },
    { "noteattack",  "NOTE A",     844, 798,  30, "Fade-in of a MIDI note" },
    { "noterelease", "NOTE R",     940, 798,  30, "Fade-out of a MIDI note" },
};
struct Head { const char* t; float x0, x1; };
const Head kHeads[] = { { "BUFFER", 60, 180 }, { "GRAIN", 200, 384 }, { "PITCH", 404, 528 }, { "TEXTURE", 548, 668 }, { "STEREO", 688, 872 }, { "OUTPUT", 900, 980 } };

bool inDrawer (const KnobSpec& s) { return s.y > 640.0f; }

juce::Font font (float size, bool bold = false, float kern = 0.0f)
{
   #if JUCE_WINDOWS
    static const char* name = "Segoe UI";
   #elif JUCE_MAC
    static const char* name = "Helvetica Neue";
   #else
    static const juce::String name = juce::Font::getDefaultSansSerifFontName();
   #endif
    return juce::Font (juce::FontOptions (name, size, bold ? juce::Font::bold : juce::Font::plain)).withExtraKerningFactor (kern);
}
juce::Font lightFont (float size, float kern)
{
   #if JUCE_WINDOWS
    return juce::Font (juce::FontOptions ("Segoe UI", "Light", size)).withExtraKerningFactor (kern);
   #elif JUCE_MAC
    return juce::Font (juce::FontOptions ("Helvetica Neue", "Light", size)).withExtraKerningFactor (kern);
   #else
    return font (size, false, kern);
   #endif
}

// printed lettering with a hint of depth
void print (Graphics& g, const juce::String& t, Rectangle<float> r, const juce::Font& f, Colour c, juce::Justification j = juce::Justification::centred)
{
    g.setFont (f);
    g.setColour (juce::Colours::black.withAlpha (0.55f * c.getFloatAlpha())); g.drawText (t, r.translated (0, 0.9f), j, false);
    g.setColour (c); g.drawText (t, r, j, false);
}

float physical (Graphics& g) { return g.getInternalContext().getPhysicalPixelScaleFactor(); }

void drawExact (Graphics& g, const juce::Image& im, Rectangle<float> r, float alpha = 1.0f) { g.setOpacity (alpha); g.drawImage (im, r); }

void lamp (Graphics& g, float x, float y, float r, float on)
{
    if (on > 0.02f)
    {
        juce::ColourGradient gl (kAmber.withAlpha (0.42f * on), x, y, kAmber.withAlpha (0.0f), x + r * 4.2f, y, true); gl.addColour (0.35, kAmber.withAlpha (0.13f * on));
        g.setGradientFill (gl); g.fillEllipse (x - r * 4.2f, y - r * 4.2f, r * 8.4f, r * 8.4f);
    }
    g.setColour (Colour (0xff0b0908)); g.fillEllipse (x - r * 1.42f, y - r * 1.42f, r * 2.84f, r * 2.84f);
    const Colour a = Colour (0xff3a2312).interpolatedWith (Colour (0xffffd08a), on), b = Colour (0xff1c100a).interpolatedWith (Colour (0xfff08a26), on);
    g.setGradientFill (juce::ColourGradient (a, x - r * 0.25f, y - r * 0.3f, b, x + r, y + r, true)); g.fillEllipse (x - r, y - r, 2 * r, 2 * r);
    g.setColour (juce::Colours::white.withAlpha (0.18f + 0.25f * on)); g.fillEllipse (x - r * 0.52f, y - r * 0.62f, r * 0.6f, r * 0.42f);
}
} // namespace

//======================================================================================================================
const juce::Image& Pictures::get (Kind k, int w, int h)
{
    auto& im = cache[{ (int) k, w, h }];
    if (im.isValid()) return im;
    auto photo = [&] (juce::Image& src, const void* data, int size)
    {
        if (! src.isValid()) src = juce::ImageFileFormat::loadFrom (data, (size_t) size);
        return src.rescaled (w, h, juce::Graphics::highResamplingQuality);
    };
    switch (k)
    {
        case KnobImg:  im = hw::renderKnob (w); break;
        case BezelImg: im = hw::renderBezel (w, kGlass); break;
        case GlassImg: im = hw::renderGlass (w); break;
        case KeyUp:    im = hw::renderKey (w, h, false); break;
        case KeyDown:  im = hw::renderKey (w, h, true); break;
        case MushDim:  im = photo (dim, BinaryData::mushroom_dim_jpg, BinaryData::mushroom_dim_jpgSize); break;
        case MushLit:  im = photo (lit, BinaryData::mushroom_lit_jpg, BinaryData::mushroom_lit_jpgSize); break;
    }
    return im;
}

//======================================================================================================================
Look::Look()
{
    setColour (juce::PopupMenu::backgroundColourId, Colour (0xff1b1815));
    setColour (juce::PopupMenu::textColourId, kValue);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, Colour (0xff3a322a));
    setColour (juce::PopupMenu::highlightedTextColourId, Colour (0xffffc885));
    setColour (juce::ComboBox::textColourId, kValue);
    setColour (juce::TooltipWindow::backgroundColourId, Colour (0xff1b1815));
    setColour (juce::TooltipWindow::textColourId, kValue);
    setColour (juce::TooltipWindow::outlineColourId, Colour (0xff453b31));
}
void Look::drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& b)
{
    const auto r = Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f); const float s = (float) h / 20.0f;
    g.setGradientFill (juce::ColourGradient (Colour (0xff090807), 0, 0, Colour (0xff1a1714), 0, (float) h, false)); g.fillRoundedRectangle (r, 3.0f * s);
    g.setColour (juce::Colours::white.withAlpha (b.isMouseOver (true) ? 0.16f : 0.07f)); g.drawLine (r.getX() + 3 * s, r.getBottom(), r.getRight() - 3 * s, r.getBottom(), 1.0f);
    juce::Path p; const float x = (float) w - 9.0f * s, y = (float) h * 0.5f; p.startNewSubPath (x - 2.6f * s, y - 1.3f * s); p.lineTo (x, y + 1.4f * s); p.lineTo (x + 2.6f * s, y - 1.3f * s);
    g.setColour (kFaint); g.strokePath (p, juce::PathStrokeType (1.1f * s));
}
juce::Font Look::getComboBoxFont (juce::ComboBox& b) { return font ((float) b.getHeight() * 0.62f); }
void Look::positionComboBoxText (juce::ComboBox& b, juce::Label& l) { l.setBounds (juce::roundToInt ((float) b.getHeight() * 0.2f), 0, b.getWidth() - juce::roundToInt ((float) b.getHeight() * 0.85f), b.getHeight()); l.setFont (getComboBoxFont (b)); l.setMinimumHorizontalScale (0.8f); }
juce::Font Look::getPopupMenuFont() { return font (15.0f); }
void Look::drawPopupMenuBackground (Graphics& g, int w, int h) { g.fillAll (findColour (juce::PopupMenu::backgroundColourId)); g.setColour (Colour (0xff453b31)); g.drawRect (0, 0, w, h); }

//======================================================================================================================
Knob::Knob (SporeAudioProcessor& p, Pictures& i, const KnobSpec& s)
    : juce::Slider (juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox), spec (s), proc (p), pics (i), attachment (p.apvts, s.id, *this)
{
    auto* par = p.apvts.getParameter (s.id);
    setName (par->getName (64)); setTooltip (s.tip);
    setDoubleClickReturnValue (true, par->convertFrom0to1 (par->getDefaultValue()));
    setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    setMouseDragSensitivity (220); setPaintingIsUnclipped (true);
}

void Knob::place (float s)
{
    const float w = std::max (62.0f, spec.d * 1.10f), top = spec.d * 0.5f + 3.0f, below = spec.d > 60 ? 48.0f : 34.0f;
    setBounds (Rectangle<float> (spec.x - w * 0.5f, spec.y - top, w, top + spec.d * 0.5f + below).transformedBy (juce::AffineTransform::scale (s)).toNearestInt());
}

juce::String Knob::valueText()
{
    if (juce::String (spec.id) != "blur") return getTextFromValue (getValue());
    // say what Blur really does to the grains
    const float b = (float) getValue(); const auto m = (spore::BlurMode) juce::roundToInt (proc.value ("blurmode"));
    if (b < 0.005f) return "Off";
    const auto ct = juce::String (juce::CharPointer_UTF8 ("\xc2\xb1")) + juce::String (juce::roundToInt (spore::blurDetuneCents (b, m))) + " ct";
    if (m != spore::BlurMode::Harmonic) return ct;
    return ct + (b > 0.56f ? " + 8ve 4th 5th" : b > 0.39f ? " + 8ve 4th" : b > 0.21f ? " + 8ve" : "");
}

void Knob::paint (Graphics& g)
{
    const float s = (float) getHeight() / (spec.d + 3.0f + (spec.d > 60 ? 48.0f : 34.0f)), D = spec.d * s, cx = (float) getWidth() * 0.5f, cy = 3.0f * s + D * 0.5f;
    const bool hot = isMouseOverOrDragging() && isEnabled(); const float fade = dim ? 0.38f : 1.0f;
    const int px = juce::jmax (8, juce::roundToInt (D * physical (g)));
    drawExact (g, pics.get (Pictures::KnobImg, px, px), { cx - D * 0.5f, cy - D * 0.5f, D, D });

    // position mark: a milled groove filled with paint
    const auto rp = getRotaryParameters(); const float a = rp.startAngleRadians + (float) valueToProportionOfLength (getValue()) * (rp.endAngleRadians - rp.startAngleRadians);
    const float R = D * 0.5f, r0 = R * (spec.d > 60 ? 0.46f : 0.30f), r1 = R * 0.69f, sx = std::sin (a), sy = -std::cos (a), w = std::max (1.3f * s, R * 0.050f);
    const juce::Line<float> mark (cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1);
    juce::Path p; p.startNewSubPath (mark.getStart()); p.lineTo (mark.getEnd()); const juce::PathStrokeType wide (w * 1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), thin (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    g.setColour (Colour (0xff0a0807).withAlpha (0.75f)); g.strokePath (p, wide);
    g.setColour ((hot ? kAmber : Colour (0xffe9dcc4)).withMultipliedAlpha (fade)); g.strokePath (p, thin);

    const bool big = spec.d > 60; const float y = cy + R + (big ? 14.0f : 7.0f) * s, W = (float) getWidth();
    const auto name = juce::String (spec.label);
    if (big)
    {
        print (g, name, { 0, y, W, 14 * s }, font (12.5f * s, false, 0.17f), kText);
        print (g, valueText(), { -30 * s, y + 15 * s, W + 60 * s, 16 * s }, font (13.5f * s), hot ? kAmber : kValue);
    }
    else
    {
        print (g, name, { 0, y, W, 12 * s }, font (10.6f * s, false, 0.12f), kText.withMultipliedAlpha (fade));
        print (g, valueText(), { 0, y + 12 * s, W, 13 * s }, font (11.6f * s), (hot ? kAmber : kValue).withMultipliedAlpha (fade));
    }
}

//======================================================================================================================
KeyButton::KeyButton (SporeAudioProcessor& p, Pictures& i) : juce::Button ("Freeze"), pics (i), attachment (p.apvts, "freeze", *this)
{
    setClickingTogglesState (true); setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip ("Holds the buffer: recording stops and the grains go on living from the captured sound. It is saved with the project");
}
void KeyButton::paintButton (Graphics& g, bool over, bool down)
{
    const float s = (float) getWidth() / 92.0f, w = (float) getWidth(), h = 46.0f * s, ph = physical (g); const bool on = getToggleState(), in = down || on;
    drawExact (g, pics.get (in ? Pictures::KeyDown : Pictures::KeyUp, juce::roundToInt (w * ph), juce::roundToInt (h * ph)), { 0, 0, w, h });
    const float lit = on ? (waiting ? 0.35f : 1.0f) : 0.0f; const auto bar = Rectangle<float> (w * 0.5f - 15 * s, h * 0.5f - 2 * s + (in ? 0.8f * s : 0), 30 * s, 4 * s);
    if (lit > 0) for (int k = 5; k > 0; --k) { g.setColour (kAmber.withAlpha (0.055f * lit)); g.fillRoundedRectangle (bar.expanded (2.2f * s * (float) k), 2 * s + 2.2f * s * (float) k); }
    g.setColour (Colour (0xff0a0807)); g.fillRoundedRectangle (bar.expanded (1.2f * s), 3 * s);
    g.setColour (Colour (over && ! on ? 0xff6a4120 : 0xff40280f).interpolatedWith (Colour (0xffffc878), lit)); g.fillRoundedRectangle (bar, 2 * s);
    print (g, "FREEZE", { 0, h + 9 * s, w, 14 * s }, font (12.5f * s, false, 0.17f), on ? Colour (0xffe8b87a) : kText);
}

void LampButton::paintButton (Graphics& g, bool over, bool)
{
    const float s = (float) getHeight() / 20.0f;
    lamp (g, 9 * s, 10 * s, 3.0f * s, getToggleState() ? 1.0f : 0.0f);
    print (g, getName(), { 21 * s, 0, (float) getWidth() - 21 * s, (float) getHeight() }, font (10.6f * s, false, 0.10f), over ? kValue : kText, juce::Justification::centredLeft);
}

//======================================================================================================================
void Dome::advance (float dt, float level, int grains, bool held)
{
    auto glide = [dt] (float& v, float to, float rate) { v += (to - v) * std::min (1.0f, dt * rate); };
    time += dt; glide (still, held ? 1.0f : 0.0f, 3.0f); drift += dt * (1.0f - 0.85f * still);
    const float want = juce::jlimit (0.0f, 1.0f, std::sqrt (level) * 1.15f); glide (glow, want, want > glow ? 7.0f : 1.8f);
    glide (amount, juce::jlimit (0.0f, 1.0f, (float) grains / 40.0f) * (level > 0.002f ? 1.0f : 0.15f), 2.0f);
}

void Dome::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat(); const float R = r.getWidth() * 0.5f, G = R * kGlass, ph = physical (g), cx = r.getCentreX(), cy = r.getCentreY(), s = R / kDomeR;
    const auto inside = r.withSizeKeepingCentre (2 * G, 2 * G); const int gp = juce::roundToInt (2 * G * ph), bp = juce::roundToInt (2 * R * ph);
    {
        juce::Graphics::ScopedSaveState save (g); juce::Path c; c.addEllipse (inside.reduced (0.5f)); g.reduceClipRegion (c);
        drawExact (g, pics.get (Pictures::MushDim, gp, gp), inside);
        const float breathe = 0.5f + 0.5f * std::sin (time * 0.7f);
        drawExact (g, pics.get (Pictures::MushLit, gp, gp), inside, juce::jlimit (0.0f, 1.0f, 0.10f + 0.80f * glow + 0.12f * still + 0.05f * breathe));
        // dust in the light: slow, few, and only as many as there are grains
        for (int i = 0; i < 30; ++i)
        {
            const float a = juce::jlimit (0.0f, 1.0f, amount * 34.0f - (float) i + 4.0f); if (a <= 0) break;
            const float h1 = std::fmod ((float) i * 0.6180f, 1.0f), h2 = std::fmod ((float) i * 0.7549f + 0.3f, 1.0f), h3 = std::fmod ((float) i * 0.5698f + 0.7f, 1.0f);
            const float life = std::fmod (drift * (0.030f + 0.035f * h3) + h2, 1.0f), x = cx + G * ((h1 - 0.5f) * 1.25f + 0.05f * std::sin (drift * (0.3f + h2) + h3 * 6.0f)), y = cy + G * (0.62f - 1.25f * life);
            const float d = std::hypot (x - cx, y - (cy + 0.02f * G)) / G, al = a * std::sin (life * 3.14159f) * (0.16f + 0.55f * glow) * juce::jlimit (0.0f, 1.0f, 1.15f - d), q = (0.55f + 0.85f * h3) * s;
            g.setColour (Colour (0xffffc27a).withAlpha (al * 0.22f)); g.fillEllipse (x - q * 2.4f, y - q * 2.4f, q * 4.8f, q * 4.8f);
            g.setColour (Colour (0xffffdcae).withAlpha (al)); g.fillEllipse (x - q, y - q, 2 * q, 2 * q);
        }
    }
    drawExact (g, pics.get (Pictures::GlassImg, gp, gp), inside);
    drawExact (g, pics.get (Pictures::BezelImg, bp, bp), r);
}

//======================================================================================================================
Display::Display (SporeAudioProcessor& p) : proc (p), position (*p.apvts.getParameter ("position"), [] (float) {})
{
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    setTooltip ("The captured sound, newest on the right. Drag to set Position. Drop an audio file here to load it into the buffer");
}
void Display::advance() { proc.getView (view); proc.getWaveform (wave.data(), (int) wave.size()); repaint(); }
void Display::mouseDown (const juce::MouseEvent& e) { position.beginGesture(); mouseDrag (e); }
void Display::mouseDrag (const juce::MouseEvent& e) { const float m = (float) getWidth() * 0.03f; position.setValueAsPartOfGesture (juce::jlimit (0.0f, 1.0f, 1.0f - ((float) e.x - m) / ((float) getWidth() - 2 * m))); }
void Display::mouseUp (const juce::MouseEvent&) { position.endGesture(); }
void Display::mouseDoubleClick (const juce::MouseEvent&) { position.setValueAsCompleteGesture (0.0f); }

void Display::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat(); const float s = r.getWidth() / kScreen.getWidth(), m = r.getWidth() * 0.03f, w = r.getWidth() - 2 * m, mid = r.getHeight() * 0.44f, half = r.getHeight() * 0.33f;
    g.setGradientFill (juce::ColourGradient (Colour (0xff060505), 0, 0, Colour (0xff11100e), 0, r.getHeight(), false)); g.fillRoundedRectangle (r, 5 * s);

    // grains read around the play position
    const float px = m + w * juce::jlimit (0.0f, 1.0f, view.playhead);
    const int n = (int) wave.size(); const float step = w / (float) n;
    juce::RectangleList<float> bars;
    for (int i = 0; i < n; ++i) { const float h = std::max (0.45f * s, half * std::min (1.0f, std::pow (wave[(size_t) i], 0.65f))); bars.addWithoutMerging ({ m + step * ((float) i + 0.18f), mid - h, step * 0.64f, 2 * h }); }
    g.setGradientFill (juce::ColourGradient (Colour (0xff8a5a2b), 0, mid, Colour (0xffd08a44).withAlpha (view.held ? 0.95f : 0.70f), 0, mid - half, false)); g.fillRectList (bars);
    for (int i = 0; i < view.numGrains; ++i)
    {
        const auto& v = view.grains[(size_t) i]; const float x = m + w * v.place, y = mid + v.pan * half * 0.85f, q = 1.5f * s;
        g.setColour (Colour (0xffffe2b8).withAlpha (0.75f * juce::jlimit (0.0f, 1.0f, v.env))); g.fillEllipse (x - q, y - q, 2 * q, 2 * q);
    }
    g.setColour (Colour (0xfff2e3c8).withAlpha (0.55f)); g.fillRect (px - 0.5f * s, r.getY() + 7 * s, 1.0f * s, mid + half - 5 * s);

    // glass over the display
    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.055f), 0, 0, juce::Colours::white.withAlpha (0.0f), r.getWidth() * 0.35f, r.getHeight() * 0.7f, false)); g.fillRoundedRectangle (r, 5 * s);

    const auto line = Rectangle<float> (m, r.getHeight() - 17 * s, w, 13 * s); const auto f = font (10.6f * s, false, 0.05f);
    const float back = view.lookbackMs; const auto t = back < 1000 ? juce::String (juce::roundToInt (back)) + " ms" : juce::String (back / 1000, 2) + " s";
    g.setFont (f); g.setColour (kFaint.brighter (0.15f));
    g.drawText (dropping ? "Drop to load" : (view.held ? "Reading " : "Lookback ") + t, line, juce::Justification::centredLeft, false);
    g.drawText (juce::String (view.windowSec, 1) + " s", line, juce::Justification::centredRight, false);
    if (view.held || view.armed) { g.setColour (kAmber.withAlpha (0.85f)); g.drawText (view.held ? "Frozen" : "Waiting for sound", line, juce::Justification::centred, false); }
}
} // namespace sporeui

//======================================================================================================================
using namespace sporeui;

SporeEditor::SporeEditor (SporeAudioProcessor& p) : juce::AudioProcessorEditor (&p), proc (p), dome (pics), display (p), freeze (p, pics)
{
    setLookAndFeel (&look); setOpaque (true);
    for (const auto& s : kKnobs) { knobs.push_back (std::make_unique<Knob> (p, pics, s)); addChildComponent (*knobs.back()); }
    addAndMakeVisible (dome); addAndMakeVisible (display); addAndMakeVisible (freeze);

    addChoice ("ratemode", { 206, 796, 76, 20 }, "Auto: triggers follow Density and Size. Free: Rate in Hz. Sync: note values of the host");
    addChoice ("division", { 290, 796, 76, 20 }, "Note value between two triggers (Rate Mode: Sync)");
    addChoice ("scale", { 404, 796, 76, 20 }, "Snaps the pitch of every grain to a scale. In Effect mode the incoming pitch counts as the root");
    addChoice ("root", { 486, 796, 42, 20 }, "Root of the scale (MIDI mode)");
    addChoice ("blurmode", { 562, 796, 92, 20 }, "Harmonic: octaves, fourths, fifths. Detune: up to +-50 cents. Free: any pitch up to +-1200 cents");
    addChoice ("mode", { 716, 796, 72, 20 }, "Effect: grains play all the time. MIDI: notes play the captured sound, C4 (60) = original pitch");
    addChildComponent (lowLatency);
    lowLatency.setTooltip ("Grains read right behind the input instead of one grain length back. Grains that are pitched up still need a short distance");
    lowAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, "lowlatency", lowLatency);
    more.setTooltip ("Show or hide the detailed controls"); more.setButtonText ("More"); more.setAlpha (0.0f);          // drawn on the plate
    more.setMouseCursor (juce::MouseCursor::PointingHandCursor); more.onClick = [this] { setAdvanced (! open); }; addAndMakeVisible (more);

    open = (bool) p.apvts.state.getProperty ("uiOpen", false);
    const int w = juce::jlimit (620, 2080, (int) p.apvts.state.getProperty ("uiWidth", 936));
    applyLimits(); setResizable (true, true); setSize (w, juce::roundToInt ((float) w * (open ? kHOpen : kH) / kW));
    updateDimming(); startTimerHz (30);
}
SporeEditor::~SporeEditor() { stopTimer(); setLookAndFeel (nullptr); }

void SporeEditor::addChoice (const char* id, Rectangle<float> r, const char* tip)
{
    Choice c; c.box = std::make_unique<juce::ComboBox>(); c.r = r;
    if (auto* par = dynamic_cast<juce::AudioParameterChoice*> (proc.apvts.getParameter (id))) { c.box->addItemList (par->choices, 1); c.box->setName (par->getName (64)); }
    c.box->setTooltip (tip); c.att = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, id, *c.box);
    addChildComponent (*c.box); choices.push_back (std::move (c));
}

void SporeEditor::applyLimits()
{
    const double ratio = (double) kW / (double) (open ? kHOpen : kH);
    setResizeLimits (620, juce::roundToInt (620 / ratio), 2080, juce::roundToInt (2080 / ratio)); getConstrainer()->setFixedAspectRatio (ratio);
}
void SporeEditor::setAdvanced (bool o)
{
    if (o == open) return;
    open = o; proc.apvts.state.setProperty ("uiOpen", open, nullptr); plateStale = true;
    applyLimits(); setSize (getWidth(), juce::roundToInt ((float) getWidth() * (open ? kHOpen : kH) / kW)); resized(); repaint();
}

void SporeEditor::resized()
{
    const float s = scale(); auto at = [s] (Rectangle<float> r) { return r.transformedBy (juce::AffineTransform::scale (s)).toNearestInt(); };
    for (auto& k : knobs) { k->place (s); k->setVisible (open || ! inDrawer (k->spec)); }
    for (auto& c : choices) { c.box->setBounds (at (c.r)); c.box->setVisible (open); }
    lowLatency.setBounds (at ({ 62, 796, 124, 20 })); lowLatency.setVisible (open);
    dome.setBounds (at ({ kDomeX - kDomeR, kDomeY - kDomeR, 2 * kDomeR, 2 * kDomeR })); display.setBounds (at (kScreen.reduced (4)));
    freeze.setBounds (at (kFreeze.withHeight (72))); more.setBounds (at ({ 470, 624, 100, 24 }));
    proc.apvts.state.setProperty ("uiWidth", getWidth(), nullptr);
    pics.clear(); lastResize = juce::Time::getMillisecondCounter(); plateStale = true;
}

void SporeEditor::paint (Graphics& g)
{
    const float s = scale(), ph = s * physical (g), H = open ? kHOpen : kH;
    // While the window is being dragged the old picture is stretched; it is rendered again when the size settles.
    const bool first = ! plate.isValid() || std::fabs ((float) plate.getHeight() / (float) plate.getWidth() - H / kW) > 0.01f;
    if (first || (plateStale && juce::Time::getMillisecondCounter() - lastResize > 150) || (! plateStale && std::abs (plate.getWidth() - juce::roundToInt (kW * ph)) > 1))
    {
        hw::Plate p; p.h = H; p.recesses = { { kPanel, 11, 0.55f }, { kScreen, 9, 1.8f }, { kFreeze.expanded (4), 9, 1.7f } };
        if (open) p.recesses.push_back ({ kDrawer, 11, 0.55f });
        p.rounds.push_back ({ { kDomeX, kDomeY }, kDomeR, 0.8f });
        for (const auto& k : kKnobs) if (open || ! inDrawer (k)) p.rounds.push_back ({ { k.x, k.y }, k.d * 0.5f, 1.0f });
        plate = hw::renderPlate (p, ph); plateStale = false;
    }
    g.setImageResamplingQuality (plateStale ? juce::Graphics::lowResamplingQuality : juce::Graphics::highResamplingQuality);
    drawExact (g, plate, getLocalBounds().toFloat());

    g.addTransform (juce::AffineTransform::scale (s));
    // engraved scales
    for (const auto& k : kKnobs)
    {
        if (inDrawer (k)) continue;
        const bool big = k.d > 60; const float R = k.d * 0.5f;
        for (int i = 0; i <= 10; ++i)
        {
            if (! big && i % 10 != 0) continue;
            const float a = juce::MathConstants<float>::pi * (1.25f + 1.5f * (float) i / 10.0f), sx = std::sin (a), sy = -std::cos (a), r0 = R + (big ? 6.5f : 5.0f), r1 = r0 + (big ? (i % 5 == 0 ? 6.0f : 3.6f) : 3.0f);
            g.setColour (juce::Colours::black.withAlpha (0.55f)); g.drawLine (k.x + sx * r0, k.y + sy * r0 + 0.8f, k.x + sx * r1, k.y + sy * r1 + 0.8f, 1.0f);
            g.setColour (kText.withAlpha (i % 5 == 0 ? 0.75f : 0.42f)); g.drawLine (k.x + sx * r0, k.y + sy * r0, k.x + sx * r1, k.y + sy * r1, 1.0f);
        }
    }
    print (g, "spore", { 56, 30, 160, 34 }, lightFont (33, 0.05f), Colour (0xffd9ccb7), juce::Justification::centredLeft);
    print (g, "v2", { 128, 42, 40, 16 }, font (11, false, 0.08f), kFaint, juce::Justification::centredLeft);
    print (g, "INPUT", { 905, 40, 58, 16 }, font (11, false, 0.16f), kText, juce::Justification::centredRight);
    lamp (g, 978, 48, 3.8f, std::max (0.0f, ledShown));

    const auto mc = more.isOver() ? kValue : kFaint; print (g, open ? "LESS" : "MORE", { 470, 624, 86, 24 }, font (10.6f, false, 0.18f), mc);
    juce::Path chev; const float cy = 636.5f, dir = open ? -1.0f : 1.0f; chev.startNewSubPath (540, cy - 1.8f * dir); chev.lineTo (543.6f, cy + 1.8f * dir); chev.lineTo (547.2f, cy - 1.8f * dir); g.setColour (mc); g.strokePath (chev, juce::PathStrokeType (1.2f));

    if (open)
    {
        for (const auto& h : kHeads)
        {
            print (g, h.t, { h.x0, 674, h.x1 - h.x0, 14 }, font (10.2f, true, 0.20f), kFaint.brighter (0.25f));
            g.setColour (kFaint.withAlpha (0.25f)); g.fillRect (h.x0, 691.0f, h.x1 - h.x0, 0.8f);
        }
        print (g, "MODE", { 660, 796, 50, 20 }, font (10.6f, false, 0.12f), kText, juce::Justification::centredRight);
    }
}

void SporeEditor::updateDimming()
{
    const int rate = juce::roundToInt (proc.value ("ratemode")); const bool midi = proc.value ("mode") > 0.5f, scaleOn = proc.value ("scale") > 0.5f;
    for (auto& k : knobs)
    {
        const juce::String id (k->spec.id);
        if (id == "rate") k->setDim (rate != 1); else if (id == "noteattack" || id == "noterelease") k->setDim (! midi);
    }
    choices[1].box->setAlpha (rate == 2 ? 1.0f : 0.38f); choices[3].box->setAlpha (midi && scaleOn ? 1.0f : 0.38f);
}

void SporeEditor::timerCallback()
{
    static constexpr float dt = 1.0f / 30.0f;
    if (plateStale && juce::Time::getMillisecondCounter() - lastResize > 170) repaint();
    advanceAnimation (dt);
}
void SporeEditor::advanceAnimation (float dt)
{
    inLevel = std::max (proc.takeInputPeak(), inLevel * std::exp (-dt * 7.0f)); outLevel = std::max (proc.takeOutputPeak(), outLevel * std::exp (-dt * 5.0f));
    display.advance(); dome.advance (dt, outLevel, display.view.numGrains, display.view.held); dome.repaint(); freeze.setWaiting (display.view.armed);
    const float led = juce::jlimit (0.0f, 1.0f, std::sqrt (inLevel) * 1.3f);
    if (std::fabs (led - ledShown) > 0.02f) { ledShown = led; repaint (kLed.transformedBy (juce::AffineTransform::scale (scale())).getSmallestIntegerContainer().expanded (2)); }
    updateDimming();
    if (juce::roundToInt (proc.value ("blurmode")) != lastBlurMode) { lastBlurMode = juce::roundToInt (proc.value ("blurmode")); for (auto& k : knobs) if (juce::String (k->spec.id) == "blur") k->repaint(); }
    if (more.isOver() != moreHot) { moreHot = more.isOver(); repaint (more.getBounds()); }
}

bool SporeEditor::isInterestedInFileDrag (const juce::StringArray& f) { return f.size() == 1 && juce::File (f[0]).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"); }
void SporeEditor::filesDropped (const juce::StringArray& f, int, int)
{
    display.dropping = false;
    if (! proc.loadFile (juce::File (f[0]))) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Spore", "This file could not be read (or it is shorter than 50 ms).");
}
