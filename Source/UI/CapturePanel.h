#pragma once

#include "Plugin/PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

namespace cray
{

/** Phase 1 interface: capture controls, what is in memory and which regions are protected.
    Everything it shows comes from CaptureManager::getView(). */
class CapturePanel : public juce::Component,
                     private juce::Timer
{
public:
    explicit CapturePanel (VocalFxProcessor&);
    ~CapturePanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Reads the current state and updates the screen. The timer calls it 15 times per second. */
    void refresh();

private:
    /** A list whose rows are drawn by a function of the panel. */
    struct ListModel : public juce::ListBoxModel
    {
        std::function<int()> countRows;
        std::function<void (juce::Graphics&, int row, juce::Rectangle<int> area, bool selected)> drawRow;
        std::function<void()> selectionChanged;

        int getNumRows() override   { return countRows ? countRows() : 0; }

        void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
        {
            if (drawRow)
                drawRow (g, row, { width, height }, selected);
        }

        void selectedRowsChanged (int) override
        {
            if (selectionChanged)
                selectionChanged();
        }
    };

    void timerCallback() override   { refresh(); }

    void send (ManualCommand);
    void showResult (const ProtectResult&);
    void showMessage (const juce::String&, juce::Colour);
    void saveSelectedPass();
    void saveLatest (double seconds);
    void retrySelectedRegion();
    void showSelectedRegionInFolder();
    void updateButtons();

    const PassInfo* getPassForRow (int row) const;
    const RegionInfo* getRegionForRow (int row) const;

    void drawPassRow (juce::Graphics&, int row, juce::Rectangle<int>, bool selected) const;
    void drawRegionRow (juce::Graphics&, int row, juce::Rectangle<int>, bool selected) const;
    void drawHeader (juce::Graphics&, juce::Rectangle<int>) const;
    void drawStatus (juce::Graphics&, juce::Rectangle<int>) const;
    juce::String getCaptureStatus (juce::Colour&) const;

    VocalFxProcessor& processor;
    CaptureView view;

    // Input meter, with a smooth fall.
    std::array<float, 2> meterLevels {};

    // Detects that the host has stopped sending audio.
    std::uint64_t lastBlockCount = 0;
    juce::uint32 lastBlockTime = 0;
    bool hostIsSendingAudio = false;
    bool isFirstRefresh = true;

    std::uint64_t selectedPass = 0;
    std::string selectedRegion;

    juce::String message;
    juce::Colour messageColour;
    juce::uint32 messageTime = 0;

    juce::TextButton recordButton { "REC" }, pauseButton { "PAUSE" }, stopButton { "STOP" }, autoButton { "AUTO" };
    juce::TextButton savePassButton { "SAVE CAPTURE" }, saveShortButton, saveLongButton;
    juce::TextButton retryButton, folderButton;
    juce::AudioProcessorValueTreeState::ButtonAttachment autoAttachment;

    ListModel passModel, regionModel;
    juce::ListBox passList, regionList;

    juce::Rectangle<int> headerArea, statusArea, passTitleArea, regionTitleArea, messageArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CapturePanel)
};

} // namespace cray
