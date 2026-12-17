#include "UI/CapturePanel.h"

#include "UI/CrayLookAndFeel.h"

#include <cmath>

namespace cray
{

namespace
{
    constexpr int refreshRateHz = 15;
    constexpr int rowHeight = 46;
    constexpr double shortSaveSeconds = 10.0;
    constexpr double longSaveSeconds = 30.0;

    /** Source files are UTF-8, and juce::String does not assume that for plain literals. */
    juce::String text (const char* utf8)                 { return juce::String::fromUTF8 (utf8); }
    juce::String text (const std::string& utf8)          { return juce::String::fromUTF8 (utf8.c_str()); }

    juce::String formatTime (double seconds)
    {
        const auto tenths = (juce::int64) std::floor (juce::jmax (0.0, seconds) * 10.0);
        const auto minutes = tenths / 600;
        const auto rest = tenths % 600;

        return juce::String (minutes) + ":" + juce::String (rest / 10).paddedLeft ('0', 2)
             + "." + juce::String (rest % 10);
    }

    juce::String formatFrames (std::int64_t frames, double sampleRate)
    {
        return sampleRate > 0.0 ? formatTime ((double) frames / sampleRate) : juce::String ("-");
    }

    juce::String formatBpm (const TransportInfo& transport)
    {
        return transport.bpm ? juce::String (*transport.bpm, 2) + " BPM" : juce::String ("BPM desconocido");
    }

    juce::String formatProjectPosition (const TransportInfo& transport, double sampleRate)
    {
        if (! transport.projectFrame)
            return text ("posición desconocida");

        return "proyecto " + formatFrames (*transport.projectFrame, sampleRate);
    }

    juce::String describe (BoundaryReason reason)
    {
        switch (reason)
        {
            case BoundaryReason::transportStarted:      return text ("inicio de reproducción");
            case BoundaryReason::transportStopped:      return "transporte detenido";
            case BoundaryReason::loopWrap:              return text ("repetición del loop");
            case BoundaryReason::jumpForward:           return "salto adelante";
            case BoundaryReason::jumpBackward:          return text ("salto atrás");
            case BoundaryReason::rewind:                return "vuelta al inicio";
            case BoundaryReason::tempoChanged:          return "cambio de tempo";
            case BoundaryReason::timeSignatureChanged:  return text ("cambio de compás");
            case BoundaryReason::positionLost:          return text ("posición no disponible");
            case BoundaryReason::positionRecovered:     return text ("posición recuperada");
            case BoundaryReason::sourceChanged:         return "cambio de modo";
            case BoundaryReason::processingGap:         return text ("el DAW reinició el audio");
            case BoundaryReason::eventOverflow:         return "metadatos incompletos";
            case BoundaryReason::captureStarted:        return "inicio de captura";
            case BoundaryReason::captureSuspended:      return "captura suspendida";
            case BoundaryReason::streamEnded:           return "fin de la memoria";
            case BoundaryReason::none:                  break;
        }

        return {};
    }

    juce::String describe (const RegionInfo& region)
    {
        if (region.state == RegionState::isProtected && region.isIncomplete)
            return "Incompleta";

        switch (region.state)
        {
            case RegionState::recording:    return "Grabando";
            case RegionState::copying:      return "Copiando";
            case RegionState::verifying:    return "Verificando";
            case RegionState::isProtected:  return "Protegida";
            case RegionState::failed:       return "Error";
        }

        return {};
    }

    juce::Colour colourFor (const RegionInfo& region)
    {
        if (region.state == RegionState::isProtected && region.isIncomplete)
            return colours::warning;

        switch (region.state)
        {
            case RegionState::recording:    return colours::record;
            case RegionState::isProtected:  return colours::good;
            case RegionState::failed:       return colours::warning;
            case RegionState::copying:
            case RegionState::verifying:    break;
        }

        return colours::accent;
    }

    void drawRowBackground (juce::Graphics& g, juce::Rectangle<int> area, bool selected)
    {
        if (selected)
            g.fillAll (colours::selection);

        g.setColour (colours::panelBorder);
        g.fillRect (area.removeFromBottom (1));
    }

