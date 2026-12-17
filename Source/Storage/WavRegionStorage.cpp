#include "Storage/WavRegionStorage.h"

namespace cray
{

namespace
{
    juce::String fromUtf8 (const std::string& text)   { return juce::String::fromUTF8 (text.c_str()); }

    template <typename Value>
    juce::var toVar (const std::optional<Value>& value)
    {
        return value ? juce::var (*value) : juce::var();   // Unknown values are written as null.
    }

    juce::var toVar (const std::optional<std::int64_t>& value)
    {
        return value ? juce::var (static_cast<juce::int64> (*value)) : juce::var();
    }

    juce::var describeTransport (const TransportInfo& transport)
    {
        auto* object = new juce::DynamicObject();
        const juce::var result (object);

        object->setProperty ("available", transport.available);
        object->setProperty ("isPlaying", transport.isPlaying);
        object->setProperty ("isRecording", transport.isRecording);
        object->setProperty ("isLooping", transport.isLooping);
        object->setProperty ("projectFrame", toVar (transport.projectFrame));
        object->setProperty ("projectSeconds", toVar (transport.projectSeconds));
        object->setProperty ("ppqPosition", toVar (transport.ppqPosition));
        object->setProperty ("ppqBarStart", toVar (transport.ppqBarStart));
        object->setProperty ("bpm", toVar (transport.bpm));
        object->setProperty ("timeSigNumerator", toVar (transport.timeSigNumerator));
        object->setProperty ("timeSigDenominator", toVar (transport.timeSigDenominator));
        object->setProperty ("loopStartPpq", toVar (transport.loopStartPpq));
        object->setProperty ("loopEndPpq", toVar (transport.loopEndPpq));
        return result;
    }

    juce::String describeRegion (const RegionDescription& region, const juce::String& audioFileName)
    {
        juce::Array<juce::var> slices;

        for (const auto& slice : region.slices)
        {
            auto* object = new juce::DynamicObject();
            const juce::var entry (object);

            object->setProperty ("regionOffset", static_cast<juce::int64> (slice.regionOffset));
            object->setProperty ("numFrames", static_cast<juce::int64> (slice.numFrames));
            object->setProperty ("captureStart", static_cast<juce::int64> (slice.captureStart));
            object->setProperty ("passId", static_cast<juce::int64> (slice.passId));
            object->setProperty ("loopIteration", static_cast<juce::int64> (slice.loopIteration));
            object->setProperty ("startReason", toString (slice.startReason));
            object->setProperty ("transport", describeTransport (slice.transport));
            slices.add (entry);
        }

        auto* object = new juce::DynamicObject();
        const juce::var root (object);

        object->setProperty ("formatVersion", WavRegionStorage::metadataFormatVersion);
        object->setProperty ("id", fromUtf8 (region.id));
        object->setProperty ("name", fromUtf8 (region.name));
        object->setProperty ("origin", region.origin == RegionOrigin::manualTake ? "manual" : "automatic");
        object->setProperty ("createdAt", juce::Time::getCurrentTime().toISO8601 (true));
        object->setProperty ("audioFile", audioFileName);
        object->setProperty ("sampleRate", region.sampleRate);
        object->setProperty ("numChannels", region.numChannels);
        object->setProperty ("numFrames", static_cast<juce::int64> (region.numFrames));
        object->setProperty ("contentHash", juce::String::toHexString (static_cast<juce::int64> (region.contentHash)));
        object->setProperty ("metadataComplete", region.metadataComplete);
        object->setProperty ("incompleteReason", region.incompleteReason.empty() ? juce::var()
                                                                                : juce::var (fromUtf8 (region.incompleteReason)));
        object->setProperty ("slices", slices);

        return juce::JSON::toString (root);
    }

    //==============================================================================
    /** A file that can still be completed after a failed write.

        It has no buffer, so a successful write means that Windows has the data. And it opens the file
        again after an error, because juce::FileOutputStream refuses everything from then on: with a
        full disk, the WAV header could not be updated and all the audio before it would be unreadable. */
    class RecordingFileStream : public juce::OutputStream
    {
    public:
        explicit RecordingFileStream (const juce::File& fileToUse) : file (fileToUse)   { open(); }

