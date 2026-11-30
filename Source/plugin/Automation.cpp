#include "PluginProcessor.h"
#include "Automation.h"
#include "FxMap.h"

namespace lp::automation
{
namespace
{
constexpr int numTracks = StudioPlayer::maxTracks, master = StudioPlayer::maxTracks; // (16 tracks, then the master)

// ---- the Grains page
enum GrainField { gRate = 0, gLength, gPosition, gSpace, gChaos, gTune, gLowCut, gHighCut, gRes, gDrive, gFilterMix, gOutput,
                  gStart, gEnd, gMode, gShape, gClock, gReverse, gSync, gChoke, gLowCutOn, gHighCutOn, numGrainFields };

struct FloatDef { const char* id; const char* name; float lo, hi, mid; const char* unit; };
const FloatDef grainFloats[] = {
    { "g_rate", "Grains Rate", 0.0f, 1.0f, -1.0f, "" },         { "g_length", "Grains Length", 10.0f, 1000.0f, 180.0f, "ms" },
    { "g_position", "Grains Position", 0.0f, 1.0f, -1.0f, "" }, { "g_space", "Grains Space", 0.0f, 1.0f, -1.0f, "" },
    { "g_chaos", "Grains Chaos", 0.0f, 1.0f, -1.0f, "" },       { "g_tune", "Grains Tune", -24.0f, 24.0f, -1.0f, "st" },
    { "g_lowcut", "Grains Low Cut", 20.0f, 2000.0f, 200.0f, "Hz" }, { "g_highcut", "Grains High Cut", 400.0f, 20000.0f, 4000.0f, "Hz" },
    { "g_res", "Grains Resonance", 0.0f, 1.0f, -1.0f, "" },     { "g_drive", "Grains Drive", 0.0f, 1.0f, -1.0f, "" },
    { "g_filtermix", "Grains Filter Mix", 0.0f, 1.0f, -1.0f, "" }, { "g_output", "Grains Output", -30.0f, 6.0f, -1.0f, "dB" },
    { "g_start", "Grains Start", 0.0f, 1.0f, -1.0f, "" },       { "g_end", "Grains End", 0.0f, 1.0f, -1.0f, "" },
};

float grainGet (const lp::grains::Settings& s, int f)
{
    switch (f)
    {
        case gRate: case gLength: case gPosition: case gSpace: case gChaos: case gTune: return s.knob[(size_t) f];
        case gLowCut: return s.hpHz;       case gHighCut: return s.lpHz;   case gRes: return s.hpRes;
        case gDrive: return s.drive;       case gFilterMix: return s.filterMix; case gOutput: return s.outputDb;
        case gStart: return s.trimStart;   case gEnd: return s.trimEnd;    case gMode: return (float) s.mode;
        case gShape: return (float) s.env; case gClock: return (float) s.clock;
        case gReverse: return s.reverse ? 1.0f : 0.0f; case gSync: return s.sync ? 1.0f : 0.0f; case gChoke: return s.choke ? 1.0f : 0.0f;
        case gLowCutOn: return s.hpOn ? 1.0f : 0.0f;   case gHighCutOn: return s.lpOn ? 1.0f : 0.0f;
        default: return 0.0f;
    }
}

void grainSet (lp::grains::Settings& s, int f, float v)
{
    const int i = juce::roundToInt (v);
    switch (f)
    {
        case gRate: case gLength: case gPosition: case gSpace: case gChaos: case gTune:
            // the knob itself; the chops that follow it (linked) too, and the ones with their own value keep it
            s.knob[(size_t) f] = v;
            if (s.link[(size_t) f]) for (auto& c : s.chop) c[(size_t) f] = v;
            break;
        case gLowCut: s.hpHz = v; break;   case gHighCut: s.lpHz = v; break;
        case gRes: s.hpRes = s.lpRes = v; break;
        case gDrive: s.drive = v; break;   case gFilterMix: s.filterMix = v; break; case gOutput: s.outputDb = v; break;
        case gStart: s.trimStart = juce::jmin (v, s.trimEnd - 0.01f); break;
        case gEnd: s.trimEnd = juce::jmax (v, s.trimStart + 0.01f); break;
        case gMode: s.mode = juce::jlimit (0, 2, i); break;
        case gShape: s.env = juce::jlimit (0, lp::grains::numEnvs - 1, i); break;
        case gClock: s.clock = juce::jlimit (0, lp::grains::numDivs() - 1, i); break;
        case gReverse: s.reverse = i != 0; break; case gSync: s.sync = i != 0; break; case gChoke: s.choke = i != 0; break;
        case gLowCutOn: s.hpOn = i != 0; break;   case gHighCutOn: s.lpOn = i != 0; break;
        default: break;
    }
}

std::unique_ptr<juce::AudioParameterFloat> floatParam (const juce::String& id, const juce::String& name, float lo, float hi,
                                                       float def, float mid, const juce::String& unit)
{
    juce::NormalisableRange<float> r (lo, hi);
    if (mid > lo) r.setSkewForCentre (mid);
    auto text = [unit, lo, hi] (float v, int)
    {
        if (unit.isEmpty()) return juce::String (juce::roundToInt ((v - lo) / (hi - lo) * 100.0f)) + " %";
        if (unit == "Hz") return v >= 1000.0f ? juce::String (v / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
        if (unit == "dB") return (v > 0.05f ? "+" : "") + juce::String (v, 1) + " dB";
        if (unit == "st") return (v > 0.005f ? "+" : "") + juce::String (v, 2) + " st";
        if (unit == "pan") return std::abs (v) < 0.01f ? juce::String ("centre") : (v < 0 ? "L " : "R ") + juce::String (juce::roundToInt (std::abs (v) * 100.0f));
        return juce::String (juce::roundToInt (v)) + " " + unit;
    };
    return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 2 }, name, r, juce::jlimit (lo, hi, def),
                                                        juce::AudioParameterFloatAttributes().withLabel (unit == "pan" ? juce::String() : unit)
                                                            .withStringFromValueFunction (text));
}

juce::String trackPrefix (int t) { return t == master ? "m_" : "t" + juce::String (t + 1) + "_"; }
juce::String trackName (int t) { return t == master ? "Master" : "Track " + juce::String (t + 1); }
} // namespace

