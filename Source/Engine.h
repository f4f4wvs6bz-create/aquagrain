#pragma once
// AquaGrain – granular sampler engine.
// Everything runs per sample, so the result does not depend on the host block size
// (the project playback and the bounce give the same sound and the same level).

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <memory>
#include <vector>
#include <cmath>
#include <array>

namespace aquagrain
{

struct Sample
{
    juce::String name;
    juce::AudioBuffer<float> audio;   // 1 or 2 channels
    double sampleRate = 44100.0;
    double seconds() const { return audio.getNumSamples() / sampleRate; }
};
using SamplePtr = std::shared_ptr<const Sample>;

// What the audio thread reads. Built on the message thread, swapped in atomically.
struct Snapshot
{
    SamplePtr main;
    struct Zone { double a = 0, b = 0; SamplePtr rendered; };
    std::vector<Zone> zones;        // sorted, never overlapping

    const Zone* zoneAt (double u) const
    {
        for (auto& z : zones)
            if (u >= z.a && u < z.b) return &z;
        return nullptr;
    }
};

struct Params
{
    float position = 0.18f, scan = 0.3f, size = 0.25f, shape = 0.85f, variation = 0.12f, density = 6.0f;
    float transpose = 0, spread = 0, width = 0.5f, lfoRate = 0.5f, lfoAmt = 0;
    float cutoff = 16000, res = 1, space = 0.3f, volume = -3;
    float attack = 0.01f, decay = 0.6f, sustain = 0.8f, release = 0.8f;
    int ftype = 0;       // 0 LP, 1 BP, 2 HP
    int mode = 0;        // 0 CLASSIC, 1 LOOP, 2 CLOUD
    bool mono = false, hold = false;
};

// Grain start event for the display.
struct GrainViz { float u, len, drift; bool inZone; double when; };

//==============================================================================
class Freeverb
{
public:
    void prepare (double sr)
    {
        static const int cb[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
        static const int ap[4] = { 556, 441, 341, 225 };
        const double k = sr / 44100.0;
        for (int c = 0; c < 2; ++c)
        {
            for (int i = 0; i < 8; ++i) comb[c][i].init ((int) std::round ((cb[i] + c * 23) * k));
            for (int i = 0; i < 4; ++i) all[c][i].init ((int) std::round ((ap[i] + c * 23) * k));
        }
    }
    void reset() { for (auto& ch : comb) for (auto& x : ch) x.clear(); for (auto& ch : all) for (auto& x : ch) x.clear(); }
    void process (float inL, float inR, float& outL, float& outR)
    {
        const float in = (inL + inR) * 0.015f;
        float o[2] = { 0, 0 };
        for (int c = 0; c < 2; ++c)
        {
            for (auto& cf : comb[c]) o[c] += cf.tick (in);
            for (auto& a : all[c]) o[c] = a.tick (o[c]);
        }
        outL = o[0]; outR = o[1];
    }
private:
    struct Comb
    {
        std::vector<float> b; int k = 0; float f = 0;
        void init (int n) { b.assign ((size_t) juce::jmax (1, n), 0.0f); k = 0; f = 0; }
        void clear() { std::fill (b.begin(), b.end(), 0.0f); f = 0; k = 0; }
        float tick (float x) { float o = b[(size_t) k]; f = o * 0.7f + f * 0.3f; b[(size_t) k] = x + f * 0.86f; if (++k >= (int) b.size()) k = 0; return o; }
    };
    struct AP
    {
        std::vector<float> b; int k = 0;
        void init (int n) { b.assign ((size_t) juce::jmax (1, n), 0.0f); k = 0; }
        void clear() { std::fill (b.begin(), b.end(), 0.0f); k = 0; }
        float tick (float x) { float bo = b[(size_t) k]; float o = -x + bo; b[(size_t) k] = x + bo * 0.5f; if (++k >= (int) b.size()) k = 0; return o; }
    };
    Comb comb[2][8];
    AP all[2][4];
};

//==============================================================================
class Engine
{
public:
    static constexpr int maxVoices = 8, maxGrains = 512;