        juce::Result getStatus() const                  { return stream->getStatus(); }
        void flush() override                           { stream->flush(); }
        juce::int64 getPosition() override              { return stream->getPosition(); }
        bool setPosition (juce::int64 position) override   { return stream->setPosition (position); }

        bool write (const void* data, size_t numBytes) override
        {
            const auto position = stream->getPosition();

            if (stream->write (data, numBytes))
                return true;

            stream.reset();   // The file must be closed before it can be opened again.
            open();
            stream->setPosition (position);
            return false;
        }

    private:
        void open()   { stream = std::make_unique<juce::FileOutputStream> (file, (size_t) 0); }

        const juce::File file;
        std::unique_ptr<juce::FileOutputStream> stream;
    };

    //==============================================================================
    class WavRegionSink : public RegionSink
    {
    public:
        WavRegionSink (const juce::File& destination, std::unique_ptr<juce::AudioFormatWriter> writerToUse)
            : audioFile (destination),
              partFile (getPartFile (destination)),
              writer (std::move (writerToUse))
        {
        }

        ~WavRegionSink() override
        {
            writer.reset();
            reader.reset();

            if (! finalising)
                partFile.deleteFile();   // Only ever the abandoned copy this object created.
        }

        static juce::File getPartFile (const juce::File& destination)
        {
            return destination.getSiblingFile (destination.getFileName() + ".part");
        }

        bool append (const float* const* audio, int numFrames, std::string& error) override
        {
            if (writer != nullptr && writer->writeFromFloatArrays (audio, (int) writer->getNumChannels(), numFrames))
                return true;

            error = "No se pudo escribir en el disco. Comprueba el espacio libre y los permisos.";
            return false;
        }

        FinaliseStatus finalise (const RegionDescription& region, std::string& location, std::string& error) override
        {
            finalising = true;

            if (writer != nullptr)
            {
                writer.reset();   // Completes the WAV header and closes the file.
                return FinaliseStatus::inProgress;
            }

            if (! verified)
            {
                const auto status = verifyNextPart (region, error);

                if (status == FinaliseStatus::failed)
                    location = partFile.getFullPathName().toStdString();

                return status;
            }

            if (metadata.isEmpty())
                metadata = describeRegion (region, audioFile.getFileName());

            if (! metadataSaved)
                metadataSaved = audioFile.withFileExtension ("json").replaceWithText (metadata);

            const auto isLastAttempt = attempts + 1 >= maxAttempts;

            // The audio matters more: if the metadata cannot be saved, the WAV is still completed.
            if ((metadataSaved || isLastAttempt) && partFile.moveFileTo (audioFile))
            {
                if (! metadataSaved)
                    error = "No se pudieron guardar los metadatos.";

                location = audioFile.getFullPathName().toStdString();
                return FinaliseStatus::succeeded;
            }

            if (isLastAttempt)
            {
                error = "No se pudo dar el nombre final al archivo; el audio está en el archivo .part.";
                location = partFile.getFullPathName().toStdString();
                return FinaliseStatus::failed;
            }

            // Antivirus and indexing software may hold a new file open for a moment.
            ++attempts;
            juce::Thread::sleep (50);
            return FinaliseStatus::inProgress;
        }

    private:
        static constexpr int maxAttempts = 40;
        static constexpr int chunkFrames = 16384;
        static constexpr int chunksPerCall = 32;

        bool openReader (const RegionDescription& region, std::string& error)
        {
            juce::WavAudioFormat format;

            if (auto stream = partFile.createInputStream())
                reader.reset (format.createReaderFor (stream.release(), true));

            if (reader == nullptr)
            {
                error = "La copia guardada no se puede leer.";
                return false;
            }

            if (reader->lengthInSamples != region.numFrames
                || (int) reader->numChannels != region.numChannels
                || ! juce::approximatelyEqual (reader->sampleRate, region.sampleRate)
                || ! reader->usesFloatingPointData)
            {
                error = "La copia guardada está incompleta o su formato no coincide.";
                return false;
            }

            chunk.setSize (region.numChannels, chunkFrames);
            return true;
        }

