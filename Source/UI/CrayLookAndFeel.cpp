#include "UI/CrayLookAndFeel.h"

namespace cray
{

juce::Font makeFont (float height, bool bold)
{
    return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
}

CrayLookAndFeel::CrayLookAndFeel()
{
    setColour (juce::ResizableWindow::backgroundColourId, colours::background);
    setColour (juce::TextButton::buttonColourId, colours::panel.brighter (0.08f));
    setColour (juce::TextButton::buttonOnColourId, colours::accent);
    setColour (juce::TextButton::textColourOffId, colours::text);
    setColour (juce::TextButton::textColourOnId, colours::background);
    setColour (juce::ListBox::backgroundColourId, colours::panel);
    setColour (juce::ListBox::textColourId, colours::text);
    setColour (juce::ScrollBar::thumbColourId, colours::panelBorder.brighter (0.3f));
    setColour (juce::TooltipWindow::backgroundColourId, colours::panel);
    setColour (juce::TooltipWindow::textColourId, colours::text);
}

juce::Font CrayLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return makeFont (juce::jmin (14.0f, (float) buttonHeight * 0.5f), true);
}

void CrayLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& base,
                                            bool isHighlighted, bool isDown)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = base.withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.4f);

    if (isDown)
        fill = fill.darker (0.2f);
    else if (isHighlighted)
        fill = fill.brighter (0.1f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, 4.0f);
    g.setColour (button.hasKeyboardFocus (true) ? colours::accent : colours::panelBorder);
    g.drawRoundedRectangle (bounds, 4.0f, 1.0f);
}

} // namespace cray
