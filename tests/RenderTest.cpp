// Offline checks for AquaGrain:
//  1. the sound is identical for any host block size (no "bounce is louder" problems)
//  2. save → load gives the same sound
//  3. levels / NaN / CPU, and audio files to listen to.
#include "../Source/PluginProcessor.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <iostream>

using namespace juce;
static int failures = 0;

static AudioBuffer<float> render (AquaGrainProcessor& p, int block, double seconds, bool offline = false)
{
    const double sr = 48000.0;
    p.setNonRealtime (offline);
    p.setPlayConfigDetails (0, 2, sr, block);
    p.prepareToPlay (sr, block);
    const int total = (int) (sr * seconds);
    AudioBuffer<float> all (2, total), buf (2, block);
    struct N { int note; double on, len; };
    const std::vector<N> notes { { 60, 0.05, 2.2 }, { 64, 0.05, 2.2 }, { 67, 0.6, 1.6 }, { 55, 2.6, 2.0 }, { 72, 2.9, 1.2 } };
    for (int pos = 0; pos < total; pos += block)
    {
        MidiBuffer midi;
        const int len = std::min (block, total - pos);
        for (auto& n : notes)
        {
            const int on = (int) (n.on * sr), off = (int) ((n.on + n.len) * sr);
            if (on >= pos && on < pos + len) midi.addEvent (MidiMessage::noteOn (1, n.note, (uint8) 100), on - pos);
            if (off >= pos && off < pos + len) midi.addEvent (MidiMessage::noteOff (1, n.note), off - pos);
        }
        AudioBuffer<float> b (buf.getArrayOfWritePointers(), 2, len);
        p.processBlock (b, midi);
        for (int c = 0; c < 2; ++c) all.copyFrom (c, pos, b, c, 0, len);
    }
    return all;
}

static void writeWav (const AudioBuffer<float>& b, const File& f, double sr = 48000.0)
{
    f.deleteFile();
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (new FileOutputStream (f), sr, 2, 24, {}, 0));
    if (w) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

static double maxDiff (const AudioBuffer<float>& a, const AudioBuffer<float>& b)
{
    double m = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            m = std::max (m, (double) std::abs (a.getSample (c, i) - b.getSample (c, i)));
    return m;
}

static void report (const String& name, const AudioBuffer<float>& b)
{
    bool bad = false; float peak = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
        { const float v = b.getSample (c, i); if (! std::isfinite (v)) bad = true; peak = std::max (peak, std::abs (v)); }
    const float rms = b.getRMSLevel (0, 0, b.getNumSamples());
    std::cout << name << ": peak " << Decibels::gainToDecibels (peak) << " dB, rms " << Decibels::gainToDecibels (rms) << " dB" << (bad ? " NAN!" : "") << std::endl;
    if (bad || peak < 0.01f || peak > 1.0f) ++failures;
}

// Test material: a piano-like chord loop and a sung vowel (for the formant check).
static MemoryBlock makeWav (bool vowel)
{
    const double sr = 44100; const int n = (int) (sr * 8);
    AudioBuffer<float> b (2, n); b.clear();
    if (! vowel)
    {
        const int seq[4][4] = { { 48, 55, 64, 71 }, { 45, 52, 60, 67 }, { 41, 48, 57, 64 }, { 43, 50, 59, 66 } };
        for (int bar = 0; bar < 8; ++bar)
            for (int j = 0; j < 4; ++j)
            {
                const int st = (int) ((bar + j * 0.12) * sr);
                const double f = 440 * std::pow (2.0, (seq[bar % 4][j] - 69) / 12.0);
                for (int h = 1; h <= 10; ++h)
                {
                    const double fh = f * h * std::sqrt (1 + 0.0004 * h * h);
                    if (fh > sr / 2.2) break;
                    const double a = 0.25 / std::pow (h, 1.2), dec = 0.7 + h * 0.35;
                    for (int i = 0; i < sr * 2.5 && st + i < n; ++i)
                    {
                        const float s = (float) (a * std::exp (-i / sr * dec) * std::min (1.0, i / 120.0) * std::sin (2 * MathConstants<double>::pi * fh * i / sr));
                        b.addSample (0, st + i, s * (0.7f - j * 0.1f)); b.addSample (1, st + i, s * (0.3f + j * 0.1f));
                    }
                }
            }
    }
    else
    {
        // sawtooth through three formant resonators ("ah")
        const double F[3] = { 730, 1090, 2440 }, A[3] = { 1, 0.6, 0.35 };
        double ph = 0; double s1[3] {}, s2[3] {};
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr, f0 = 196 * (1 + 0.012 * std::sin (2 * MathConstants<double>::pi * 5.2 * t));
            ph += f0 / sr; ph -= std::floor (ph);
            const double x = 2 * ph - 1; double y = 0;
            for (int k = 0; k < 3; ++k)
            {
                const double r = std::exp (-MathConstants<double>::pi * 90 / sr), w = 2 * MathConstants<double>::pi * F[k] / sr;
                const double o = x * (1 - r) + 2 * r * std::cos (w) * s1[k] - r * r * s2[k];
                s2[k] = s1[k]; s1[k] = o; y += o * A[k];
            }
            b.setSample (0, i, (float) y * 0.5f); b.setSample (1, i, (float) y * 0.5f);
        }
    }
    b.applyGain (0.8f / std::max (0.001f, b.getMagnitude (0, n)));
    MemoryBlock mb;
    {
        WavAudioFormat wav;
        auto* raw = new MemoryOutputStream (mb, false);
        std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (raw, sr, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, n);
    }
    return mb;
}

