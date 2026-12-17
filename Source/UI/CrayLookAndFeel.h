#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace cray
{

namespace colours
{
    const juce::Colour background   { 0xff0d0e11 };
    const juce::Colour panel        { 0xff16181d };
    const juce::Colour panelBorder  { 0xff2a2e36 };
    const juce::Colour selection    { 0xff263443 };
    const juce::Colour text         { 0xffe9ecf1 };
    const juce::Colour textDim      { 0xff99a1ae };
    const juce::Colour accent       { 0xff4cc9f0 };
    const juce::Colour record       { 0xffff3b4e };
    const juce::Colour good         { 0xff45d483 };
    const juce::Colour warning      { 0xffffb020 };
}

juce::Font makeFont (float height, bool bold = false);

class CrayLookAndFeel : public juce::LookAndFeel_V4
{
public:
    CrayLookAndFeel();

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&,
                               bool isHighlighted, bool isDown) override;
};

} // namespace cray
