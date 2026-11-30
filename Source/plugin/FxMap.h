#pragma once
// The effects' knobs, as plain numbers: what the Effects page shows and turns, and what a DAW automates.
// Every knob is 0..1 here (the page's knob position); the chain's real values (Hz, dB, ms) are worked out from it.
#include "StudioPlayer.h"
#include <cmath>

namespace lp::fx
{
// the chain's effects (each track's channel strip, and the master's), with their knobs in the page's order
struct ChainFx { const char* id; const char* name; std::vector<const char*> knobs; };
inline const std::vector<ChainFx>& chainFx()
{
    static const std::vector<ChainFx> v {
        { "eq",     "EQ",         { "Low Cut", "Mud", "Presence", "Air" } },
        { "comp",   "Compressor", { "Amount", "Speed" } },
        { "sat",    "Saturator",  { "Drive", "Tone", "Mix" } },
        { "deess",  "De-esser",   { "Amount", "Where" } },
        { "width",  "Width",      { "Width", "Focus" } },
        { "delay",  "Delay",      { "Mix", "Feedback", "Note", "Tone" } },
        { "reverb", "Reverb",     { "Mix", "Size", "Pre-delay", "Tone" } },
        { "limit",  "Limiter",    { "Gain", "Ceiling", "Release" } },
    };
    return v;
}
// a track's own effects (one knob each)
struct MixFx { const char* id; const char* name; };
inline const std::vector<MixFx>& mixFx()
{
    static const std::vector<MixFx> v { { "warmth", "Warmth" }, { "tape", "Tape" }, { "chorus", "Chorus" },
                                        { "filter", "Filter" }, { "room", "Room" }, { "echo", "Echo" } };
    return v;
}

inline std::atomic<float>* mixValue (StudioPlayer::Mix& m, const juce::String& id)
{
    if (id == "warmth") return &m.warmth;
    if (id == "tape") return &m.nostalgia;
    if (id == "chorus") return &m.chorus;
    if (id == "filter") return &m.tone;
    if (id == "room") return &m.space;
    if (id == "echo") return &m.echo;
    return nullptr;
}
// a track effect's knob, 0..1 (the filter is -1..1 inside: darker .. thinner)
inline float mixGet (StudioPlayer::Mix& m, const juce::String& id)
{
    if (id == "filter") return m.tone.load() * 0.5f + 0.5f;
    if (auto* v = mixValue (m, id)) return v->load();
    return 0.0f;
}
inline void mixSet (StudioPlayer::Mix& m, const juce::String& id, float v01)
{
    v01 = juce::jlimit (0.0f, 1.0f, v01);
    if (id == "filter") { m.tone = v01 * 2.0f - 1.0f; return; }
    if (auto* v = mixValue (m, id)) v->store (v01);
}

// a chain knob, 0..1
inline float chainGet (const lp::song::VocalChain& c, const juce::String& id, int k)
{
    auto n = [] (float v, float a, float b) { return juce::jlimit (0.0f, 1.0f, (v - a) / (b - a)); };
    if (id == "eq") return k == 0 ? n (c.lowCutHz, 20.0f, 400.0f) : k == 1 ? n (c.mudDb, -12.0f, 0.0f) : k == 2 ? n (c.presenceDb, -6.0f, 8.0f) : n (c.airDb, -6.0f, 8.0f);
    if (id == "comp") return k == 0 ? c.compAmount : c.compSpeed;
    if (id == "sat") return k == 0 ? c.drive : k == 1 ? n (c.satTone, -1.0f, 1.0f) : c.satMix;
    if (id == "deess") return k == 0 ? c.deess : n (c.deessHz, 4000.0f, 10000.0f);
    if (id == "width") return k == 0 ? c.width : n (c.focusHz, 80.0f, 600.0f);
    if (id == "delay") return k == 0 ? c.delayMix : k == 1 ? n (c.delayFeedback, 0.0f, 0.9f) : k == 2 ? (float) c.delayNote / 2.0f : n (c.delayTone, -1.0f, 1.0f);
    if (id == "reverb") return k == 0 ? c.verbMix : k == 1 ? c.verbSize : k == 2 ? n (c.verbPredelayMs, 0.0f, 120.0f) : n (c.verbTone, -1.0f, 1.0f);
    if (id == "limit") return k == 0 ? n (c.limitGainDb, 0.0f, 18.0f) : k == 1 ? n (c.limitCeilingDb, -6.0f, 0.0f) : n (std::log (c.limitReleaseMs), std::log (10.0f), std::log (800.0f));
    return 0.0f;
}
inline void chainSet (lp::song::VocalChain& c, const juce::String& id, int k, float v)
{
    v = juce::jlimit (0.0f, 1.0f, v);
    auto d = [v] (float a, float b) { return a + (b - a) * v; };
    if (id == "eq") { if (k == 0) c.lowCutHz = d (20.0f, 400.0f); else if (k == 1) c.mudDb = d (-12.0f, 0.0f); else if (k == 2) c.presenceDb = d (-6.0f, 8.0f); else c.airDb = d (-6.0f, 8.0f); }
    else if (id == "comp") { if (k == 0) c.compAmount = v; else c.compSpeed = v; }
    else if (id == "sat") { if (k == 0) c.drive = v; else if (k == 1) c.satTone = d (-1.0f, 1.0f); else c.satMix = v; }
    else if (id == "deess") { if (k == 0) c.deess = v; else c.deessHz = d (4000.0f, 10000.0f); }
    else if (id == "width") { if (k == 0) c.width = v; else c.focusHz = d (80.0f, 600.0f); }
    else if (id == "delay") { if (k == 0) c.delayMix = v; else if (k == 1) c.delayFeedback = d (0.0f, 0.9f); else if (k == 2) c.delayNote = juce::roundToInt (v * 2.0f); else c.delayTone = d (-1.0f, 1.0f); }
    else if (id == "reverb") { if (k == 0) c.verbMix = v; else if (k == 1) c.verbSize = v; else if (k == 2) c.verbPredelayMs = d (0.0f, 120.0f); else c.verbTone = d (-1.0f, 1.0f); }
    else if (id == "limit") { if (k == 0) c.limitGainDb = d (0.0f, 18.0f); else if (k == 1) c.limitCeilingDb = d (-6.0f, 0.0f); else c.limitReleaseMs = std::exp (d (std::log (10.0f), std::log (800.0f))); }
}
} // namespace lp::fx