    void drawTwoLines (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title,
                       const juce::String& detail, const juce::String& right, juce::Colour rightColour)
    {
        area = area.reduced (10, 5);
        const auto rightArea = area.removeFromRight (96);

        g.setColour (rightColour);
        g.setFont (makeFont (13.0f, true));
        g.drawText (right, rightArea, juce::Justification::centredRight, true);

        g.setColour (colours::text);
        g.setFont (makeFont (14.0f, true));
        g.drawText (title, area.removeFromTop (area.getHeight() / 2), juce::Justification::centredLeft, true);

        g.setColour (colours::textDim);
        g.setFont (makeFont (12.5f));
        g.drawText (detail, area, juce::Justification::centredLeft, true);
    }
}

//==============================================================================
CapturePanel::CapturePanel (VocalFxProcessor& processorToUse)
    : processor (processorToUse),
      autoAttachment (processorToUse.getParameters(), VocalFxProcessor::autoCaptureId, autoButton)
{
    recordButton.setColour (juce::TextButton::buttonOnColourId, colours::record);
    recordButton.setColour (juce::TextButton::textColourOnId, colours::text);
    pauseButton.setColour (juce::TextButton::buttonOnColourId, colours::warning);

    recordButton.onClick = [this] { send (ManualCommand::record); };
    pauseButton.onClick  = [this]
    {
        send (view.engine.manualState == ManualState::paused ? ManualCommand::record : ManualCommand::pause);
    };
    stopButton.onClick   = [this] { send (ManualCommand::stop); };

    saveShortButton.setButtonText (text ("ÚLTIMOS 10 s"));
    saveLongButton.setButtonText (text ("ÚLTIMOS 30 s"));
    retryButton.setButtonText ("REINTENTAR");
    folderButton.setButtonText ("ABRIR CARPETA");

    savePassButton.onClick  = [this] { saveSelectedPass(); };
    saveShortButton.onClick = [this] { saveLatest (shortSaveSeconds); };
    saveLongButton.onClick  = [this] { saveLatest (longSaveSeconds); };
    retryButton.onClick     = [this] { retrySelectedRegion(); };
    folderButton.onClick    = [this] { showSelectedRegionInFolder(); };

    autoButton.setClickingTogglesState (true);

    for (auto* button : { &recordButton, &pauseButton, &stopButton, &autoButton, &savePassButton,
                          &saveShortButton, &saveLongButton, &retryButton, &folderButton })
        addAndMakeVisible (button);

    passModel.countRows = [this] { return (int) view.passes.size(); };
    passModel.drawRow = [this] (juce::Graphics& g, int row, juce::Rectangle<int> area, bool selected)
    {
        drawPassRow (g, row, area, selected);
    };
    passModel.selectionChanged = [this]
    {
        const auto* const pass = getPassForRow (passList.getSelectedRow());
        selectedPass = pass != nullptr ? pass->firstSegmentId : 0;
        updateButtons();
    };

    regionModel.countRows = [this] { return (int) view.regions.size(); };
    regionModel.drawRow = [this] (juce::Graphics& g, int row, juce::Rectangle<int> area, bool selected)
    {
        drawRegionRow (g, row, area, selected);
    };
    regionModel.selectionChanged = [this]
    {
        const auto* const region = getRegionForRow (regionList.getSelectedRow());
        selectedRegion = region != nullptr ? region->id : std::string();
        updateButtons();
    };

    passList.setModel (&passModel);
    regionList.setModel (&regionModel);

    for (auto* list : { &passList, &regionList })
    {
        list->setRowHeight (rowHeight);
        addAndMakeVisible (list);
    }

    refresh();
    startTimerHz (refreshRateHz);
}

CapturePanel::~CapturePanel()
{
    stopTimer();
    passList.setModel (nullptr);
    regionList.setModel (nullptr);
}

//==============================================================================
void CapturePanel::refresh()
{
    const auto now = juce::Time::getMillisecondCounter();
    view = processor.getCaptureManager().getView();

    if (isFirstRefresh)
    {
        // The blocks counted so far may be old. Wait for a new one before saying there is audio.
        isFirstRefresh = false;
        lastBlockCount = view.engine.blocksProcessed;
    }
    else if (view.engine.blocksProcessed != lastBlockCount)
    {
        lastBlockCount = view.engine.blocksProcessed;
        lastBlockTime = now;
        hostIsSendingAudio = view.hasStream;
    }
    else if (now - lastBlockTime > 500)
    {
        hostIsSendingAudio = false;
    }

    for (int channel = 0; channel < (int) meterLevels.size(); ++channel)
    {
        auto& level = meterLevels[(size_t) channel];
        level = juce::jmax (processor.getCaptureManager().takeInputPeak (channel), level * 0.8f);
    }

    if (message.isNotEmpty() && now - messageTime > 8000)
        message.clear();

    // Rows move as audio expires, so follow the selected item rather than its row number.
    const auto restoreSelection = [] (juce::ListBox& list, int row)
    {
        list.updateContent();

        if (row >= 0)
            list.selectRow (row, true);
        else
            list.deselectAllRows();

        list.repaint();
    };

    int passRow = -1, regionRow = -1;

    for (int row = 0; row < (int) view.passes.size(); ++row)
        if (selectedPass != 0 && getPassForRow (row)->firstSegmentId == selectedPass)
            passRow = row;

    for (int row = 0; row < (int) view.regions.size(); ++row)
        if (! selectedRegion.empty() && getRegionForRow (row)->id == selectedRegion)
            regionRow = row;

    restoreSelection (passList, passRow);
    restoreSelection (regionList, regionRow);

    updateButtons();
    repaint();
}

void CapturePanel::updateButtons()
{
    const auto state = view.engine.manualState;

    recordButton.setToggleState (state == ManualState::recording, juce::dontSendNotification);
    pauseButton.setToggleState (state == ManualState::paused, juce::dontSendNotification);

    recordButton.setEnabled (view.hasStream);
    pauseButton.setEnabled (view.hasStream && state != ManualState::idle);
    stopButton.setEnabled (view.hasStream);   // Always, so that a REC still waiting for audio can be cancelled.

    savePassButton.setEnabled (getPassForRow (passList.getSelectedRow()) != nullptr);
    saveShortButton.setEnabled (! view.passes.empty());
    saveLongButton.setEnabled (! view.passes.empty());

    const auto* const region = getRegionForRow (regionList.getSelectedRow());
    retryButton.setEnabled (region != nullptr && region->canRetry);
}

void CapturePanel::send (ManualCommand command)
{
    // A queued REC would start by itself much later, when the host sends audio again.
    if (command == ManualCommand::record && ! hostIsSendingAudio)
    {
        showMessage (text ("El DAW no está enviando audio. Actívalo y vuelve a pulsar el botón."), colours::warning);
        return;
    }

    if (! processor.sendManualCommand (command))
        showMessage (text ("El DAW no está procesando audio, así que la orden no se puede ejecutar."), colours::warning);
}

void CapturePanel::saveSelectedPass()
{
    if (selectedPass != 0)
        showResult (processor.getCaptureManager().protectPass (selectedPass));
}

void CapturePanel::saveLatest (double seconds)
{
    const auto frames = (std::int64_t) std::llround (seconds * view.sampleRate);
    showResult (processor.getCaptureManager().protectLatest (frames));
}

void CapturePanel::showResult (const ProtectResult& result)
{
    if (result.accepted)
    {
        selectedRegion = result.regionId;
        showMessage (text ("Guardando ") + formatFrames (result.numFrames, view.sampleRate) + " de audio.", colours::good);
    }
    else
    {
        showMessage (text (result.error), colours::warning);
    }

    refresh();
}

void CapturePanel::retrySelectedRegion()
{
    if (! processor.getCaptureManager().retryRegion (selectedRegion))
        showMessage (text ("Esta captura ya no se puede recuperar."), colours::warning);

    refresh();
}

void CapturePanel::showSelectedRegionInFolder()
{
    const auto* const region = getRegionForRow (regionList.getSelectedRow());

    if (region != nullptr && ! (region->location.empty() && region->unverifiedLocation.empty()))
    {
        const juce::File file (text (region->location.empty() ? region->unverifiedLocation : region->location));

        if (file.existsAsFile())
        {
            file.revealToUser();
            return;
        }

        showMessage (text ("No se encuentra el archivo: ") + file.getFullPathName(), colours::warning);
        return;
    }

    const auto folder = processor.getCaptureFolder();

    if (folder.createDirectory().wasOk())
        folder.startAsProcess();
    else
        showMessage (text ("No se pudo crear la carpeta de capturas."), colours::warning);
}

void CapturePanel::showMessage (const juce::String& newMessage, juce::Colour colour)
{
    message = newMessage;
    messageColour = colour;
    messageTime = juce::Time::getMillisecondCounter();
    repaint (messageArea);
}

const PassInfo* CapturePanel::getPassForRow (int row) const
{
    const auto count = (int) view.passes.size();   // The newest goes first on screen.
    return row >= 0 && row < count ? &view.passes[(size_t) (count - 1 - row)] : nullptr;
}

const RegionInfo* CapturePanel::getRegionForRow (int row) const
{
    const auto count = (int) view.regions.size();
    return row >= 0 && row < count ? &view.regions[(size_t) (count - 1 - row)] : nullptr;
}

//==============================================================================
void CapturePanel::resized()
{
    auto area = getLocalBounds().reduced (14);

    headerArea = area.removeFromTop (40);
    area.removeFromTop (6);

    auto controls = area.removeFromTop (38);

    for (auto* button : { &recordButton, &pauseButton, &stopButton, &autoButton })
    {
        button->setBounds (controls.removeFromLeft (84));
        controls.removeFromLeft (8);
    }

    area.removeFromTop (10);
    statusArea = area.removeFromTop (86);
    area.removeFromTop (8);

    messageArea = area.removeFromBottom (24);
    area.removeFromBottom (4);

    auto left = area.removeFromLeft ((area.getWidth() - 14) / 2);
    area.removeFromLeft (14);
    auto right = area;

    passTitleArea = left.removeFromTop (24);
    regionTitleArea = right.removeFromTop (24);

    auto passButtons = left.removeFromBottom (34);
    auto regionButtons = right.removeFromBottom (34);
    left.removeFromBottom (8);
    right.removeFromBottom (8);

    const auto third = (passButtons.getWidth() - 16) / 3;
    savePassButton.setBounds (passButtons.removeFromLeft (third));
    passButtons.removeFromLeft (8);
    saveShortButton.setBounds (passButtons.removeFromLeft (third));
    passButtons.removeFromLeft (8);
    saveLongButton.setBounds (passButtons);

    retryButton.setBounds (regionButtons.removeFromLeft ((regionButtons.getWidth() - 8) / 2));
    regionButtons.removeFromLeft (8);
    folderButton.setBounds (regionButtons);

    passList.setBounds (left);
    regionList.setBounds (right);
}

void CapturePanel::paint (juce::Graphics& g)
{
    drawHeader (g, headerArea);
    drawStatus (g, statusArea);

    g.setColour (colours::textDim);
    g.setFont (makeFont (13.0f, true));
    g.drawText ("PASADAS EN MEMORIA (" + juce::String (view.passes.size()) + ")",
                passTitleArea, juce::Justification::centredLeft, true);
    g.drawText ("CAPTURAS PROTEGIDAS (" + juce::String (view.regions.size()) + ")",
                regionTitleArea, juce::Justification::centredLeft, true);

    if (message.isNotEmpty())
    {
        g.setColour (messageColour);
        g.setFont (makeFont (13.5f));
        g.drawText (message, messageArea, juce::Justification::centredLeft, true);
    }
}

void CapturePanel::drawHeader (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto details = area.removeFromRight (250);

    g.setColour (colours::text);
    g.setFont (makeFont (20.0f, true));
    g.drawText ("CRAY LDR", area.removeFromLeft (112), juce::Justification::centredLeft, true);

    g.setColour (colours::accent);
    g.setFont (makeFont (15.0f));
    g.drawText ("VOCAL FX STUDIO", area.removeFromLeft (150), juce::Justification::centredLeft, true);

    auto statusColour = colours::textDim;
    const auto status = getCaptureStatus (statusColour);
    g.setColour (statusColour);
    g.setFont (makeFont (14.0f, true));
    g.drawFittedText (status, area, juce::Justification::centred, 1, 0.75f);

    g.setColour (colours::textDim);
    g.setFont (makeFont (13.5f));
    g.drawText (view.hasStream ? formatBpm (view.engine.transport) + "   "
                                     + juce::String (view.sampleRate / 1000.0, 1) + " kHz   "
                                     + (view.numChannels == 1 ? "mono" : text ("estéreo"))
                               : juce::String ("Sin audio"),
                details, juce::Justification::centredRight, true);
}

juce::String CapturePanel::getCaptureStatus (juce::Colour& colour) const
{
    if (processor.isCaptureMemoryUnavailable())
    {
        colour = colours::warning;
        return text ("No hay memoria RAM suficiente para capturar");
    }

    if (view.takeFailed && view.engine.manualState != ManualState::idle)
    {
        colour = colours::warning;
        return text ("LA TOMA HA FALLADO: pulsa STOP");
    }

    if (! view.hasStream || ! hostIsSendingAudio)
    {
        colour = view.engine.manualState == ManualState::idle ? colours::textDim : colours::warning;
        return text ("El DAW no está enviando audio");
    }

    if (! view.engine.captureAllowed)
    {
        colour = colours::warning;
        return text ("Captura en pausa: bypass o render offline");
    }

    if (view.engine.manualState == ManualState::recording)
    {
        colour = colours::record;
        return "GRABANDO  " + formatFrames (view.engine.takeFrames, view.sampleRate);
    }

    if (view.engine.manualState == ManualState::paused)
    {
        colour = colours::warning;
        return "EN PAUSA  " + formatFrames (view.engine.takeFrames, view.sampleRate);
    }

    if ((view.engine.activeSources & sourceAuto) != 0)
    {
        colour = colours::good;
        return text ("Captura automática activa");
    }

    if (! autoButton.getToggleState())
        return text ("Captura automática desactivada");

    return text ("Esperando a que el DAW reproduzca");
}

void CapturePanel::drawStatus (juce::Graphics& g, juce::Rectangle<int> area) const
{
    g.setColour (colours::panel);
    g.fillRoundedRectangle (area.toFloat(), 5.0f);
    g.setColour (colours::panelBorder);
    g.drawRoundedRectangle (area.toFloat().reduced (0.5f), 5.0f, 1.0f);

    area = area.reduced (12, 8);
    const auto lineHeight = area.getHeight() / 3;

    const auto drawLine = [&] (const char* label, auto&& drawContent)
    {
        auto line = area.removeFromTop (lineHeight);
        g.setColour (colours::textDim);
        g.setFont (makeFont (12.5f, true));
        g.drawText (label, line.removeFromLeft (92), juce::Justification::centredLeft, true);
        drawContent (line);
    };

    const auto drawBar = [&] (juce::Rectangle<float> bar, float proportion, juce::Colour colour)
    {
        g.setColour (colours::panelBorder);
        g.fillRect (bar);
        g.setColour (colour);
        g.fillRect (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, proportion)));
    };

    drawLine ("MEMORIA", [&] (juce::Rectangle<int> line)
    {
        const auto label = line.removeFromRight (230);
        const auto proportion = view.capacityFrames > 0 ? (float) view.availableFrames / (float) view.capacityFrames : 0.0f;
        drawBar (line.toFloat().withSizeKeepingCentre ((float) line.getWidth(), 8.0f), proportion, colours::accent);

        g.setColour (colours::text);
        g.setFont (makeFont (13.0f));
        g.drawText (formatFrames (view.availableFrames, view.sampleRate) + " / "
                        + formatFrames (view.capacityFrames, view.sampleRate) + "   ("
                        + juce::String ((int) (view.memoryBytes / (1024 * 1024))) + " MiB)",
                    label, juce::Justification::centredRight, true);
    });

    drawLine ("ENTRADA", [&] (juce::Rectangle<int> line)
    {
        line.removeFromRight (230);
        const auto numChannels = juce::jlimit (1, (int) meterLevels.size(), view.numChannels);
        auto meters = line.toFloat().withSizeKeepingCentre ((float) line.getWidth(), 12.0f);
        const auto height = meters.getHeight() / (float) numChannels;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto level = meterLevels[(size_t) channel];
            const auto decibels = juce::Decibels::gainToDecibels (level, -60.0f);
            drawBar (meters.removeFromTop (height).reduced (0.0f, 0.5f), (decibels + 60.0f) / 60.0f,
                     level >= 1.0f ? colours::record : colours::good);
        }
    });

    drawLine ("TRANSPORTE", [&] (juce::Rectangle<int> line)
    {
        const auto& transport = view.engine.transport;
        juce::String description;

        if (! view.hasStream || ! hostIsSendingAudio)
            description = text ("El DAW no está enviando audio");
        else if (! transport.available)
            description = text ("El DAW no informa del transporte");
        else if (! transport.isPlaying)
            description = "Detenido";
        else
            description = "Reproduciendo   " + formatProjectPosition (transport, view.sampleRate)
                        + "   pasada " + juce::String ((juce::int64) view.engine.passId)
                        + (transport.isLooping ? text ("   loop, repetición ")
                                                     + juce::String ((juce::int64) view.engine.loopIteration + 1)
                                               : juce::String());

        if (view.engine.droppedEvents > 0)
            description << "   metadatos perdidos: " << juce::String ((juce::int64) view.engine.droppedEvents);

        g.setColour (colours::text);
        g.setFont (makeFont (13.0f));
        g.drawText (description, line, juce::Justification::centredLeft, true);
    });
}

