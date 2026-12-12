#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

// The panel is a web page (Resources/web/index.html) shown in the system web view.
class AquaGrainEditor : public juce::AudioProcessorEditor,
                        private juce::Timer,
                        public juce::FileDragAndDropTarget
{
public:
    explicit AquaGrainEditor (AquaGrainProcessor&);
    ~AquaGrainEditor() override;

    void resized() override;
    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff121416)); }

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void timerCallback() override;
    void onUi (const juce::var& v);
    void sendParams (bool all);

    AquaGrainProcessor& proc;
    std::unique_ptr<juce::WebBrowserComponent> web;
    int sentModel = 0;
    bool ready = false;
    std::map<juce::String, float> lastSent;
    std::unique_ptr<juce::FileChooser> chooser;

    struct Upload { juce::MemoryOutputStream data; juce::String name; int target = -1; };
    std::map<juce::String, std::unique_ptr<Upload>> uploads;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AquaGrainEditor)
};
