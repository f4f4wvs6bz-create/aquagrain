#pragma once
// Renders the audio a zone plays: the chosen source (looped, or the same part of the main
// sample), shifted in pitch with formant preservation (Signalsmith Stretch, MIT licence).

#include "Engine.h"
#include <signalsmith-stretch/signalsmith-stretch.h>

namespace aquagrain
{

struct ZoneJob
{
    SamplePtr source;       // the zone's audio source
    bool sameAsMain = true; // true: take the same time range of the main sample
    double a = 0, b = 0, mainDur = 1;
    float pitch = 0;        // semitones
    float formant = 1;      // 0..1  (1 = formants stay where they are)
};

inline SamplePtr renderZone (const ZoneJob& j)
{
    if (j.source == nullptr || j.source->audio.getNumSamples() == 0) return {};
    const auto& in = j.source->audio;
    const double sr = j.source->sampleRate;
    const int nch = juce::jmin (2, in.getNumChannels());
    const int n = (int) std::ceil (((j.b - j.a) * j.mainDur + 1.2) * sr);
    const int start = j.sameAsMain ? (int) std::round (j.a * j.mainDur * sr) : 0;

    juce::AudioBuffer<float> src (nch, n);
    for (int c = 0; c < nch; ++c)
    {
        const float* d = in.getReadPointer (c);
        float* o = src.getWritePointer (c);
        const int len = in.getNumSamples();
        for (int i = 0; i < n; ++i)
        {
            const int k = start + i;
            o[i] = j.sameAsMain ? (k < len ? d[k] : 0.0f) : d[k % len];
        }
    }

    auto out = std::make_shared<Sample>();
    out->name = j.source->name;
    out->sampleRate = sr;

    if (std::abs (j.pitch) < 0.001f)
    {
        out->audio = std::move (src);
        return out;
    }

    out->audio.setSize (nch, n);
    signalsmith::stretch::SignalsmithStretch<float> st;
    st.presetDefault (nch, (float) sr);
    st.setTransposeSemitones (j.pitch);
    // Formant amount: 1 → formants kept in place, 0 → formants move with the pitch.
    const float ratio = std::pow (2.0f, j.pitch / 12.0f);
    st.setFormantFactor (std::pow (ratio, 1.0f - juce::jlimit (0.0f, 1.0f, j.formant)), true);

    std::vector<float*> ins, outs;
    for (int c = 0; c < nch; ++c) { ins.push_back (src.getWritePointer (c)); outs.push_back (out->audio.getWritePointer (c)); }
    if (! st.exact (ins, n, outs, n))
        out->audio.makeCopyOf (src);

    // keep the same loudness as the source part (pitch / formant changes shouldn't change the level)
    double ei = 0, eo = 0;
    for (int c = 0; c < nch; ++c)
    {
        const float* x = src.getReadPointer (c); const float* y = out->audio.getReadPointer (c);
        for (int i = 0; i < n; ++i) { ei += (double) x[i] * x[i]; eo += (double) y[i] * y[i]; }
    }
    if (eo > 1e-12 && ei > 1e-12)
        out->audio.applyGain ((float) juce::jlimit (0.25, 4.0, std::sqrt (ei / eo)));
    return out;
}

} // namespace aquagrain