    Engine() { for (auto& d : dispPos) d.store (-1.0f); }

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        verb.prepare (sr);
        reset();
        for (int i = 0; i < winSize; ++i)
            win[i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * (float) i / (float) (winSize - 1)); // rising half of Hann
    }

    void reset()
    {
        for (auto& v : voices) v = Voice{};
        for (auto& g : grains) g.active = false;
        verb.reset();
        for (auto& s : svf) s = SVF{};
        rng = juce::Random (0x41474E);
        clock = 0;
        smCut = -1;
    }

    void setSnapshot (const Snapshot* s) { snap.store (s, std::memory_order_release); }

    // --- MIDI
    void noteOn (int note, float vel)
    {
        if (params.mono)
            for (auto& v : voices) if (v.on && ! v.released) startRelease (v, true);
        for (auto& v : voices) if (v.on && v.note == note && ! v.released) startRelease (v, true);

        Voice* free = nullptr;
        for (auto& v : voices) if (! v.on) { free = &v; break; }
        if (free == nullptr)  // steal the oldest
        {
            free = &voices[0];
            for (auto& v : voices) if (v.age > free->age) free = &v;
        }
        *free = Voice{};
        free->on = true; free->note = note; free->vel = vel;
        free->env.setSampleRate (sr);
        free->env.setParameters ({ params.attack, params.decay, params.sustain, params.release });
        free->env.noteOn();
        free->nextGrain = 0;
        keysDown[note & 127] = true;
    }

    void noteOff (int note)
    {
        keysDown[note & 127] = false;
        if (params.hold) return;
        for (auto& v : voices) if (v.on && v.note == note && ! v.released) startRelease (v, false);
    }

    void allNotesOff()
    {
        for (auto& k : keysDown) k = false;
        for (auto& v : voices) if (v.on) startRelease (v, false);
    }

    void holdReleased()
    {
        for (auto& v : voices) if (v.on && ! v.released && ! keysDown[v.note & 127]) startRelease (v, false);
    }

    int activeVoices() const { int n = 0; for (auto& v : voices) if (v.on && ! v.released) ++n; return n; }

    // --- render one sample frame (adds into outL/outR)
    void renderFrame (float& outL, float& outR)
    {
        const Snapshot* s = snap.load (std::memory_order_acquire);
        float l = 0, r = 0;

        if (s != nullptr && s->main != nullptr && s->main->audio.getNumSamples() > 0)
        {
            const double mainDur = s->main->seconds();
            for (auto& v : voices)
            {
                if (! v.on) continue;
                if (--v.nextGrain <= 0)
                {
                    spawn (v, *s, mainDur);
                    const double iv = params.size / juce::jmax (1.0f, params.density);
                    const double jit = params.mode == 2 ? -std::log (1.0 - rng.nextDouble() * 0.999)
                                                         : 0.75 + rng.nextDouble() * 0.5;
                    v.nextGrain = juce::jmax (1, (int) std::round (iv * jit * sr));
                }
            }

            for (auto& g : grains)
            {
                if (! g.active) continue;
                const float x = (float) g.age / (float) g.len;
                const float w = window (x, g.shape) * g.amp * voices[(size_t) g.voice].level;
                const float smp = read (g.data, g.n, g.pos);
                l += smp * w * g.gl;
                r += smp * w * g.gr;
                g.pos += g.inc;
                if (++g.age >= g.len || g.pos >= g.n - 3) g.active = false;
            }
        }

        // voice envelopes (after the grains so a voice ends cleanly)
        if ((clock & 511) == 0)
            for (int i = 0; i < maxVoices; ++i)
            {
                auto& v = voices[(size_t) i];
                const bool show = v.on && ! v.released && s != nullptr && s->main != nullptr && s->main->audio.getNumSamples() > 0;
                dispPos[i].store (show ? (float) voicePos (v, s->main->seconds()) : -1.0f, std::memory_order_relaxed);
            }
        for (auto& v : voices)
        {
            if (! v.on) continue;
            v.level = v.env.getNextSample() * v.vel;
            ++v.age;
            if (v.released && ! v.env.isActive()) v.on = false;
        }

        // filter
        if ((clock & 15) == 0) updateFilter();
        for (int c = 0; c < 2; ++c)
        {
            float& x = c == 0 ? l : r;
            x = svf[c].tick (x, g1, kq, params.ftype);
        }

        // space
        float vl, vr;
        verb.process (l, r, vl, vr);
        const float sp = params.space;
        const float dry = std::cos (sp * juce::MathConstants<float>::halfPi);
        const float wet = std::sin (sp * juce::MathConstants<float>::halfPi) * 2.4f;
        l = l * dry + vl * wet;
        r = r * dry + vr * wet;

        const float vol = juce::Decibels::decibelsToGain (params.volume, -60.0f);
        outL += soft (l * vol);
        outR += soft (r * vol);
        ++clock;
    }

