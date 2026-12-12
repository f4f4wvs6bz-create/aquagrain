#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Engine.h"
#include "ZoneRender.h"

class AquaGrainProcessor : public juce::AudioProcessor,
                           private juce::Timer
{
public:
    AquaGrainProcessor();
    ~AquaGrainProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "AquaGrain"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 6.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //==============================================================================
    // Model (message thread only)
    struct Zone
    {
        int id = 0;
        double a = 0, b = 0;
        int src = -1;          // -1 = main sample (same place), otherwise index into sources
        float pitch = 0, formant = 1;
        aquagrain::SamplePtr rendered;
        juce::Array<juce::var> peaks;
        int generation = 0;
        bool busy = false;
    };

    juce::AudioProcessorValueTreeState apvts;

    bool loadAudio (const juce::MemoryBlock& data, const juce::String& name, int targetZone /* -1 = main */);
    bool loadAudioFile (const juce::File& f, int targetZone);
    int  zoneNew (double a, double b);
    void zoneMove (int id, double a, double b);
    void zoneSet (int id, const juce::var& v);
    void zoneDelete (int id);
    void previewNote (int note, bool on);

    juce::var makeModel() const;
    std::atomic<int> modelVersion { 1 };
    juce::var makeViz();

    // For the offline test
    void renderAllZonesNow();
    aquagrain::Engine& getEngine() { return engine; }

    static const juce::StringArray& paramIDs();

private:
    void timerCallback() override;
    void syncParams();
    void rebuildSnapshot();
    void requestRender (Zone& z);
    void carve (double a, double b, int keepId);
    void bumpModel() { ++modelVersion; }
    Zone* findZone (int id);
    aquagrain::ZoneJob jobFor (const Zone& z) const;
    juce::Array<juce::var> peaksOf (const aquagrain::Sample& s, double from, double to, int count) const;

    aquagrain::Engine engine;
    std::vector<aquagrain::SamplePtr> sources;
    int mainIdx = -1;
    std::vector<Zone> zones;
    int nextZoneId = 1;
    juce::Array<juce::var> mainPeaks;

    std::unique_ptr<aquagrain::Snapshot> live;
    std::vector<std::pair<std::unique_ptr<aquagrain::Snapshot>, juce::uint32>> graveyard;

    juce::ThreadPool renderPool { 1 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    juce::AudioFormatManager formats;

    // preview notes from the on-screen keyboard (message → audio thread)
    juce::AbstractFifo noteFifo { 64 };
    std::array<int, 64> noteBuf {};
    bool lastHold = false;

    // viz
    int vizRead = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AquaGrainProcessor)
};