static void setParam (AquaGrainProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    const File out = argc > 1 ? File (argv[1]) : File::getCurrentWorkingDirectory().getChildFile ("renders");
    out.createDirectory();

    AquaGrainProcessor p;
    if (! p.loadAudio (makeWav (false), "PIANO.wav", -1)) { std::cout << "load failed\n"; return 1; }
    setParam (p, "position", 0.2f);
    auto a = render (p, 512, 5.5);
    report ("01 main only", a);
    writeWav (a, out.getChildFile ("01_main.wav"));

    // zone 1: the same part of the main audio, +5 st, formants kept
    const int z1 = p.zoneNew (0.15, 0.30);
    juce::DynamicObject::Ptr o1 = new juce::DynamicObject(); o1->setProperty ("pitch", 5); o1->setProperty ("formant", 1.0);
    p.zoneSet (z1, juce::var (o1.get()));
    // zone 2: another file (vowel), -7 st
    const int z2 = p.zoneNew (0.5, 0.7);
    p.loadAudio (makeWav (true), "VOX.wav", z2);
    juce::DynamicObject::Ptr o2 = new juce::DynamicObject(); o2->setProperty ("pitch", -7); o2->setProperty ("formant", 1.0);
    p.zoneSet (z2, juce::var (o2.get()));
    // a new zone over part of zone 2 must cut it, never overlap
    const int z3 = p.zoneNew (0.65, 0.8);
    p.renderAllZonesNow();
    {
        auto m = p.makeModel();
        auto* zs = m["zones"].getArray();
        std::cout << "zones:";
        double lastB = -1; bool overlap = false;
        for (auto& z : *zs) { std::cout << " [" << (double) z["a"] << "-" << (double) z["b"] << " src " << (int) z["src"] << " " << (double) z["pitch"] << "st]"; if ((double) z["a"] < lastB - 1e-9) overlap = true; lastB = z["b"]; }
        std::cout << (overlap ? "  OVERLAP!" : "  no overlap") << std::endl;
        if (overlap || zs->size() != 3) ++failures;
    }
    juce::ignoreUnused (z3);
    out.getChildFile ("model.json").replaceWithText (JSON::toString (p.makeModel(), true));

    // 1. block size independence (and realtime vs offline bounce)
    auto b512 = render (p, 512, 5.5);
    auto b37  = render (p, 37, 5.5);
    auto b1024off = render (p, 1024, 5.5, true);
    const double d1 = maxDiff (b512, b37), d2 = maxDiff (b512, b1024off);
    std::cout << "block 512 vs 37: max diff " << d1 << " | realtime 512 vs offline 1024: max diff " << d2 << std::endl;
    if (d1 > 1e-6 || d2 > 1e-6) ++failures;
    report ("02 zone +5st (formant 100%)", b512);
    writeWav (b512, out.getChildFile ("02_zone_plus5_formant100.wav"));

    // formant 0 for comparison
    juce::DynamicObject::Ptr o3 = new juce::DynamicObject(); o3->setProperty ("formant", 0.0);
    p.zoneSet (z1, juce::var (o3.get())); p.renderAllZonesNow();
    auto f0 = render (p, 512, 5.5);
    report ("03 zone +5st (formant 0%)", f0);
    writeWav (f0, out.getChildFile ("03_zone_plus5_formant0.wav"));
    juce::DynamicObject::Ptr o4 = new juce::DynamicObject(); o4->setProperty ("formant", 1.0);
    p.zoneSet (z1, juce::var (o4.get())); p.renderAllZonesNow();

    // vowel zone
    setParam (p, "position", 0.55f);
    auto v = render (p, 512, 5.5);
    report ("04 VOX zone -7st", v);
    writeWav (v, out.getChildFile ("04_vox_zone_minus7.wav"));

    // CLOUD mode
    setParam (p, "mode", 2); setParam (p, "position", 0.2f);
    const auto t0 = Time::getMillisecondCounterHiRes();
    auto c = render (p, 512, 5.5);
    const double ms = Time::getMillisecondCounterHiRes() - t0;
    report ("05 cloud", c);
    std::cout << "cpu: " << (ms / 5500.0 * 100.0) << "% of realtime (5 notes)" << std::endl;
    writeWav (c, out.getChildFile ("05_cloud.wav"));

    // 2. save → load
    MemoryBlock state; p.getStateInformation (state);
    std::cout << "state size " << state.getSize() / 1024 << " KB" << std::endl;
    AquaGrainProcessor q;
    q.setStateInformation (state.getData(), (int) state.getSize());
    q.renderAllZonesNow();
    auto c2 = render (q, 512, 5.5);
    const double d3 = maxDiff (c, c2);
    std::cout << "save/load: max diff " << d3 << std::endl;
    if (d3 > 2e-3) ++failures;

    std::cout << (failures ? "FAILED " : "ALL OK ") << failures << std::endl;
    return failures ? 1 : 0;
}