        FinaliseStatus verifyNextPart (const RegionDescription& region, std::string& error)
        {
            if (reader == nullptr && ! openReader (region, error))
                return FinaliseStatus::failed;

            for (int i = 0; i < chunksPerCall && framesVerified < region.numFrames; ++i)
            {
                const auto count = (int) juce::jmin<juce::int64> (chunkFrames, region.numFrames - framesVerified);

                if (! reader->read (chunk.getArrayOfWritePointers(), region.numChannels, framesVerified, count))
                {
                    error = "Error al releer la copia guardada.";
                    return FinaliseStatus::failed;
                }

                hash.update (chunk.getArrayOfReadPointers(), region.numChannels, count);
                framesVerified += count;
            }

            if (framesVerified < region.numFrames)
                return FinaliseStatus::inProgress;

            if (hash.get() != region.contentHash)
            {
                error = "La copia guardada no es idéntica al audio capturado.";
                return FinaliseStatus::failed;
            }

            reader.reset();   // Closes the file, so that it can be renamed.
            verified = true;
            return FinaliseStatus::inProgress;
        }

        const juce::File audioFile, partFile;
        std::unique_ptr<juce::AudioFormatWriter> writer;
        std::unique_ptr<juce::AudioFormatReader> reader;
        juce::AudioBuffer<float> chunk;
        AudioHash hash;
        juce::String metadata;
        juce::int64 framesVerified = 0;
        int attempts = 0;
        bool finalising = false;
        bool verified = false;
        bool metadataSaved = false;
    };
}

//==============================================================================
WavRegionStorage::WavRegionStorage (const juce::File& folderToUse) : folder (folderToUse) {}

juce::File WavRegionStorage::getDefaultFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
               .getChildFile ("CRAY LDR")
               .getChildFile ("Vocal FX Studio")
               .getChildFile ("Captures");
}

std::unique_ptr<RegionSink> WavRegionStorage::open (const RegionDescription& region, std::string& error)
{
    if (const auto result = folder.createDirectory(); result.failed())
    {
        error = ("No se pudo crear la carpeta de capturas: " + result.getErrorMessage()).toStdString();
        return nullptr;
    }

    const auto fileName = juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S")
                        + "_" + fromUtf8 (region.name)
                        + "_" + fromUtf8 (region.id).substring (0, 8);

    const auto legalName = juce::File::createLegalFileName (fileName);
    auto audioFile = folder.getChildFile (legalName + ".wav");

    // Never write over an earlier capture, finished or not.
    for (int i = 2; audioFile.exists() || WavRegionSink::getPartFile (audioFile).exists(); ++i)
        audioFile = folder.getChildFile (legalName + "_" + juce::String (i) + ".wav");

    const auto partFile = WavRegionSink::getPartFile (audioFile);
    auto stream = std::make_unique<RecordingFileStream> (partFile);

    if (stream->getStatus().failed())
    {
        error = ("No se pudo crear el archivo de la captura: " + stream->getStatus().getErrorMessage()).toStdString();
        return nullptr;
    }

    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatWriter> writer (format.createWriterFor (stream.get(),
                                                                             region.sampleRate,
                                                                             (unsigned int) region.numChannels,
                                                                             32,   // float32
                                                                             juce::StringPairArray(),
                                                                             0));

    if (writer == nullptr)
    {
        stream.reset();
        partFile.deleteFile();
        error = "El formato de audio del proyecto no se puede guardar como WAV.";
        return nullptr;
    }

    stream.release();   // The writer owns it now.
    return std::make_unique<WavRegionSink> (audioFile, std::move (writer));
}

} // namespace cray