void addParams (juce::AudioProcessorValueTreeState::ParameterLayout& l)
{
    // Grains, in its own folder (the DAW shows them grouped)
    {
        const lp::grains::Settings d;
        auto g = std::make_unique<juce::AudioProcessorParameterGroup> ("grains", "Grains", " | ");
        for (int f = 0; f < (int) std::size (grainFloats); ++f)
        {
            const auto& x = grainFloats[f];
            g->addChild (floatParam (x.id, x.name, x.lo, x.hi, grainGet (d, f), x.mid, x.unit));
        }
        juce::StringArray shapes, clocks;
        for (int e = 0; e < lp::grains::numEnvs; ++e) shapes.add (lp::grains::envName (e));
        for (int c = 0; c < lp::grains::numDivs(); ++c) clocks.add (lp::grains::divName (c));
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "g_mode", 2 }, "Grains Mode", juce::StringArray { "hold", "step", "keys" }, d.mode));
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "g_shape", 2 }, "Grains Shape", shapes, d.env));
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "g_clock", 2 }, "Grains Step Clock", clocks, d.clock));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "g_reverse", 2 }, "Grains Reverse", d.reverse));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "g_sync", 2 }, "Grains Sync", d.sync));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "g_choke", 2 }, "Grains Choke", d.choke));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "g_lowcuton", 2 }, "Grains Low Cut On", d.hpOn));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "g_highcuton", 2 }, "Grains High Cut On", d.lpOn));
        l.add (std::move (g));
    }
    // the master, then each track: volume, pan, its own effects and the chain's (each in its own folder)
    const lp::song::VocalChain dc;
    for (int t : { master, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 })
    {
        const auto pre = trackPrefix (t), nm = trackName (t);
        auto g = std::make_unique<juce::AudioProcessorParameterGroup> (pre + "fx", nm, " | ");
        g->addChild (floatParam (pre + "vol", nm + " Volume", -30.0f, 6.0f, 0.0f, -1.0f, "dB"));
        g->addChild (floatParam (pre + "pan", nm + " Pan", -1.0f, 1.0f, 0.0f, -1.0f, "pan"));
        if (t != master)
            for (auto& m : lp::fx::mixFx())
                g->addChild (floatParam (pre + m.id, nm + " " + m.name, 0.0f, 1.0f, juce::String (m.id) == "filter" ? 0.5f : 0.0f, -1.0f, ""));
        for (auto& c : lp::fx::chainFx())
            for (int k = 0; k < (int) c.knobs.size(); ++k)
                g->addChild (floatParam (pre + c.id + "_" + juce::String (k), nm + " " + c.name + " " + c.knobs[(size_t) k],
                                         0.0f, 1.0f, lp::fx::chainGet (dc, c.id, k), -1.0f, ""));
        l.add (std::move (g));
    }
}

