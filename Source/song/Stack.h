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
    bool tone = true;         // a singer: its own tone and breath (off for a guide an AI voice will sing from)
};

// one voice of the stack, at the same length as the vocal. For a choir singer (wanderMs > 0) it's sung the
// singer's own way: the line's notes and words, but not its performance. Each note comes in a little early or
// late, starts with its own scoop, sits a few cents sharp or flat, has the singer's own vibrato (the original's
// wobble is mostly taken out) and its own accent; and the voice has its own tone (chest, nose, dark or bright)
// and breath. Moving a note's timing bends its pitch, so that bend is taken out up front.
inline juce::AudioBuffer<float> sing (const juce::AudioBuffer<float>& in, double sr, const tune::Settings& s, const Voice& v)
{
    const int n = in.getNumSamples();
    const int hop = std::max (64, (int) (0.005 * sr));
    const double frameSec = (double) hop / sr;
    std::vector<float> mono ((size_t) n);
    for (int i = 0; i < n; ++i) mono[(size_t) i] = 0.5f * (in.getSample (0, i) + in.getSample (std::min (1, in.getNumChannels() - 1), i));
    const bool singer = v.wanderMs > 0.0f;
    juce::Random rng ((juce::int64) (v.cents * 1000.0f + v.steps * 77 + v.delayMs * 13 + v.semis * 31 + v.formant * 991 + v.pan * 557));
    std::vector<double> pitch, tgt;
    if (v.steps != 0 || singer) { pitch = tune::track (mono, sr, hop); tgt = tune::targets (pitch, s); }
    const int F = std::max (1, (int) pitch.size());

    // a harmony: the note `steps` notes of the scale away from each
    std::vector<float> shift ((size_t) F, 0.0f);
    if (v.steps != 0)
    {
        float c = 0.0f;
        for (int f = 0; f < (int) pitch.size(); ++f)
        {
            if (tgt[(size_t) f] > 0.0)
            {
                const float want = (float) (stepInScale ((int) std::round (tgt[(size_t) f]), v.steps, s) - std::round (tgt[(size_t) f]));
                c = (f == 0 || tgt[(size_t) f - 1] <= 0.0) ? want : c + (want - c) * 0.35f; // (a quick glide between harmony notes)
            }
            shift[(size_t) f] = c; // (between notes it keeps the last one: a consonant keeps its vowel's shift)
        }
    }

    // the singer's own performance: semitones on top of the line, how late (ms), how loud (gain), frame by frame
    std::vector<float> own ((size_t) F, 0.0f), late ((size_t) F, v.delayMs), level ((size_t) F, 1.0f);
    if (singer && ! pitch.empty())
    {
        const float loose = v.wobble;                                         // (kids loose, shouters steady)
        const float vibRate = 4.4f + rng.nextFloat() * 2.2f;                  // its own vibrato
        const float vibDepth = (14.0f + rng.nextFloat() * 30.0f) * loose;     // (cents)
        const float vibWait = 0.12f + rng.nextFloat() * 0.25f;                // (how long before it starts)
        const float keep = 0.15f + rng.nextFloat() * 0.25f;                   // (how much of the original's wobble stays)
        const float scoopy = (8.0f + rng.nextFloat() * 45.0f) * loose;        // (how much it slides into notes)
        float noteLate = v.delayMs, noteScoop = 0.0f, noteSharp = 0.0f, noteGain = 1.0f, vibPh = 0.0f;
        double age = 0.0;
        float corr = 0.0f, curLate = v.delayMs, curGain = 1.0f;
        for (int f = 0; f < F; ++f)
        {
            const bool voiced = tgt[(size_t) f] > 0.0 && pitch[(size_t) f] > 0.0;
            const bool start = tgt[(size_t) f] > 0.0 && (f == 0 || tgt[(size_t) f - 1] <= 0.0 || std::round (tgt[(size_t) f]) != std::round (tgt[(size_t) f - 1]));
            if (start)
            {
                const float r = (rng.nextFloat() + rng.nextFloat() + rng.nextFloat()) / 1.5f - 1.0f; // (-1..1, mostly near 0)
                noteLate = std::max (0.0f, v.delayMs + 1.8f * v.wanderMs * r);
                noteScoop = rng.nextFloat() < 0.65f ? scoopy * (0.4f + rng.nextFloat()) : 0.0f;
                noteSharp = (rng.nextFloat() - 0.5f) * 16.0f * loose;
                noteGain = juce::Decibels::decibelsToGain ((rng.nextFloat() - 0.5f) * 4.0f * loose);
                vibPh = rng.nextFloat() * 6.283f;
                age = 0.0;
            }
            if (voiced)
            {
                const float want = (float) ((tgt[(size_t) f] - pitch[(size_t) f]) * (1.0 - keep)); // (the original's wobble, mostly out)
                corr += (want - corr) * 0.5f;
                const float vib = vibDepth * (float) juce::jlimit (0.0, 1.0, (age - vibWait) / 0.3) * std::sin (6.283f * vibRate * (float) age + vibPh);
                const float scoop = -noteScoop * (float) std::exp (-age / 0.08);
                own[(size_t) f] = corr + (vib + scoop + noteSharp) * 0.01f;
            }
            else own[(size_t) f] = f > 0 ? own[(size_t) f - 1] * 0.97f : 0.0f; // (a consonant keeps the vowel's shift)
            // timing: moves quickly where it isn't singing, slowly in a note (its pitch bend is taken out below)
            const float step = voiced ? 0.35f : 2.0f;
            curLate += juce::jlimit (-step, step, noteLate - curLate);
            late[(size_t) f] = curLate;
            curGain += (noteGain - curGain) * 0.08f;
            level[(size_t) f] = curGain;
            age += frameSec;
        }
    }

    signalsmith::stretch::SignalsmithStretch<float> st;
    st.presetDefault (2, (float) sr);
    st.setFormantFactor (v.formant * (singer ? 0.96f + rng.nextFloat() * 0.08f : 1.0f), true); // (a singer: a voice of its own)
    const int lat = st.inputLatency() + st.outputLatency();
    const int total = n + lat;
    juce::AudioBuffer<float> src (2, total), dst (2, total);
    src.clear();
    for (int ch = 0; ch < 2; ++ch) src.copyFrom (ch, 0, in, std::min (ch, in.getNumChannels() - 1), 0, n);
    float drift = 0.0f;
    for (int pos = 0; pos < total; pos += hop)
    {
        const int len = std::min (hop, total - pos);
        const int frame = juce::jlimit (0, F - 1, (pos - st.inputLatency()) / hop);
        drift = juce::jlimit (-25.0f, 25.0f, drift + (rng.nextFloat() - 0.5f) * 0.6f - drift * 0.02f); // (a singer is never perfectly steady)
        float fix = 0.0f;
        if (singer && frame + 1 < F)
        {
            const double slope = (late[(size_t) frame + 1] - late[(size_t) frame]) * 0.001 / frameSec; // (how fast it's falling behind)
            fix = (float) (-12.0 * std::log2 (std::max (0.5, 1.0 - slope)));
        }
        const float semis = shift[(size_t) frame] + own[(size_t) frame] + v.semis + (v.cents + drift * (singer ? 0.3f : 1.0f)) * 0.01f + fix;
        st.setTransposeSemitones (semis, (float) (8000.0 / sr));
        const float* ins[2] = { src.getReadPointer (0, pos), src.getReadPointer (1, pos) };
        float* outs[2] = { dst.getWritePointer (0, pos), dst.getWritePointer (1, pos) };
        st.process (ins, len, outs, len);
    }

    std::vector<float> mixed ((size_t) total);
    for (int i = 0; i < total; ++i) mixed[(size_t) i] = 0.5f * (dst.getSample (0, i) + dst.getSample (1, i));
    if (singer && v.tone)
    {
        // its own tone: more chest or more nose, darker or brighter, and some voices without the crisp "s"
        juce::IIRFilter body, nose, air, top;
        body.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, 220.0 + rng.nextFloat() * 260.0, 0.9, juce::Decibels::decibelsToGain (rng.nextFloat() * 8.0f - 3.0f)));
        nose.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, 900.0 + rng.nextFloat() * 900.0, 1.4, juce::Decibels::decibelsToGain (rng.nextFloat() * 9.0f - 3.0f)));
        air.setCoefficients (juce::IIRCoefficients::makeHighShelf (sr, 4000.0, 0.7, juce::Decibels::decibelsToGain (rng.nextFloat() * 9.0f - 6.0f)));
        top.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, std::min (0.45 * sr, 5500.0 + rng.nextFloat() * 9000.0), 0.7));
        // its own breath: soft noise that follows the voice
        juce::IIRFilter hiss;
        hiss.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, 1800.0 + rng.nextFloat() * 1500.0, 0.7));
        const float breath = (0.04f + rng.nextFloat() * 0.12f) * (0.5f + 0.5f * v.wobble);
        float env = 0.0f;
        const float envK = (float) (1.0 - std::exp (-1.0 / (0.012 * sr)));
        juce::Random noise (rng.nextInt());
        for (auto& x : mixed)
        {
            env += (std::abs (x) - env) * envK;
            const float b = hiss.processSingleSampleRaw (noise.nextFloat() * 2.0f - 1.0f) * env * breath * 2.5f;
            x = top.processSingleSampleRaw (air.processSingleSampleRaw (nose.processSingleSampleRaw (body.processSingleSampleRaw (x)))) + b;
        }
    }
    // a shouted voice: pushed into a soft clip, with more bite around 2 kHz
    if (v.drive > 0.0f)
    {
        juce::IIRFilter bite;
        bite.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, 2200.0, 0.8, 1.9f));
        const float k = 1.0f + v.drive;
        for (auto& x : mixed) x = std::tanh (bite.processSingleSampleRaw (x) * k) / std::tanh (k);
    }

    // placed: late by its timing, panned, at its level
    juce::AudioBuffer<float> out (2, n);
    out.clear();
    const float g = juce::Decibels::decibelsToGain (v.gainDb);
    const float a = (juce::jlimit (-1.0f, 1.0f, v.pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    const float gl = std::cos (a) * 1.41421356f * g, gr = std::sin (a) * 1.41421356f * g;
    for (int i = 0; i < n; ++i)
    {
        const int f = juce::jlimit (0, F - 1, i / hop);
        const int f2 = std::min (F - 1, f + 1);
        const float fr = (float) (i - f * hop) / (float) hop;
        const double back = (late[(size_t) f] * (1.0f - fr) + late[(size_t) f2] * fr) * 0.001 * sr;
        const double at = lat + i - back;
        if (at < 0.0) continue;
        const int j = (int) at;
        if (j + 1 >= total) break;
        const float w = (float) (at - j);
        const float lv = level[(size_t) f] * (1.0f - fr) + level[(size_t) f2] * fr;
        const float m = (mixed[(size_t) j] * (1.0f - w) + mixed[(size_t) j + 1] * w) * lv;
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
        // doubles and harmonies: each one its own take, like the choir's singers (its own timing on every note,
        // vibrato, scoops, tone and breath), kept tight (a double sits right on the lead, about 10 ms either way)
        case Kind::Double:     return { { 0, -9.0f, 0.99f, 14.0f, -0.75f, -3.0f, 0.0f, 6.0f, 0.7f }, { 0, 8.0f, 1.01f, 20.0f, 0.75f, -3.0f, 0.0f, 6.0f, 0.7f } };
        case Kind::ThirdAbove: return { { 2, 0.0f, 1.0f, 10.0f, -0.35f, -4.0f, 0.0f, 6.0f, 0.7f }, { 2, 7.0f, 1.02f, 18.0f, 0.35f, -6.0f, 0.0f, 7.0f, 0.75f } };
        case Kind::FifthBelow: return { { -4, 0.0f, 1.0f, 10.0f, 0.35f, -4.0f, 0.0f, 6.0f, 0.7f }, { -4, -6.0f, 0.98f, 18.0f, -0.35f, -6.0f, 0.0f, 7.0f, 0.75f } };
        // gospel: many different singers on the line's own notes, spread wide, with a bright layer an octave up
        // and only a hint of the octave below
        case Kind::Choir:      return { { 0, -8.0f, 0.90f, 18.0f, -1.0f,  -8.0f,   0.0f, 14.0f, 0.8f },
                                        { 0,  7.0f, 0.95f, 34.0f,  0.95f, -8.0f,   0.0f, 16.0f, 0.8f },
                                        { 0, -3.0f, 0.99f, 52.0f, -0.6f,  -8.0f,   0.0f, 18.0f, 0.9f },
                                        { 0, 11.0f, 1.03f, 27.0f,  0.65f, -8.0f,   0.0f, 15.0f, 0.8f },
                                        { 0, -6.0f, 1.07f, 30.0f, -0.3f,  -9.0f,   0.0f, 16.0f, 0.8f },
                                        { 0,  4.0f, 1.12f, 44.0f,  0.3f,  -9.0f,   0.0f, 17.0f, 0.9f },
                                        { 0,  5.0f, 1.08f, 24.0f,  0.9f,  -9.0f,  12.0f, 15.0f, 0.9f },
                                        { 0, -9.0f, 1.14f, 40.0f, -0.9f,  -9.0f,  12.0f, 17.0f, 0.9f },
                                        { 0,  3.0f, 1.10f, 33.0f, -0.45f,-10.0f,  12.0f, 16.0f, 0.9f },
                                        { 0, -4.0f, 1.16f, 28.0f,  0.45f,-10.0f,  12.0f, 16.0f, 0.9f },
                                        { 0, -6.0f, 0.88f, 30.0f, -0.2f, -21.0f, -12.0f, 16.0f, 0.7f },
                                        { 0,  8.0f, 0.86f, 44.0f,  0.2f, -21.0f, -12.0f, 18.0f, 0.7f } };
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
                                        { 0, -8.0f, 0.88f, 32.0f, -0.35f,-15.0f, -12.0f, 24.0f, 0.5f, 3.0f },
                                        { 0,  6.0f, 0.85f, 42.0f,  0.4f, -15.0f, -12.0f, 26.0f, 0.5f, 3.0f },
                                        { 0, -4.0f, 0.90f, 26.0f, -0.7f, -16.0f, -12.0f, 22.0f, 0.5f, 3.5f } };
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

// a choir: the lows cleaned up and a lot more air and presence (a stack of voices goes dull and muddy), and
// louder than the vocal it came from (`part`, which is out's a..b), like a choir is
inline void finishChoir (juce::AudioBuffer<float>& out, const juce::AudioBuffer<float>& part, int a, int b, double sr, bool shout, bool aiVoices = false)
{
    const int n = out.getNumSamples();
    for (int ch = 0; ch < 2; ++ch)
    {
        juce::IIRFilter lo, pres, air;
        // (AI-sung voices come back bright already, and thinner: warmth back, presence down, a gentler lift on top)
        lo.setCoefficients (aiVoices ? juce::IIRCoefficients::makeLowShelf (sr, 300.0, 0.7, juce::Decibels::decibelsToGain (6.0f))
                                     : juce::IIRCoefficients::makeHighPass (sr, 110.0, 0.7));
        pres.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, 2600.0, 0.9, juce::Decibels::decibelsToGain (aiVoices ? -3.0f : 2.5f)));
        air.setCoefficients (juce::IIRCoefficients::makeHighShelf (sr, aiVoices ? 6000.0 : 3800.0, 0.7, juce::Decibels::decibelsToGain (shout ? 4.0f : aiVoices ? 3.0f : 8.0f)));
        float* d = out.getWritePointer (ch);
        for (int i = 0; i < n; ++i) d[i] = air.processSingleSampleRaw (pres.processSingleSampleRaw (lo.processSingleSampleRaw (d[i])));
    }
    double ei = 0, eo = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = a; i < b; ++i) { ei += juce::square ((double) part.getSample (std::min (ch, part.getNumChannels() - 1), i - a)); eo += juce::square ((double) out.getSample (ch, i)); }
    if (eo > 1.0e-9) out.applyGain ((float) std::min (8.0, 2.0 * std::sqrt (ei / eo))); // (about 6 dB louder)
    // its peaks held under full scale gently (a soft knee), so it can be loud without clipping
    for (int ch = 0; ch < 2; ++ch)
    {
        float* d = out.getWritePointer (ch);
        for (int i = 0; i < n; ++i) { const float x = d[i], ax = std::abs (x); if (ax > 0.6f) d[i] = std::copysign (0.6f + 0.37f * std::tanh ((ax - 0.6f) / 0.37f), x); }
    }
}