    Params params;
    std::atomic<int> vizWrite { 0 };
    GrainViz viz[256];
    double nowSeconds() const { return (double) clock / sr; }

    // Playhead positions for the display (normalised, -1 = idle). Written by the audio thread.
    std::atomic<float> dispPos[maxVoices];

private:
    struct Voice
    {
        bool on = false, released = false;
        int note = 60; float vel = 1, level = 0;
        juce::ADSR env;
        long long age = 0;
        int nextGrain = 0;
    };
    struct Grain
    {
        bool active = false;
        const float* data = nullptr; int n = 0;
        double pos = 0, inc = 1;
        int age = 0, len = 1, voice = 0;
        float amp = 0, gl = 0, gr = 0, shape = 0.85f;
    };
    struct SVF
    {
        float ic1 = 0, ic2 = 0;
        float tick (float x, float g, float k, int type)
        {
            const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
            if (type == 1) return v1 * k;            // band
            if (type == 2) return x - k * v1 - v2;   // high
            return v2;                               // low
        }
    };

    void startRelease (Voice& v, bool fast)
    {
        v.released = true;
        if (fast) v.env.setParameters ({ params.attack, params.decay, params.sustain, 0.03f });
        else      v.env.setParameters ({ params.attack, params.decay, params.sustain, params.release });
        v.env.noteOff();
    }

    double voicePos (const Voice& v, double mainDur) const
    {
        const double el = (double) v.age / sr;
        const double t = (double) clock / sr;
        double p = params.position + std::sin (juce::MathConstants<double>::twoPi * params.lfoRate * t) * params.lfoAmt * 0.2;
        if (params.mode == 0)
        {
            const double w = juce::jmax (0.02, params.size * 2.0) / mainDur;
            if (params.scan > 0) p += std::fmod (el * params.scan / mainDur, w);
        }
        else if (params.mode == 1)
        {
            const double span = 0.12, ph = (el * params.scan / mainDur) / span;
            const double f = std::fmod (ph, 1.0);
            p += (std::fmod (ph, 2.0) < 1.0 ? f : 1.0 - f) * span;
        }
        return juce::jlimit (0.0, 0.999, p);
    }

