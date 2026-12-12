#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace aquagrain;

namespace
{
    juce::NormalisableRange<float> logRange (float lo, float hi)
    {
        return { lo, hi,
                 [] (float s, float e, float n) { return s * std::pow (e / s, n); },
                 [] (float s, float e, float v) { return std::log (v / s) / std::log (e / s); } };
    }

    juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
    {
        using P = juce::AudioParameterFloat;
        juce::AudioProcessorValueTreeState::ParameterLayout l;
        auto add = [&] (const char* id, const char* name, juce::NormalisableRange<float> r, float def, const char* unit = "")
        {
            l.add (std::make_unique<P> (juce::ParameterID { id, 1 }, name, r, def, juce::AudioParameterFloatAttributes().withLabel (unit)));
        };
        add ("position",  "Position",  { 0.0f, 1.0f }, 0.18f);
        add ("scan",      "Scan",      { 0.0f, 2.0f }, 0.3f, "x");
        add ("size",      "Size",      logRange (0.01f, 1.0f), 0.25f, "s");
        add ("shape",     "Shape",     { 0.0f, 1.0f }, 0.85f);
        add ("variation", "Variation", { 0.0f, 1.0f }, 0.12f);
        add ("density",   "Density",   { 1.0f, 12.0f }, 6.0f, "x");
        add ("transpose", "Transpose", { -24.0f, 24.0f, 1.0f }, 0.0f, "st");
        add ("spread",    "Spread",    { 0.0f, 12.0f }, 0.0f, "st");
        add ("width",     "Width",     { 0.0f, 1.0f }, 0.5f);
        add ("lfoRate",   "LFO Rate",  logRange (0.05f, 10.0f), 0.5f, "Hz");
        add ("lfoAmt",    "LFO Amt",   { 0.0f, 1.0f }, 0.0f);
        add ("cutoff",    "Filter",    logRange (40.0f, 20000.0f), 16000.0f, "Hz");
        add ("res",       "Res",       logRange (0.3f, 12.0f), 1.0f);
        add ("space",     "Space",     { 0.0f, 1.0f }, 0.3f);
        add ("volume",    "Volume",    { -48.0f, 6.0f }, -3.0f, "dB");
        add ("attack",    "Attack",    logRange (0.001f, 5.0f), 0.01f, "s");
        add ("decay",     "Decay",     logRange (0.01f, 5.0f), 0.6f, "s");
        add ("sustain",   "Sustain",   { 0.0f, 1.0f }, 0.8f);
        add ("release",   "Release",   logRange (0.01f, 8.0f), 0.8f, "s");
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "ftype", 1 }, "Filter Type", juce::StringArray { "LP", "BP", "HP" }, 0));
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mode", 1 }, "Mode", juce::StringArray { "Classic", "Loop", "Cloud" }, 0));
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "mono", 1 }, "Mono", false));
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "hold", 1 }, "Hold", false));
        return l;
    }
}

const juce::StringArray& AquaGrainProcessor::paramIDs()
{
    static const juce::StringArray ids { "position", "scan", "size", "shape", "variation", "density", "transpose", "spread", "width",
                                         "lfoRate", "lfoAmt", "cutoff", "res", "space", "volume", "attack", "decay", "sustain", "release",
                                         "ftype", "mode", "mono", "hold" };
    return ids;
}

AquaGrainProcessor::AquaGrainProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", makeLayout())
{
    formats.registerBasicFormats();
    startTimerHz (10);
}

AquaGrainProcessor::~AquaGrainProcessor()
{
    alive->store (false);
    stopTimer();
    renderPool.removeAllJobs (true, 10000);
    engine.setSnapshot (nullptr);
}

bool AquaGrainProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        || layouts.getMainOutputChannelSet() == juce::AudioChannelSet::mono();
}

void AquaGrainProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate);
    syncParams();
    if (live) engine.setSnapshot (live.get());
}

void AquaGrainProcessor::syncParams()
{
    auto f = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    auto& p = engine.params;
    p.position = f ("position"); p.scan = f ("scan"); p.size = f ("size"); p.shape = f ("shape");
    p.variation = f ("variation"); p.density = f ("density"); p.transpose = f ("transpose"); p.spread = f ("spread");
    p.width = f ("width"); p.lfoRate = f ("lfoRate"); p.lfoAmt = f ("lfoAmt"); p.cutoff = f ("cutoff"); p.res = f ("res");
    p.space = f ("space"); p.volume = f ("volume");
    p.attack = f ("attack"); p.decay = f ("decay"); p.sustain = f ("sustain"); p.release = f ("release");
    p.ftype = (int) f ("ftype"); p.mode = (int) f ("mode");
    p.mono = f ("mono") > 0.5f; p.hold = f ("hold") > 0.5f;
}

void AquaGrainProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals nd;
    syncParams();
    if (lastHold && ! engine.params.hold) engine.holdReleased();
    lastHold = engine.params.hold;

    // notes from the on-screen keyboard
    {
        int s1, n1, s2, n2;
        noteFifo.prepareToRead (noteFifo.getNumReady(), s1, n1, s2, n2);
        auto handle = [this] (int code) { if (code > 0) engine.noteOn (code - 1, 0.8f); else engine.noteOff (-code - 1); };
        for (int i = 0; i < n1; ++i) handle (noteBuf[(size_t) (s1 + i)]);
        for (int i = 0; i < n2; ++i) handle (noteBuf[(size_t) (s2 + i)]);
        noteFifo.finishedRead (n1 + n2);
    }

    const int n = buffer.getNumSamples();
    buffer.clear();
    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    auto it = midi.begin();
    for (int i = 0; i < n; ++i)
    {
        while (it != midi.end() && (*it).samplePosition <= i)
        {
            const auto m = (*it).getMessage();
            if (m.isNoteOn()) engine.noteOn (m.getNoteNumber(), m.getFloatVelocity());
            else if (m.isNoteOff()) engine.noteOff (m.getNoteNumber());
            else if (m.isAllNotesOff() || m.isAllSoundOff()) engine.allNotesOff();
            ++it;
        }
        float l = 0, r = 0;
        engine.renderFrame (l, r);
        if (R != nullptr) { L[i] = l; R[i] = r; }
        else L[i] = 0.5f * (l + r);
    }
}

//==============================================================================

AquaGrainProcessor::Zone* AquaGrainProcessor::findZone (int id)
{
    for (auto& z : zones) if (z.id == id) return &z;
    return nullptr;
}

ZoneJob AquaGrainProcessor::jobFor (const Zone& z) const
{
    ZoneJob j;
    const auto mainS = mainIdx >= 0 ? sources[(size_t) mainIdx] : nullptr;
    j.sameAsMain = z.src < 0;
    j.source = z.src < 0 ? mainS : sources[(size_t) z.src];
    j.a = z.a; j.b = z.b; j.mainDur = mainS ? mainS->seconds() : 1.0;
    j.pitch = z.pitch; j.formant = z.formant;
    return j;
}

juce::Array<juce::var> AquaGrainProcessor::peaksOf (const Sample& s, double from, double to, int count) const
{
    juce::Array<juce::var> out;
    const int len = s.audio.getNumSamples();
    if (len == 0 || to <= from) return out;
    const float* d = s.audio.getReadPointer (0);
    const float* d2 = s.audio.getReadPointer (juce::jmin (1, s.audio.getNumChannels() - 1));
    for (int x = 0; x < count; ++x)
    {
        int a = (int) ((from + (to - from) * x / count) * s.sampleRate);
        int b = (int) ((from + (to - from) * (x + 1) / count) * s.sampleRate);
        a = juce::jlimit (0, len, a); b = juce::jlimit (a, len, juce::jmax (a + 1, b));
        float lo = 0, hi = 0;
        const int step = juce::jmax (1, (b - a) / 96);
        for (int i = a; i < b && i < len; i += step)
        {
            const float v = 0.5f * (d[i] + d2[i]);
            lo = juce::jmin (lo, v); hi = juce::jmax (hi, v);
        }
        out.add (std::round (lo * 1000.0f) / 1000.0f);
        out.add (std::round (hi * 1000.0f) / 1000.0f);
    }
    return out;
}