void CapturePanel::drawPassRow (juce::Graphics& g, int row, juce::Rectangle<int> area, bool selected) const
{
    const auto* const pass = getPassForRow (row);

    if (pass == nullptr)
        return;

    drawRowBackground (g, area, selected);

    auto title = "Pasada " + juce::String ((juce::int64) pass->passId);

    if (pass->loopIteration > 0)
        title << text ("  ·  loop ") << juce::String ((juce::int64) pass->loopIteration + 1);

    if ((pass->sources & sourceManual) != 0)
        title << text ("  ·  manual");

    auto detail = pass->transport.isPlaying
                      ? formatProjectPosition (pass->transport, view.sampleRate) + text ("  ·  ") + formatBpm (pass->transport)
                      : juce::String ("DAW detenido");

    detail << text ("  ·  ") << describe (pass->startReason);

    if (pass->isPartiallyOverwritten())
        detail = text ("El principio ya se ha sobrescrito  ·  ") + detail;

    drawTwoLines (g, area, title, detail, formatFrames (pass->availableFrames(), view.sampleRate),
                  pass->isOpen ? colours::good : colours::text);
}

void CapturePanel::drawRegionRow (juce::Graphics& g, int row, juce::Rectangle<int> area, bool selected) const
{
    const auto* const region = getRegionForRow (row);

    if (region == nullptr)
        return;

    drawRowBackground (g, area, selected);

    auto detail = formatFrames (region->totalFrames, region->sampleRate);

    if (region->state == RegionState::failed)
        detail = text (region->error);
    else if (region->state == RegionState::isProtected && ! region->error.empty())
        detail << text ("  ·  ") << text (region->error);
    else if (region->state == RegionState::isProtected)
        detail << text ("  ·  ") << juce::File (text (region->location)).getFileName();
    else if (region->state == RegionState::copying && region->totalFrames > 0)
        detail << text ("  ·  ") << juce::String ((int) (100 * region->copiedFrames / region->totalFrames)) << " %";

    if (region->state == RegionState::isProtected && ! region->metadataComplete)
        detail << text ("  ·  metadatos incompletos");

    drawTwoLines (g, area, text (region->name), detail, describe (*region), colourFor (*region));
}

} // namespace cray