Sync::Sync (LivePlanetProcessor& p) : proc (p)
{
    auto add = [this] (const juce::String& id, Kind kind, int track, int a, int b)
    {
        Slot s;
        s.p = proc.params.getParameter (id);
        jassert (s.p != nullptr);
        if (s.p == nullptr) return;
        s.kind = kind; s.track = track; s.a = a; s.b = b;
        s.audioNorm = s.p->getValue();
        if (kind != Kind::Chain) audioSlots.push_back ((int) slots.size());
        slots.push_back (s);
    };
    static const char* gIds[] = { "g_rate", "g_length", "g_position", "g_space", "g_chaos", "g_tune", "g_lowcut", "g_highcut", "g_res",
                                  "g_drive", "g_filtermix", "g_output", "g_start", "g_end", "g_mode", "g_shape", "g_clock", "g_reverse",
                                  "g_sync", "g_choke", "g_lowcuton", "g_highcuton" };
    for (int f = 0; f < numGrainFields; ++f) add (gIds[f], Kind::Grain, 0, f, 0);
    for (int t = 0; t <= master; ++t)
    {
        const auto pre = trackPrefix (t);
        add (pre + "vol", Kind::Vol, t, 0, 0);
        add (pre + "pan", Kind::Pan, t, 0, 0);
        if (t != master)
            for (int m = 0; m < (int) lp::fx::mixFx().size(); ++m) add (pre + lp::fx::mixFx()[(size_t) m].id, Kind::MixFx, t, m, 0);
        for (int c = 0; c < (int) lp::fx::chainFx().size(); ++c)
            for (int k = 0; k < (int) lp::fx::chainFx()[(size_t) c].knobs.size(); ++k)
                add (pre + lp::fx::chainFx()[(size_t) c].id + "_" + juce::String (k), Kind::Chain, t, c, k);
    }
    startTimerHz (30);
}

static StudioPlayer::Mix& mixOf (LivePlanetProcessor& p, int t) { return t == master ? p.masterMix : p.studio.mix[(size_t) t]; }

// what Loopwright has now (message thread)
float Sync::read (const Slot& s)
{
    switch (s.kind)
    {
        case Kind::Grain: return grainGet (proc.grainSettings, s.a);
        case Kind::Vol:   return mixOf (proc, s.track).gainDb.load();
        case Kind::Pan:   return mixOf (proc, s.track).pan.load();
        case Kind::MixFx: return lp::fx::mixGet (mixOf (proc, s.track), lp::fx::mixFx()[(size_t) s.a].id);
        case Kind::Chain: return lp::fx::chainGet (s.track == master ? proc.getMasterChain() : proc.chainHeard (s.track),
                                                   lp::fx::chainFx()[(size_t) s.a].id, s.b);
    }
    return 0.0f;
}