void AquaGrainProcessor::requestRender (Zone& z)
{
    z.generation++;
    // A zone that plays the same part of the main sample unchanged needs no render.
    if (z.src < 0 && std::abs (z.pitch) < 0.001f)
    {
        z.rendered = nullptr; z.busy = false;
        if (mainIdx >= 0) { const double d = sources[(size_t) mainIdx]->seconds(); z.peaks = peaksOf (*sources[(size_t) mainIdx], z.a * d, z.b * d, 400); }
        rebuildSnapshot(); bumpModel();
        return;
    }
    z.busy = true;
    bumpModel();
    auto job = jobFor (z);
    const int id = z.id, gen = z.generation;
    auto aliveFlag = alive;
    renderPool.addJob ([this, job, id, gen, aliveFlag]
    {
        auto result = renderZone (job);
        juce::MessageManager::callAsync ([this, result, id, gen, aliveFlag, job]
        {
            if (! aliveFlag->load()) return;
            auto* zz = findZone (id);
            if (zz == nullptr || zz->generation != gen) return;
            zz->rendered = result; zz->busy = false;
            if (result) zz->peaks = peaksOf (*result, 0.0, (job.b - job.a) * job.mainDur, 400);
            rebuildSnapshot(); bumpModel();
        });
    });
}

void AquaGrainProcessor::renderAllZonesNow()
{
    for (auto& z : zones)
    {
        z.generation++;
        z.busy = false;
        z.rendered = (z.src < 0 && std::abs (z.pitch) < 0.001f) ? nullptr : renderZone (jobFor (z));
    }
    rebuildSnapshot();
}

void AquaGrainProcessor::rebuildSnapshot()
{
    auto s = std::make_unique<Snapshot>();
    s->main = mainIdx >= 0 ? sources[(size_t) mainIdx] : nullptr;
    for (auto& z : zones) s->zones.push_back ({ z.a, z.b, z.rendered });
    engine.setSnapshot (s.get());
    if (live) graveyard.emplace_back (std::move (live), juce::Time::getMillisecondCounter());
    live = std::move (s);
}

void AquaGrainProcessor::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounter();
    graveyard.erase (std::remove_if (graveyard.begin(), graveyard.end(),
                                     [now] (auto& g) { return now - g.second > 8000; }), graveyard.end());
}

//==============================================================================
bool AquaGrainProcessor::loadAudio (const juce::MemoryBlock& data, const juce::String& name, int targetZone)
{
    auto stream = std::make_unique<juce::MemoryInputStream> (data, false);
    std::unique_ptr<juce::AudioFormatReader> reader;
    for (int i = 0; i < formats.getNumKnownFormats() && reader == nullptr; ++i)
    {
        stream->setPosition (0);
        reader.reset (formats.getKnownFormat (i)->createReaderFor (stream.get(), false));
        if (reader) stream.release();
    }
    if (! reader || reader->lengthInSamples <= 0) return false;

    auto s = std::make_shared<Sample>();
    s->name = name;
    s->sampleRate = reader->sampleRate;
    const int ch = (int) juce::jmin<juce::uint32> (2, reader->numChannels);
    const int len = (int) juce::jmin<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 600));
    s->audio.setSize (ch, len);
    reader->read (&s->audio, 0, len, 0, true, ch > 1);

    sources.push_back (s);
    const int idx = (int) sources.size() - 1;
    if (targetZone < 0)
    {
        mainIdx = idx;
        mainPeaks = peaksOf (*s, 0.0, s->seconds(), 1600);
        for (auto& z : zones) requestRender (z);
    }
    else if (auto* z = findZone (targetZone))
    {
        z->src = idx;
        requestRender (*z);
    }
    rebuildSnapshot();
    bumpModel();
    return true;
}

bool AquaGrainProcessor::loadAudioFile (const juce::File& f, int targetZone)
{
    juce::MemoryBlock mb;
    if (! f.loadFileAsData (mb)) return false;
    return loadAudio (mb, f.getFileName(), targetZone);
}

void AquaGrainProcessor::carve (double a, double b, int keepId)
{
    std::vector<Zone> out;
    std::vector<int> toRender;
    for (auto& z : zones)
    {
        if (z.id == keepId || z.b <= a || z.a >= b) { out.push_back (z); continue; }
        if (z.a < a && z.b > b)
        {
            Zone right = z; right.id = nextZoneId++; right.a = b;
            z.b = a;
            out.push_back (z); out.push_back (right);
            toRender.push_back (z.id); toRender.push_back (right.id);
        }
        else if (z.a < a) { z.b = a; out.push_back (z); toRender.push_back (z.id); }
        else if (z.b > b) { z.a = b; out.push_back (z); toRender.push_back (z.id); }
        // fully covered → dropped
    }
    out.erase (std::remove_if (out.begin(), out.end(), [] (const Zone& z) { return z.b - z.a < 0.004; }), out.end());
    std::sort (out.begin(), out.end(), [] (const Zone& x, const Zone& y) { return x.a < y.a; });
    zones = std::move (out);
    for (int id : toRender) if (auto* z = findZone (id)) requestRender (*z);
}

