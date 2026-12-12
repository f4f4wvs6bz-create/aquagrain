#include "PluginEditor.h"
#include "BinaryData.h"

namespace
{
    std::optional<juce::WebBrowserComponent::Resource> serve (const juce::String& url)
    {
        if (url == "/" || url == "/index.html")
        {
            juce::WebBrowserComponent::Resource r;
            auto* p = reinterpret_cast<const std::byte*> (BinaryData::index_html);
            r.data.assign (p, p + BinaryData::index_htmlSize);
            r.mimeType = "text/html";
            return r;
        }
        return std::nullopt;
    }
}

AquaGrainEditor::AquaGrainEditor (AquaGrainProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    auto opts = juce::WebBrowserComponent::Options{}
                    .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
                    .withWinWebView2Options (juce::WebBrowserComponent::Options::WinWebView2{}
                                                 .withUserDataFolder (juce::File::getSpecialLocation (juce::File::tempDirectory)))
                    .withNativeIntegrationEnabled()
                    .withKeepPageLoadedWhenBrowserIsHidden()
                    .withResourceProvider (serve)
                    .withEventListener ("ui", [this] (const juce::var& v) { onUi (v); });
    web = std::make_unique<juce::WebBrowserComponent> (opts);
    addAndMakeVisible (*web);
    web->goToURL (juce::WebBrowserComponent::getResourceProviderRoot());

    setSize (1000, 492);
    startTimerHz (30);
}

AquaGrainEditor::~AquaGrainEditor() { stopTimer(); }

void AquaGrainEditor::resized() { web->setBounds (getLocalBounds()); }

void AquaGrainEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0) proc.loadAudioFile (juce::File (files[0]), -1);
}

void AquaGrainEditor::sendParams (bool all)
{
    auto* o = new juce::DynamicObject();
    bool any = false;
    for (auto& id : AquaGrainProcessor::paramIDs())
    {
        const float v = proc.apvts.getRawParameterValue (id)->load();
        auto it = lastSent.find (id);
        if (all || it == lastSent.end() || std::abs (it->second - v) > 1e-6f)
        {
            o->setProperty (id, v);
            lastSent[id] = v;
            any = true;
        }
    }
    if (any) web->emitEventIfBrowserIsVisible ("params", juce::var (o));
    else delete o;
}

void AquaGrainEditor::timerCallback()
{
    if (! ready) return;
    const int mv = proc.modelVersion.load();
    if (mv != sentModel)
    {
        sentModel = mv;
        web->emitEventIfBrowserIsVisible ("model", proc.makeModel());
    }
    sendParams (false);
    web->emitEventIfBrowserIsVisible ("viz", proc.makeViz());
}

void AquaGrainEditor::onUi (const juce::var& v)
{
    const auto t = v["t"].toString();

    if (t == "ready")
    {
        ready = true; sentModel = 0; lastSent.clear();
        sendParams (true);
        return;
    }
    if (t == "param")
    {
        if (auto* prm = proc.apvts.getParameter (v["id"].toString()))
            prm->setValueNotifyingHost (prm->convertTo0to1 ((float) (double) v["v"]));
        return;
    }
    if (t == "gesture")
    {
        if (auto* prm = proc.apvts.getParameter (v["id"].toString()))
            (bool) v["on"] ? prm->beginChangeGesture() : prm->endChangeGesture();
        return;
    }
    if (t == "note")    { proc.previewNote ((int) v["n"], (bool) v["on"]); return; }
    if (t == "zoneNew") { proc.zoneNew ((double) v["a"], (double) v["b"]); return; }
    if (t == "zoneMove"){ proc.zoneMove ((int) v["id"], (double) v["a"], (double) v["b"]); return; }
    if (t == "zoneSet") { proc.zoneSet ((int) v["id"], v); return; }
    if (t == "zoneDel") { proc.zoneDelete ((int) v["id"]); return; }

    if (t == "pick")
    {
        const int target = (int) v["target"];
        chooser = std::make_unique<juce::FileChooser> ("Load audio", juce::File(), "*.wav;*.aif;*.aiff;*.mp3;*.m4a;*.mp4;*.mov;*.flac;*.caf");
        juce::Component::SafePointer<AquaGrainEditor> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe, target] (const juce::FileChooser& fc)
                              {
                                  if (safe == nullptr) return;
                                  auto f = fc.getResult();
                                  if (f.existsAsFile() && ! safe->proc.loadAudioFile (f, target))
                                      safe->web->emitEventIfBrowserIsVisible ("error", "CAN'T READ FILE");
                              });
        return;
    }

    // files dropped on the page arrive in base64 chunks
    if (t == "fileBegin")
    {
        auto u = std::make_unique<Upload>();
        u->name = v["name"].toString();
        u->target = (int) v["target"];
        uploads[v["key"].toString()] = std::move (u);
        return;
    }
    if (t == "fileChunk")
    {
        auto it = uploads.find (v["key"].toString());
        if (it != uploads.end()) juce::Base64::convertFromBase64 (it->second->data, v["data"].toString());
        return;
    }
    if (t == "fileEnd")
    {
        auto it = uploads.find (v["key"].toString());
        if (it == uploads.end()) return;
        auto up = std::move (it->second);
        uploads.erase (it);
        if (! proc.loadAudio (up->data.getMemoryBlock(), up->name, up->target))
            web->emitEventIfBrowserIsVisible ("error", "CAN'T READ FILE");
        return;
    }
}
