// Pictures of the hardware, computed pixel by pixel at the resolution they are shown in (crisp at every scale, no bitmaps):
// the brushed steel faceplate with its recesses, screws and contact shadows, machined knobs and the glass of the dome.
// Everything here is static: it is rendered once per size and cached, never while a control moves.
#pragma once

#include <vector>
#include <juce_gui_basics/juce_gui_basics.h>

namespace hw
{
struct Recess { juce::Rectangle<float> r; float corner = 10.0f; float depth = 1.0f; };      // depth 1 = a milled pocket, more = darker
struct Round  { juce::Point<float> c; float radius = 20.0f; float shadow = 1.0f; };          // casts a contact shadow on the plate

struct Plate
{
    float w = 1040.0f, h = 660.0f;             // design units
    std::vector<Recess> recesses;
    std::vector<Round> rounds;
};

juce::Image renderPlate (const Plate&, float scale);

// machined metal knob without its position mark; `px` = diameter in pixels
juce::Image renderKnob (int px);

// bezel ring of the dome, transparent inside `inner` (0..1 of the radius)
juce::Image renderBezel (int px, float inner);

// the glass itself: reflections, dark edge, inner amber rim (premultiplied, to be drawn over the content)
juce::Image renderGlass (int px);

// rectangular key cap of the Freeze control
juce::Image renderKey (int w, int h, bool down);
} // namespace hw