int AquaGrainProcessor::zoneNew (double a, double b)
{
    a = juce::jlimit (0.0, 1.0, a); b = juce::jlimit (0.0, 1.0, b);
    if (b - a < 0.005) return -1;
    Zone z; z.id = nextZoneId++; z.a = a; z.b = b; z.src = -1; z.pitch = 0; z.formant = 1;
    zones.push_back (z);
    carve (a, b, z.id);
    if (auto* nz = findZone (z.id)) requestRender (*nz);
    bumpModel();
    return z.id;
}

void AquaGrainProcessor::zoneMove (int id, double a, double b)
{
    auto* z = findZone (id);
    if (z == nullptr) return;
    std::sort (zones.begin(), zones.end(), [] (const Zone& x, const Zone& y) { return x.a < y.a; });
    z = findZone (id);
    const auto i = (size_t) (z - zones.data());
    const double lo = i > 0 ? zones[i - 1].b : 0.0, hi = i + 1 < zones.size() ? zones[i + 1].a : 1.0;
    a = juce::jlimit (lo, b - 0.005, a);
    b = juce::jlimit (a + 0.005, hi, b);
    z->a = a; z->b = b;
    requestRender (*z);
}

void AquaGrainProcessor::zoneSet (int id, const juce::var& v)
{
    auto* z = findZone (id);
    if (z == nullptr) return;
    if (v.hasProperty ("src"))     z->src = juce::jlimit (-1, (int) sources.size() - 1, (int) v["src"]);
    if (v.hasProperty ("pitch"))   z->pitch = juce::jlimit (-24.0f, 24.0f, (float) (double) v["pitch"]);
    if (v.hasProperty ("formant")) z->formant = juce::jlimit (0.0f, 1.0f, (float) (double) v["formant"]);
    requestRender (*z);
}

void AquaGrainProcessor::zoneDelete (int id)
{
    zones.erase (std::remove_if (zones.begin(), zones.end(), [id] (const Zone& z) { return z.id == id; }), zones.end());
    rebuildSnapshot();
    bumpModel();
}

void AquaGrainProcessor::previewNote (int note, bool on)
{
    int s1, n1, s2, n2;
    noteFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 > 0) noteBuf[(size_t) s1] = on ? note + 1 : -(note + 1);
    noteFifo.finishedWrite (n1);
}

juce::var AquaGrainProcessor::makeModel() const
{
    auto* o = new juce::DynamicObject();
    juce::Array<juce::var> names;
    for (auto& s : sources) names.add (s->name);
    o->setProperty ("sources", names);
    o->setProperty ("main", mainIdx);
    o->setProperty ("mainName", mainIdx >= 0 ? sources[(size_t) mainIdx]->name : juce::String());
    o->setProperty ("dur", mainIdx >= 0 ? sources[(size_t) mainIdx]->seconds() : 0.0);
    o->setProperty ("peaks", mainPeaks);
    juce::Array<juce::var> zs;
    for (auto& z : zones)
    {
        auto* zo = new juce::DynamicObject();
        zo->setProperty ("id", z.id); zo->setProperty ("a", z.a); zo->setProperty ("b", z.b);
        zo->setProperty ("src", z.src); zo->setProperty ("pitch", z.pitch); zo->setProperty ("formant", z.formant);
        zo->setProperty ("busy", z.busy); zo->setProperty ("peaks", z.peaks);
        zs.add (juce::var (zo));
    }
    o->setProperty ("zones", zs);
    return juce::var (o);
}

juce::var AquaGrainProcessor::makeViz()
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("now", engine.nowSeconds());
    juce::Array<juce::var> pos, gr;
    for (int i = 0; i < Engine::maxVoices; ++i)
    {
        const float p = engine.dispPos[i].load (std::memory_order_relaxed);
        if (p >= 0) pos.add (p);
    }
    const int w = engine.vizWrite.load (std::memory_order_acquire);
    if (w - vizRead > 200) vizRead = w - 200;
    for (; vizRead < w; ++vizRead)
    {
        const auto& g = engine.viz[vizRead & 255];
        juce::Array<juce::var> a { g.u, g.len, g.drift, g.inZone ? 1 : 0, g.when };
        gr.add (a);
    }
    o->setProperty ("pos", pos);
    o->setProperty ("grains", gr);
    o->setProperty ("voices", engine.activeVoices());
    return juce::var (o);
}

