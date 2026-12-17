#pragma once

#include "Storage/RegionStorage.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace cray
{

/** Stores each region as a float32 WAV file, bit-identical to the captured audio, plus a JSON file
    with the same name that holds its timing metadata.

    The audio is written to a ".part" file, read back, compared with the original and only then
    renamed. A file that ends in ".wav" is therefore always complete. */
class WavRegionStorage : public RegionStorage
{
public:
    static constexpr int metadataFormatVersion = 1;

    explicit WavRegionStorage (const juce::File& folderToUse);

    std::unique_ptr<RegionSink> open (const RegionDescription& region, std::string& error) override;

    juce::File getFolder() const { return folder; }

    static juce::File getDefaultFolder();

private:
    const juce::File folder;
};

} // namespace cray