// where the vocal sings (a little before to a little after), or b <= a when it's silent
inline void singingSpan (const juce::AudioBuffer<float>& in, double sr, int& a, int& b)
{
    const int n = in.getNumSamples();
    a = n; b = 0;
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
    {
        const float* d = in.getReadPointer (ch);
        for (int i = 0; i < n; ++i) if (std::abs (d[i]) > 1.0e-4f) { a = std::min (a, i); b = std::max (b, i); }
    }
    if (b <= a) return;
    a = std::max (0, a - (int) (0.05 * sr));
    b = std::min (n, b + (int) (0.3 * sr));
}

// a choir of real, different voices: `takes` are the vocal re-sung by AI in other voices (each the same length
// and timing as the vocal). Each take becomes two singers (its own timing, vibrato and tone, spread across the
// stereo), so six voices make a choir of twelve.
inline juce::AudioBuffer<float> fromTakes (const juce::AudioBuffer<float>& vocal, const std::vector<juce::AudioBuffer<float>>& takes,
                                           double sr, const tune::Settings& s)
{
    const int n = vocal.getNumSamples();
    juce::AudioBuffer<float> out (2, n);
    out.clear();
    int a, b;
    singingSpan (vocal, sr, a, b);
    if (b <= a || takes.empty()) return out;
    juce::AudioBuffer<float> part (2, b - a);
    for (int ch = 0; ch < 2; ++ch) part.copyFrom (ch, 0, vocal, std::min (ch, vocal.getNumChannels() - 1), a, b - a);
    for (int t = 0; t < (int) takes.size(); ++t)
    {
        const auto& tk = takes[(size_t) t];
        juce::AudioBuffer<float> tp (2, b - a);
        tp.clear();
        const int len = std::min (b - a, tk.getNumSamples() - a);
        for (int ch = 0; ch < 2 && len > 0; ++ch) tp.copyFrom (ch, 0, tk, std::min (ch, tk.getNumChannels() - 1), a, len);
        for (int k = 0; k < 2; ++k)
        {
            const int idx = t * 2 + k;
            // spread wide: the two singers of a voice on opposite sides, each voice at its own distance out
            const float side = 0.45f + 0.55f * (float) ((t * 3) % (int) takes.size()) / (float) std::max (1, (int) takes.size() - 1);
            Voice v { 0, (k == 0 ? -1.0f : 1.0f) * (3.0f + (float) t * 1.7f), k == 0 ? 1.0f : 1.03f, 18.0f + (float) ((idx * 7) % 30),
                      ((k + t) % 2 == 0 ? -1.0f : 1.0f) * side, -6.0f, 0.0f, 15.0f, 0.75f };
            const auto one = sing (tp, sr, s, v);
            for (int ch = 0; ch < 2; ++ch) out.addFrom (ch, a, one, ch, 0, b - a);
        }
    }
    finishChoir (out, part, a, b, sr, false, true);
    return out;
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
    if (isChoir (k)) finishChoir (out, part, a, b, sr, k == Kind::ShoutChoir);
    return out;
}
} // namespace lp::song::stack