//==============================================================================
// State: parameters + the audio itself (FLAC inside the project), so a Logic project
// opens with the same sound even if the original files moved.
void AquaGrainProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::ValueTree root ("AquaGrain");
    root.setProperty ("version", 1, nullptr);
    root.appendChild (apvts.copyState(), nullptr);

    // keep only sources that are used
    std::vector<int> used;
    auto use = [&] (int i) { if (i >= 0 && std::find (used.begin(), used.end(), i) == used.end()) used.push_back (i); };
    use (mainIdx);
    for (auto& z : zones) use (z.src);

    juce::ValueTree srcs ("Sources");
    for (int i : used)
    {
        const auto& s = *sources[(size_t) i];
        juce::MemoryBlock flacData;
        {
            juce::FlacAudioFormat flac;
            auto* raw = new juce::MemoryOutputStream (flacData, false);
            std::unique_ptr<juce::AudioFormatWriter> wr (flac.createWriterFor (raw, s.sampleRate, (unsigned) s.audio.getNumChannels(), 24, {}, 0));
            if (wr) wr->writeFromAudioSampleBuffer (s.audio, 0, s.audio.getNumSamples());
            else delete raw;
        }
        juce::ValueTree t ("Source");
        t.setProperty ("index", i, nullptr);
        t.setProperty ("name", s.name, nullptr);
        t.setProperty ("flac", flacData, nullptr);
        srcs.appendChild (t, nullptr);
    }
    root.appendChild (srcs, nullptr);
    root.setProperty ("main", mainIdx, nullptr);

    juce::ValueTree zt ("Zones");
    for (auto& z : zones)
    {
        juce::ValueTree t ("Zone");
        t.setProperty ("a", z.a, nullptr); t.setProperty ("b", z.b, nullptr);
        t.setProperty ("src", z.src, nullptr); t.setProperty ("pitch", z.pitch, nullptr); t.setProperty ("formant", z.formant, nullptr);
        zt.appendChild (t, nullptr);
    }
    root.appendChild (zt, nullptr);

    juce::MemoryOutputStream out (dest, false);
    root.writeToStream (out);
}

void AquaGrainProcessor::setStateInformation (const void* data, int size)
{
    auto root = juce::ValueTree::readFromData (data, (size_t) size);
    if (! root.isValid() || ! root.hasType ("AquaGrain")) return;
    if (auto p = root.getChildWithName (apvts.state.getType()); p.isValid()) apvts.replaceState (p);

    std::vector<SamplePtr> loaded;
    std::map<int, int> remap;
    for (auto t : root.getChildWithName ("Sources"))
    {
        auto* mb = t["flac"].getBinaryData();
        if (mb == nullptr) continue;
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::AudioFormatReader> rd (flac.createReaderFor (new juce::MemoryInputStream (*mb, true), true));
        if (! rd) continue;
        auto s = std::make_shared<Sample>();
        s->name = t["name"].toString();
        s->sampleRate = rd->sampleRate;
        s->audio.setSize ((int) rd->numChannels, (int) rd->lengthInSamples);
        rd->read (&s->audio, 0, (int) rd->lengthInSamples, 0, true, true);
        remap[(int) t["index"]] = (int) loaded.size();
        loaded.push_back (s);
    }
    sources = loaded;
    const int m = (int) root["main"];
    mainIdx = remap.count (m) ? remap[m] : -1;
    mainPeaks = mainIdx >= 0 ? peaksOf (*sources[(size_t) mainIdx], 0.0, sources[(size_t) mainIdx]->seconds(), 1600) : juce::Array<juce::var>();

    zones.clear();
    for (auto t : root.getChildWithName ("Zones"))
    {
        Zone z; z.id = nextZoneId++;
        z.a = t["a"]; z.b = t["b"];
        const int src = (int) t["src"];
        z.src = src < 0 ? -1 : (remap.count (src) ? remap[src] : -1);
        z.pitch = (float) (double) t["pitch"]; z.formant = (float) (double) t["formant"];
        zones.push_back (z);
    }
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr
        && juce::MessageManager::getInstance()->isThisTheMessageThread())
        for (auto& z : zones) requestRender (z);
    else
        renderAllZonesNow();
    rebuildSnapshot();
    bumpModel();
}

juce::AudioProcessorEditor* AquaGrainProcessor::createEditor() { return new AquaGrainEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AquaGrainProcessor(); }