// the DAW moved it: into Loopwright (message thread)
void Sync::write (Slot& s, float v)
{
    switch (s.kind)
    {
        case Kind::Grain: grainSet (proc.grainSettings, s.a, v); grainsMoved = true; break;
        case Kind::Vol: case Kind::Pan: case Kind::MixFx: applyAudio (s, v); break; // (the audio thread did it too: the same value)
        case Kind::Chain:
        {
            const juce::String id = lp::fx::chainFx()[(size_t) s.a].id;
            if (s.track == master)
            {
                auto c = proc.getMasterChain();
                lp::fx::chainSet (c, id, s.b, v);
                proc.setMasterChain (c);
            }
            else
            {
                auto c = proc.chainHeard (s.track);
                lp::fx::chainSet (c, id, s.b, v);
                proc.chainLive (s.track, c);
                keepAt[(size_t) s.track] = juce::Time::getMillisecondCounterHiRes() + 700.0;
            }
            break;
        }
    }
}

void Sync::applyAudio (Slot& s, float v)
{
    switch (s.kind)
    {
        case Kind::Grain:
            proc.grainSynth.automate ([&] (lp::grains::Settings& st) { grainSet (st, s.a, v); });
            proc.armGrains.automate ([&] (lp::grains::Settings& st) { grainSet (st, s.a, v); });
            break;
        case Kind::Vol:   mixOf (proc, s.track).gainDb = v; break;
        case Kind::Pan:   mixOf (proc, s.track).pan = v; break;
        case Kind::MixFx: lp::fx::mixSet (mixOf (proc, s.track), lp::fx::mixFx()[(size_t) s.a].id, v); break;
        case Kind::Chain: break;
    }
}

void Sync::audioBlock()
{
    const bool quiet = settling.load();
    for (int i : audioSlots)
    {
        auto& s = slots[(size_t) i];
        const float norm = s.p->getValue();
        if (norm == s.audioNorm) continue;
        s.audioNorm = norm;
        if (! quiet) applyAudio (s, s.p->convertFrom0to1 (norm));
    }
}

void Sync::resync()
{
    settling = true;
    for (auto& s : slots) s.msgKnown = false;
}

void Sync::timerCallback()
{
    bool moved = false;
    const bool first = settling.load();
    for (auto& s : slots)
    {
        const float norm = s.p->getValue();
        const auto& r = s.p->getNormalisableRange();
        const float eps = (r.end - r.start) * 1.0e-4f;
        if (s.msgKnown && std::abs (norm - s.msgNorm) > 1.0e-6f)
        {
            // the DAW moved it
            write (s, s.p->convertFrom0to1 (norm));
            s.msgNorm = norm;
            s.msgModel = read (s);
            moved = true;
            continue;
        }
        const float model = read (s);
        if (! s.msgKnown || std::abs (model - s.msgModel) > eps)
        {
            // Loopwright moved it (or it's the first look): the DAW gets it (and records it, when it's writing automation)
            const float nn = r.convertTo0to1 (r.snapToLegalValue (juce::jlimit (r.start, r.end, model)));
            if (std::abs (nn - norm) > 1.0e-6f)
            {
                if (s.msgKnown) s.p->beginChangeGesture();
                s.p->setValueNotifyingHost (nn);
                if (s.msgKnown) s.p->endChangeGesture();
            }
            s.msgNorm = s.p->getValue();
            s.msgModel = model;
            s.msgKnown = true;
        }
    }
    if (grainsMoved) { proc.sendGrainSettings(); grainsMoved = false; }
    const double now = juce::Time::getMillisecondCounterHiRes();
    for (int t = 0; t < numTracks; ++t)
        if (keepAt[(size_t) t] > 0.0 && now >= keepAt[(size_t) t])
        {
            keepAt[(size_t) t] = 0.0;
            proc.chainKeep (t, proc.chainHeard (t));
        }
    if (moved) ++serial;
    if (first) settling = false;
}
} // namespace lp::automation