    void spawn (Voice& v, const Snapshot& s, double mainDur)
    {
        const double base = voicePos (v, mainDur);
        const double vr = params.mode == 2 ? params.variation * 2.0 : params.variation;
        const int vi = (int) (&v - voices.data());

        for (int ch = 0; ch < 2; ++ch)
        {
            const double u = juce::jlimit (0.0, 0.999, base + (rng.nextDouble() * 2 - 1) * vr * 0.25 + (ch ? 0.0015 : 0.0));
            const auto* z = s.zoneAt (u);
            const Sample* src = (z != nullptr && z->rendered != nullptr) ? z->rendered.get() : s.main.get();
            const double offSec = (src != s.main.get()) ? (u - z->a) * mainDur : u * mainDur;
            const int nch = src->audio.getNumChannels();
            const float* data = src->audio.getReadPointer (juce::jmin (ch, nch - 1));
            const int n = src->audio.getNumSamples();

            const double semis = v.note - 60 + params.transpose + (rng.nextDouble() * 2 - 1) * params.spread
                               + (rng.nextDouble() * 2 - 1) * 0.04;
            const double rate = std::pow (2.0, semis / 12.0);
            const double lenSec = params.size * (0.9 + rng.nextDouble() * 0.2);
            const double side = ch ? 1.0 : -1.0;
            const double pan = juce::jlimit (-1.0, 1.0, side * params.width * (0.35 + rng.nextDouble() * 0.65));

            Grain* g = nullptr;
            for (auto& x : grains) if (! x.active) { g = &x; break; }
            if (g == nullptr) return;

            g->active = true;
            g->data = data; g->n = n;
            g->pos = juce::jlimit (1.0, (double) juce::jmax (1, n - 4), offSec * src->sampleRate);
            g->inc = rate * src->sampleRate / sr;
            g->age = 0;
            g->len = juce::jmax (8, (int) (lenSec * sr));
            g->voice = vi;
            g->shape = params.shape;
            g->amp = 1.1f / std::sqrt (juce::jmax (1.0f, params.density));
            const double a = (pan + 1.0) * juce::MathConstants<double>::pi * 0.25;
            g->gl = (float) std::cos (a);
            g->gr = (float) std::sin (a);

            if (ch == 0)
            {
                const int w = vizWrite.load (std::memory_order_relaxed);
                viz[w & 255] = { (float) u, (float) lenSec, (float) (rate / mainDur), z != nullptr, (double) clock / sr };
                vizWrite.store (w + 1, std::memory_order_release);
            }
        }
    }

    float window (float x, float shape) const
    {
        const float a = juce::jmax (0.04f, shape);
        float t;
        if (x < a * 0.5f) t = x / (a * 0.5f);
        else if (x > 1.0f - a * 0.5f) t = (1.0f - x) / (a * 0.5f);
        else return 1.0f;
        const int i = juce::jlimit (0, winSize - 1, (int) (t * (winSize - 1)));
        return win[i];
    }

    static float read (const float* d, int n, double pos)
    {
        const int i = (int) pos;
        if (i < 1 || i >= n - 2) return 0;
        const float f = (float) (pos - i);
        const float y0 = d[i - 1], y1 = d[i], y2 = d[i + 1], y3 = d[i + 2];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }

    static float soft (float x)
    {
        const float t = 0.85f;
        const float ax = std::abs (x);
        if (ax <= t) return x;
        const float o = t + (1.0f - t) * std::tanh ((ax - t) / (1.0f - t));
        return x < 0 ? -o : o;
    }

    void updateFilter()
    {
        const float target = juce::jlimit (20.0f, (float) (sr * 0.45), params.cutoff);
        smCut = smCut < 0 ? target : smCut + (target - smCut) * 0.08f;
        g1 = std::tan (juce::MathConstants<float>::pi * smCut / (float) sr);
        kq = 1.0f / juce::jmax (0.3f, params.res);
    }

    double sr = 44100;
    long long clock = 0;
    std::atomic<const Snapshot*> snap { nullptr };
    std::array<Voice, maxVoices> voices;
    std::array<Grain, maxGrains> grains;
    bool keysDown[128] {};
    SVF svf[2];
    float g1 = 1, kq = 1, smCut = -1;
    Freeverb verb;
    juce::Random rng { 0x41474E };
    static constexpr int winSize = 1024;
    float win[winSize] {};
};

} // namespace aquagrain
