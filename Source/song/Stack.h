#pragma once
#include "Tune.h"

// Stacks from one vocal: doubles, harmonies and a choir, made here (no AI needed).
// A harmony follows the vocal note by note: each moment's note is found (like Auto-tune does), the note
// `steps` notes up or down the song's scale is the harmony's, and the voice is moved there with its formants
// kept. A double is the same line sung again: a few cents off, a few milliseconds late, panned away. A choir
// is many singers on the same notes, in three octaves (low, the line's own, high): each one its own take, with
// its own voice (formants), its timing drifting a little ahead and behind, its pitch wobbling and its level
// breathing, so it sounds like a room of people and not one voice copied at different pitches.
namespace lp::song::stack
{
// the note `steps` notes of the scale above (or below, negative) a note that's in it
inline int stepInScale (int midi, int steps, const tune::Settings& s)
{
    int n = midi;
    const int dir = steps > 0 ? 1 : -1;
    for (int k = 0; k < std::abs (steps); ++k)
    {
        do n += dir; while (! tune::allowed (n, s) && std::abs (n - midi) < 24);
    }
    return n;
}

struct Voice
{
    int steps = 0;            // 0 the line itself, 2 a third above, -4 a fifth below...
    float cents = 0.0f;       // a little off, like a second take
    float formant = 1.0f;     // another singer's voice (0.9 deeper, 1.1 brighter)
    float delayMs = 0.0f;     // a little late
    float pan = 0.0f;         // -1 left .. 1 right
    float gainDb = 0.0f;
    float semis = 0.0f;       // a whole shift: -12 the low singers, 12 the high ones
    float wanderMs = 0.0f;    // how far the singer drifts ahead and behind (a separate take, not a copy)
    float wobble = 0.6f;      // how unsteady its pitch is
    float drive = 0.0f;       // > 0: pushed, like shouting (a little grit, more bite)
};

// one voice of the stack, at the same length as the vocal
inline juce::AudioBuffer<float> sing (const juce::AudioBuffer<float>& in, double sr, const tune::Settings& s, const Voice& v)
{
    const int n = in.getNumSamples();
    const int hop = std::max (64, (int) (0.005 * sr));
    std::vector<float> mono ((size_t) n);
    for (int i = 0; i < n; ++i) mono[(size_t) i] = 0.5f * (in.getSample (0, i) + in.getSample (std::min (1, in.getNumChannels() - 1), i));
    std::vector<float> shift;
    if (v.steps != 0)
    {
        // where the line is, note by note, and the scale note `steps` away from each
        const auto pitch = tune::track (mono, sr, hop);
        const auto tgt = tune::targets (pitch, s);
        shift.assign (pitch.size(), 0.0f);
        float c = 0.0f;
        for (size_t f = 0; f < pitch.size(); ++f)
        {
            if (tgt[f] > 0.0)
            {
                const float want = (float) (stepInScale ((int) std::round (tgt[f]), v.steps, s) - std::round (tgt[f]));
                c = (f == 0 || tgt[f - 1] <= 0.0) ? want : c + (want - c) * 0.35f; // (a quick glide between harmony notes)
            }
            shift[f] = c; // (between notes it keeps the last one: a consonant keeps its vowel's shift)
        }
    }
    signalsmith::stretch::SignalsmithStretch<float> st;
    st.presetDefault (2, (float) sr);
    st.setFormantFactor (v.formant, true);
    const int lat = st.inputLatency() + st.outputLatency();
    const int delay = (int) std::round (v.delayMs * 0.001 * sr);
    const int total = n + lat;
    juce::AudioBuffer<float> src (2, total), dst (2, total);
    src.clear();
    for (int ch = 0; ch < 2; ++ch) src.copyFrom (ch, 0, in, std::min (ch, in.getNumChannels() - 1), 0, n);
    juce::Random rng ((juce::int64) (v.cents * 1000.0f + v.steps * 77 + v.delayMs * 13 + v.semis * 31 + v.formant * 991));
    float drift = 0.0f;
    // the singer's timing along the song: its delay, drifting slowly ahead and behind (two slow waves and a
    // smooth random walk). Reading it late by a changing amount bends its pitch, so that's taken out up front.
    const int frames = total / hop + 2;
    std::vector<float> lateMs ((size_t) frames, v.delayMs);
    if (v.wanderMs > 0.0f)
    {
        const float r1 = 0.11f + rng.nextFloat() * 0.08f, r2 = 0.031f + rng.nextFloat() * 0.03f;
        const float p1 = rng.nextFloat() * 6.283f, p2 = rng.nextFloat() * 6.283f;
        float walk = 0.0f, walkV = 0.0f;
        for (int f = 0; f < frames; ++f)
        {
            const float t = (float) (f * hop / sr);
            walkV += (rng.nextFloat() - 0.5f) * 0.002f - walkV * 0.01f - walk * 0.0004f;
            walk = juce::jlimit (-1.0f, 1.0f, walk + walkV);
            lateMs[(size_t) f] = std::max (0.0f, v.delayMs + v.wanderMs * (0.45f * std::sin (6.283f * r1 * t + p1) + 0.3f * std::sin (6.283f * r2 * t + p2) + 0.25f * walk));
        }
    }
    for (int pos = 0; pos < total; pos += hop)
    {
        const int len = std::min (hop, total - pos);
        const int frame = juce::jlimit (0, std::max (0, (int) shift.size() - 1), (pos - st.inputLatency()) / hop);
        drift += (rng.nextFloat() - 0.5f) * 0.6f - drift * 0.02f; // (a singer is never perfectly steady)
        drift = juce::jlimit (-25.0f, 25.0f, drift);
        const int of = juce::jlimit (0, frames - 2, pos / hop);
        const double slope = (lateMs[(size_t) of + 1] - lateMs[(size_t) of]) * 0.001 / ((double) hop / sr); // (how fast it's falling behind)
        const float fix = (float) (-12.0 * std::log2 (std::max (0.5, 1.0 - slope)));
        const float semis = (shift.empty() ? 0.0f : shift[(size_t) frame]) + v.semis + (v.cents + drift * v.wobble / 0.6f) * 0.01f + fix;
        st.setTransposeSemitones (semis, (float) (8000.0 / sr));
        const float* ins[2] = { src.getReadPointer (0, pos), src.getReadPointer (1, pos) };
        float* outs[2] = { dst.getWritePointer (0, pos), dst.getWritePointer (1, pos) };
        st.process (ins, len, outs, len);
    }
    // placed: late by its delay, panned, at its level
    juce::AudioBuffer<float> out (2, n);
    out.clear();
    const float g = juce::Decibels::decibelsToGain (v.gainDb);
    const float a = (juce::jlimit (-1.0f, 1.0f, v.pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    const float gl = std::cos (a) * 1.41421356f * g, gr = std::sin (a) * 1.41421356f * g;
    juce::ignoreUnused (delay);
    std::vector<float> mixed ((size_t) total);
    for (int i = 0; i < total; ++i) mixed[(size_t) i] = 0.5f * (dst.getSample (0, i) + dst.getSample (1, i));
    // a shouted voice: pushed into a soft clip, with more bite around 2 kHz
    juce::IIRFilter bite;
    if (v.drive > 0.0f)
    {
        bite.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, 2200.0, 0.8, 1.9f));
        const float k = 1.0f + v.drive;
        for (auto& x : mixed) x = std::tanh (bite.processSingleSampleRaw (x) * k) / std::tanh (k);
    }
    const float br = 0.07f + rng.nextFloat() * 0.06f, bp = rng.nextFloat() * 6.283f; // (its level breathes a little)
    for (int i = 0; i < n; ++i)
    {
        const int f = juce::jlimit (0, frames - 2, i / hop);
        const float fr = (float) (i - f * hop) / (float) hop;
        const double back = (lateMs[(size_t) f] * (1.0f - fr) + lateMs[(size_t) f + 1] * fr) * 0.001 * sr;
        const double at = lat + i - back;
        if (at < 0.0) continue;
        const int j = (int) at;
        if (j + 1 >= total) break;
        const float w = (float) (at - j);
        const float breathe = 1.0f + (v.wanderMs > 0.0f ? 0.14f * std::sin (6.283f * br * (float) (i / sr) + bp) : 0.0f);
        const float m = (mixed[(size_t) j] * (1.0f - w) + mixed[(size_t) j + 1] * w) * breathe;
        out.setSample (0, i, m * gl);
        out.setSample (1, i, m * gr);
    }
    return out;
}

// expression on a sung line: vibrato on a held note, a slide into a note from the one before
struct Bend { double t0 = 0, t1 = 0; float vibrato = 0.0f; float slideFrom = 0.0f; }; // seconds from the start; semitones

inline void express (juce::AudioBuffer<float>& buf, double sr, const std::vector<Bend>& bends)
{
    bool any = false;
    for (auto& b : bends) any = any || b.vibrato > 0.0f || std::abs (b.slideFrom) > 0.01f;
    if (! any || buf.getNumSamples() == 0) return;
    const int n = buf.getNumSamples();
    const int hop = std::max (64, (int) (0.005 * sr));
    std::vector<float> curve ((size_t) (n / hop + 2), 0.0f);
    for (auto& b : bends)
    {
        const double len = std::max (0.05, b.t1 - b.t0);
        for (size_t f = 0; f < curve.size(); ++f)
        {
            const double t = (double) f * hop / sr;
            if (t < b.t0 || t >= b.t1) continue;
            const double x = t - b.t0;
            float v = 0.0f;
            // a slide: starts at the note before and eases onto this one
            const double slideLen = std::min (0.18, len * 0.5);
            if (std::abs (b.slideFrom) > 0.01f && x < slideLen) { const double k = 1.0 - x / slideLen; v += (float) (b.slideFrom * k * k); }
            // vibrato: once the note has settled, growing in, about 5.5 times a second
            const double onset = std::min (0.3, len * 0.25);
            if (b.vibrato > 0.0f && x > onset)
                v += (float) (b.vibrato * 0.45 * std::min (1.0, (x - onset) / 0.25) * std::sin (2.0 * juce::MathConstants<double>::pi * 5.5 * (x - onset)));
            curve[f] += v;
        }
    }
    signalsmith::stretch::SignalsmithStretch<float> st;
    st.presetDefault (2, (float) sr);
    st.setFormantFactor (1.0f, true);
    const int lat = st.inputLatency() + st.outputLatency();
    const int total = n + lat;
    juce::AudioBuffer<float> src (2, total), dst (2, total);
    src.clear();
    for (int ch = 0; ch < 2; ++ch) src.copyFrom (ch, 0, buf, std::min (ch, buf.getNumChannels() - 1), 0, n);
    for (int pos = 0; pos < total; pos += hop)
    {
        const int len = std::min (hop, total - pos);
        const int frame = juce::jlimit (0, (int) curve.size() - 1, (pos - st.inputLatency()) / hop);
        st.setTransposeSemitones (curve[(size_t) frame], (float) (8000.0 / sr));
        const float* ins[2] = { src.getReadPointer (0, pos), src.getReadPointer (1, pos) };
        float* outs[2] = { dst.getWritePointer (0, pos), dst.getWritePointer (1, pos) };
        st.process (ins, len, outs, len);
    }
    buf.setSize (2, n, false, false, true);
    for (int ch = 0; ch < 2; ++ch) buf.copyFrom (ch, 0, dst, ch, lat, n);
}

enum class Kind { Double, ThirdAbove, FifthBelow, Choir, KidsChoir, ShoutChoir };

inline std::vector<Voice> voicesFor (Kind k)
{
    //  steps cents formant delay  pan  gain  semis wander wobble drive
    switch (k)
    {
        case Kind::Double:     return { { 0, -9.0f, 1.0f, 22.0f, -0.75f, -3.0f }, { 0, 8.0f, 1.0f, 34.0f, 0.75f, -3.0f } };
        case Kind::ThirdAbove: return { { 2, 0.0f, 1.0f, 12.0f, -0.35f, -4.0f }, { 2, 7.0f, 1.0f, 28.0f, 0.35f, -6.0f } };
        case Kind::FifthBelow: return { { -4, 0.0f, 1.0f, 14.0f, 0.35f, -4.0f }, { -4, -6.0f, 1.0f, 30.0f, -0.35f, -6.0f } };
        // gospel: men an octave down, the line's own octave, women an octave up; warm, a little loose
        case Kind::Choir:      return { { 0, -8.0f, 0.96f, 18.0f, -0.6f,  -8.0f,   0.0f, 14.0f, 0.8f },
                                        { 0,  7.0f, 1.04f, 34.0f,  0.55f, -8.0f,   0.0f, 16.0f, 0.8f },
                                        { 0, -3.0f, 0.92f, 52.0f, -0.2f,  -9.0f,   0.0f, 18.0f, 0.9f },
                                        { 0, 11.0f, 1.00f, 27.0f,  0.85f, -9.0f,   0.0f, 15.0f, 0.8f },
                                        { 0, -6.0f, 0.90f, 30.0f, -0.4f,  -9.0f, -12.0f, 16.0f, 0.7f },
                                        { 0,  8.0f, 0.86f, 44.0f,  0.35f,-10.0f, -12.0f, 18.0f, 0.7f },
                                        { 0,  2.0f, 0.93f, 22.0f,  0.75f,-11.0f, -12.0f, 14.0f, 0.8f },
                                        { 0,  5.0f, 1.10f, 24.0f,  0.4f, -11.0f,  12.0f, 15.0f, 0.9f },
                                        { 0, -9.0f, 1.14f, 40.0f, -0.5f, -12.0f,  12.0f, 17.0f, 0.9f },
                                        { 0,  3.0f, 1.08f, 33.0f, -0.85f,-12.0f,  12.0f, 16.0f, 0.9f } };
        // kids: small voices (bright formants), mostly an octave up, looser timing and pitch
        case Kind::KidsChoir:  return { { 0, -7.0f, 1.20f, 20.0f, -0.5f,  -8.0f,   0.0f, 20.0f, 1.0f },
                                        { 0,  9.0f, 1.25f, 38.0f,  0.6f,  -8.0f,   0.0f, 22.0f, 1.1f },
                                        { 0, -2.0f, 1.18f, 30.0f,  0.1f,  -9.0f,   0.0f, 20.0f, 1.0f },
                                        { 0,  6.0f, 1.22f, 26.0f, -0.8f,  -9.0f,  12.0f, 22.0f, 1.1f },
                                        { 0, -8.0f, 1.28f, 46.0f,  0.8f,  -9.0f,  12.0f, 24.0f, 1.2f },
                                        { 0,  3.0f, 1.24f, 34.0f, -0.3f, -10.0f,  12.0f, 20.0f, 1.0f },
                                        { 0, -5.0f, 1.30f, 22.0f,  0.35f,-10.0f,  12.0f, 22.0f, 1.1f },
                                        { 0, 10.0f, 1.21f, 50.0f, -0.6f, -10.0f,  12.0f, 24.0f, 1.2f } };
        // shout: all men, the line's own octave and one down, pushed hard, steadier pitch, sloppier timing
        case Kind::ShoutChoir: return { { 0, -6.0f, 0.94f, 16.0f, -0.55f, -8.0f,   0.0f, 22.0f, 0.5f, 3.0f },
                                        { 0,  7.0f, 0.90f, 36.0f,  0.6f,  -8.0f,   0.0f, 26.0f, 0.5f, 3.5f },
                                        { 0, -2.0f, 0.97f, 28.0f,  0.15f, -9.0f,   0.0f, 24.0f, 0.5f, 3.0f },
                                        { 0, 10.0f, 0.88f, 48.0f, -0.85f, -9.0f,   0.0f, 28.0f, 0.6f, 4.0f },
                                        { 0,  4.0f, 0.92f, 22.0f,  0.85f, -9.0f,   0.0f, 24.0f, 0.5f, 3.5f },
                                        { 0, -8.0f, 0.88f, 32.0f, -0.35f,-10.0f, -12.0f, 24.0f, 0.5f, 3.0f },
                                        { 0,  6.0f, 0.85f, 42.0f,  0.4f, -10.0f, -12.0f, 26.0f, 0.5f, 3.0f },
                                        { 0, -4.0f, 0.90f, 26.0f, -0.7f, -11.0f, -12.0f, 22.0f, 0.5f, 3.5f } };
    }
    return {};
}

inline bool isChoir (Kind k) { return k == Kind::Choir || k == Kind::KidsChoir || k == Kind::ShoutChoir; }

inline const char* nameOf (Kind k)
{
    switch (k)
    {
        case Kind::Double: return "double";
        case Kind::ThirdAbove: return "harmony above";
        case Kind::FifthBelow: return "harmony below";
        case Kind::Choir: return "gospel choir";
        case Kind::KidsChoir: return "kids choir";
        case Kind::ShoutChoir: return "shout choir";
    }
    return "stack";
}

// the whole stack, mixed (only where the vocal sings: the silence around it is left alone)
inline juce::AudioBuffer<float> make (const juce::AudioBuffer<float>& in, double sr, const tune::Settings& s, Kind k)
{
    const int n = in.getNumSamples();
    int a = n, b = 0;
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
    {
        const float* d = in.getReadPointer (ch);
        for (int i = 0; i < n; ++i) if (std::abs (d[i]) > 1.0e-4f) { a = std::min (a, i); b = std::max (b, i); }
    }
    juce::AudioBuffer<float> out (2, n);
    out.clear();
    if (b <= a) return out;
    a = std::max (0, a - (int) (0.05 * sr));
    b = std::min (n, b + (int) (0.3 * sr));
    juce::AudioBuffer<float> part (2, b - a);
    for (int ch = 0; ch < 2; ++ch) part.copyFrom (ch, 0, in, std::min (ch, in.getNumChannels() - 1), a, b - a);
    for (auto& v : voicesFor (k))
    {
        const auto one = sing (part, sr, s, v);
        for (int ch = 0; ch < 2; ++ch) out.addFrom (ch, a, one, ch, 0, b - a);
    }
    // a choir sits about as loud as the vocal it came from (many voices add up)
    if (isChoir (k))
    {
        double ei = 0, eo = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = a; i < b; ++i) { ei += juce::square ((double) part.getSample (ch, i - a)); eo += juce::square ((double) out.getSample (ch, i)); }
        if (eo > 1.0e-9) out.applyGain ((float) std::min (4.0, std::sqrt (ei / eo)));
        const float pk = out.getMagnitude (0, n);
        if (pk > 0.97f) out.applyGain (0.97f / pk);
    }
    return out;
}
} // namespace lp::song::stack
