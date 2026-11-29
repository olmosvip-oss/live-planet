#pragma once
#include "Song.h"

// A written song saved as JSON (song.json in its folder), so it can be opened again later:
// when your Ableton project is reopened, the plugin finds its song and you can keep editing it.
namespace lp::song::file
{

inline juce::var floats (const float* v, size_t n) { juce::Array<juce::var> a; for (size_t i = 0; i < n; ++i) a.add (v[i]); return a; }
inline void readFloats (const juce::var& v, float* out, size_t n)
{
    if (auto* a = v.getArray()) for (size_t i = 0; i < n && i < (size_t) a->size(); ++i) out[i] = (float) (*a)[(int) i];
}
template <class C> juce::var ints (const C& c) { juce::Array<juce::var> a; for (int x : c) a.add (x); return a; }
inline std::vector<int> readInts (const juce::var& v) { std::vector<int> r; if (auto* a = v.getArray()) for (auto& x : *a) r.push_back ((int) x); return r; }
inline juce::var strings (const juce::StringArray& s) { juce::Array<juce::var> a; for (auto& x : s) a.add (x); return a; }
inline juce::StringArray readStrings (const juce::var& v) { juce::StringArray r; if (auto* a = v.getArray()) for (auto& x : *a) r.add (x.toString()); return r; }

inline juce::var toneToVar (const Tone& t)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("valid", t.valid); o->setProperty ("bands", floats (t.bandsDb.data(), 10));
    o->setProperty ("rolloff", t.rolloffHz); o->setProperty ("air", t.airDb); o->setProperty ("rms", t.rmsDb); o->setProperty ("crest", t.crestDb);
    return o;
}
inline Tone toneFromVar (const juce::var& v)
{
    Tone t;
    t.valid = v["valid"]; readFloats (v["bands"], t.bandsDb.data(), 10);
    t.rolloffHz = v.getProperty ("rolloff", t.rolloffHz); t.airDb = v.getProperty ("air", t.airDb);
    t.rmsDb = v.getProperty ("rms", t.rmsDb); t.crestDb = v.getProperty ("crest", t.crestDb);
    return t;
}

inline juce::var partToVar (const Part& p)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", juce::String (p.name)); o->setProperty ("kind", (int) p.kind); o->setProperty ("sound", (int) p.sound);
    o->setProperty ("gainDb", p.gainDb); o->setProperty ("variant", p.variant);
    juce::Array<juce::var> notes;
    for (auto& n : p.notes)
        notes.add (n.slice >= 0 ? juce::Array<juce::var> { n.beat, n.length, n.pitch, n.velocity, n.glide ? 1 : 0, n.slice }
                 : n.glide ? juce::Array<juce::var> { n.beat, n.length, n.pitch, n.velocity, 1 } : juce::Array<juce::var> { n.beat, n.length, n.pitch, n.velocity });
    o->setProperty ("notes", notes);
    o->setProperty ("samplePath", p.samplePath); o->setProperty ("loopBars", p.loopBars); o->setProperty ("loopStartBars", ints (p.loopStartBars));
    o->setProperty ("source", p.source); o->setProperty ("remix", p.remix); o->setProperty ("candidates", strings (p.candidates));
    o->setProperty ("candidate", p.candidate); o->setProperty ("pitchSemis", p.pitchSemis); o->setProperty ("reversed", p.reversed);
    o->setProperty ("autoTune", p.autoTune);
    if (p.locked) o->setProperty ("locked", true);
    { std::vector<int> ct; for (int x : p.candidateTunes) ct.push_back (x); o->setProperty ("candidateTunes", ints (ct)); }
    o->setProperty ("barSrc", ints (p.barSrc));
    juce::Array<juce::var> bf;
    for (auto& [bar, open] : p.barFilter) bf.add (juce::Array<juce::var> { bar, open });
    o->setProperty ("barFilter", bf);
    o->setProperty ("chop", ints (p.chopBars)); o->setProperty ("stutter", ints (p.stutterBars));
    o->setProperty ("gap", ints (p.gapBars)); o->setProperty ("swell", ints (p.swellBars));
    {
        juce::Array<juce::var> sp;
        for (auto [a, b] : p.silent.m) { sp.add (a); sp.add (b); }
        o->setProperty ("silentTicks", sp);
        o->setProperty ("ticksPerBar", lp::song::kTicksPerBar);
    }
    o->setProperty ("splitTicks", ints (p.splitTicks));
    if (! p.moved.empty())
    {
        juce::Array<juce::var> mv;
        for (auto& c : p.moved)
        {
            juce::Array<juce::var> mask;
            for (auto [a, b] : c.mask) { mask.add (a); mask.add (b); }
            mv.add (juce::Array<juce::var> { c.dst0, c.dst1, c.src0, mask });
        }
        o->setProperty ("moved", mv);
    }
    {
        juce::Array<juce::var> bf;
        for (auto [to, from] : p.barFrom) { bf.add (to); bf.add (from); }
        o->setProperty ("barFrom", bf);
        juce::Array<juce::var> ss;
        for (auto [slot, semis] : p.slotShift) { ss.add (slot); ss.add (semis); }
        o->setProperty ("slotShift", ss);
    }
    o->setProperty ("colour", (juce::int64) p.colour);
    o->setProperty ("group", p.group);
    o->setProperty ("resound", p.resound);
    if (p.grains.isNotEmpty()) o->setProperty ("grains", p.grains);
    o->setProperty ("midi", p.midi);
    o->setProperty ("flipSeed", (int) p.flipSeed); o->setProperty ("flipAmount", p.flipAmount);
    juce::Array<juce::var> fx;
    for (auto& h : p.fxHits) fx.add (juce::Array<juce::var> { h.path, h.beat, h.peakOnBeat, h.gainDb });
    o->setProperty ("fxHits", fx);
    o->setProperty ("mixDb", p.mixDb); o->setProperty ("regionStart", p.regionStart); o->setProperty ("regionBars", p.regionBars);
    o->setProperty ("grainAmount", p.grainAmount); o->setProperty ("grainSizeMs", p.grainSizeMs); o->setProperty ("grainChaos", p.grainChaos);
    o->setProperty ("grainPosition", p.grainPosition); o->setProperty ("grainRate", p.grainRate); o->setProperty ("pan", p.pan);
    if (! p.voiceFx.empty())
    {
        juce::Array<juce::var> vf;
        for (auto& [note, f] : p.voiceFx)
            vf.add (juce::Array<juce::var> { note, f.gainDb, f.pan, f.tone, f.space, f.echo, f.warmth, f.nostalgia, f.chorus });
        o->setProperty ("voiceFx", vf);
    }
    if (p.vocal.on || p.vocal.analysis.isNotEmpty())
    {
        const auto& c = p.vocal;
        auto* vc = new juce::DynamicObject();
        vc->setProperty ("on", c.on);
        vc->setProperty ("mods", juce::Array<juce::var> { c.eqOn, c.compOn, c.satOn, c.deessOn, c.airOn, c.delayOn, c.verbOn });
        vc->setProperty ("vals", juce::Array<juce::var> { c.lowCutHz, c.mudDb, c.presenceDb, c.airDb, c.compAmount, c.drive, c.deess,
                                                          c.width, c.delayMix, c.delayNote, c.verbSize, c.verbMix,
                                                          c.compSpeed, c.satTone, c.satMix, c.deessHz, c.focusHz, c.delayFeedback,
                                                          c.delayTone, c.delayDuck, c.delayPingPong, c.verbPredelayMs, c.verbTone, c.verbDuck,
                                                          c.mudHz, c.presenceHz, c.airHz });
        vc->setProperty ("limit", juce::Array<juce::var> { c.limitOn, c.limitGainDb, c.limitCeilingDb, c.limitReleaseMs });
        vc->setProperty ("analysis", c.analysis);
        o->setProperty ("vocal", vc);
    }
    if (p.tune.source.isNotEmpty())
    {
        const auto& t = p.tune;
        o->setProperty ("tune", juce::Array<juce::var> { t.source, t.key, t.scale, t.speed, t.humanize, t.amount, t.removed });
    }
    if (! p.chops.empty())
    {
        juce::Array<juce::var> ch;
        for (auto& c : p.chops) ch.add (juce::Array<juce::var> { c.start, c.len, c.midi });
        o->setProperty ("chops", ch);
    }
    if (! p.kit.empty())
    {
        juce::Array<juce::var> kit;
        for (auto& [note, path] : p.kit) kit.add (juce::Array<juce::var> { note, path });
        o->setProperty ("kit", kit);
    }
    return o;
}

inline Part partFromVar (const juce::var& v)
{
    Part p;
    p.name = v["name"].toString().toStdString(); p.kind = (PartKind) (int) v["kind"]; p.sound = (lp::SoundId) (int) v["sound"];
    p.gainDb = v["gainDb"]; p.variant = v["variant"];
    if (auto* a = v["notes"].getArray())
        for (auto& n : *a) p.notes.push_back ({ (double) n[0], (double) n[1], (int) n[2], (float) n[3], n.size() > 4 && (int) n[4] != 0, n.size() > 5 ? (int) n[5] : -1 });
    if (auto* a = v["tune"].getArray(); a != nullptr && a->size() >= 7)
    {
        auto& t = p.tune;
        t.source = (*a)[0].toString(); t.key = (*a)[1]; t.scale = (*a)[2]; t.speed = (*a)[3]; t.humanize = (*a)[4]; t.amount = (*a)[5]; t.removed = (*a)[6];
    }
    if (auto* a = v["chops"].getArray())
        for (auto& c : *a) if (c.size() >= 3) p.chops.push_back ({ (double) c[0], (double) c[1], (double) c[2] });
    p.samplePath = v["samplePath"].toString(); p.loopBars = v["loopBars"]; p.loopStartBars = readInts (v["loopStartBars"]);
    p.source = v["source"].toString(); p.remix = v["remix"].toString(); p.candidates = readStrings (v["candidates"]);
    p.candidate = v["candidate"]; p.pitchSemis = v["pitchSemis"]; p.reversed = v["reversed"]; p.autoTune = v["autoTune"]; p.locked = (bool) v.getProperty ("locked", false);
    for (int x : readInts (v["candidateTunes"])) p.candidateTunes.add (x);
    p.barSrc = readInts (v["barSrc"]);
    if (auto* a = v["barFilter"].getArray()) for (auto& e : *a) p.barFilter[(int) e[0]] = (float) e[1];
    for (int x : readInts (v["chop"])) p.chopBars.insert (x);
    for (int x : readInts (v["stutter"])) p.stutterBars.insert (x);
    for (int x : readInts (v["gap"])) p.gapBars.insert (x);
    for (int x : readInts (v["swell"])) p.swellBars.insert (x);
    // (older songs kept whole bars)
    for (int x : readInts (v["silent"])) p.silent.add (x * lp::song::kTicksPerBar, (x + 1) * lp::song::kTicksPerBar);
    for (int x : readInts (v["splits"])) p.splitTicks.insert (x * lp::song::kTicksPerBar);
    // (ticks saved at another resolution, older songs at 64 a bar: converted to today's)
    const double tk = (double) lp::song::kTicksPerBar / (double) (int) v.getProperty ("ticksPerBar", 64);
    auto tick = [tk] (double x) { return (int) std::llround (x * tk); };
    {
        const auto sp = readInts (v["silentTicks"]);
        for (size_t i = 0; i + 1 < sp.size(); i += 2) p.silent.add (tick (sp[i]), tick (sp[i + 1]));
    }
    for (int x : readInts (v["splitTicks"])) p.splitTicks.insert (tick (x));
    if (auto* mv = v["moved"].getArray())
        for (auto& e : *mv)
        {
            lp::song::Part::MovedClip c;
            c.dst0 = (double) e[0] * tk; c.dst1 = (double) e[1] * tk; c.src0 = (double) e[2] * tk;
            if (auto* mask = e[3].getArray())
                for (int i = 0; i + 1 < mask->size(); i += 2) c.mask.push_back ({ (double) (*mask)[i] * tk, (double) (*mask)[i + 1] * tk });
            if (c.dst1 > c.dst0) p.moved.push_back (c);
        }
    {
        const auto bf = readInts (v["barFrom"]);
        for (size_t i = 0; i + 1 < bf.size(); i += 2) p.barFrom[bf[i]] = bf[i + 1];
        const auto ss = readInts (v["slotShift"]);
        for (size_t i = 0; i + 1 < ss.size(); i += 2) p.slotShift[ss[i]] = ss[i + 1];
    }
    p.colour = (juce::uint32) (juce::int64) v["colour"];
    p.group = v["group"].toString();
    p.resound = (bool) v["resound"];
    p.grains = v["grains"].toString();
    p.midi = (bool) v["midi"];
    p.flipSeed = (juce::uint32) (int) v["flipSeed"]; p.flipAmount = v.getProperty ("flipAmount", 2);
    if (auto* a = v["fxHits"].getArray()) for (auto& e : *a) p.fxHits.push_back ({ e[0].toString(), (double) e[1], (bool) e[2], (float) e[3] });
    p.mixDb = v["mixDb"]; p.regionStart = v["regionStart"]; p.regionBars = v["regionBars"];
    p.grainAmount = v["grainAmount"]; p.grainSizeMs = v.getProperty ("grainSizeMs", 120.0f); p.grainChaos = v["grainChaos"];
    p.grainPosition = v["grainPosition"]; p.grainRate = v.getProperty ("grainRate", 2); p.pan = v["pan"];
    if (auto* a = v["kit"].getArray()) for (auto& e : *a) p.kit[(int) e[0]] = e[1].toString();
    if (const auto vc = v["vocal"]; vc.isObject())
    {
        auto& c = p.vocal;
        c.on = vc["on"];
        if (auto* m = vc["mods"].getArray(); m != nullptr && m->size() == 7)
        {
            c.eqOn = (*m)[0]; c.compOn = (*m)[1]; c.satOn = (*m)[2]; c.deessOn = (*m)[3]; c.airOn = (*m)[4]; c.delayOn = (*m)[5]; c.verbOn = (*m)[6];
        }
        if (auto* a = vc["vals"].getArray(); a != nullptr && a->size() >= 12)
        {
            c.lowCutHz = (*a)[0]; c.mudDb = (*a)[1]; c.presenceDb = (*a)[2]; c.airDb = (*a)[3]; c.compAmount = (*a)[4]; c.drive = (*a)[5];
            c.deess = (*a)[6]; c.width = (*a)[7]; c.delayMix = (*a)[8]; c.delayNote = (*a)[9]; c.verbSize = (*a)[10]; c.verbMix = (*a)[11];
        }
        if (auto* a = vc["vals"].getArray(); a != nullptr && a->size() >= 24)
        {
            c.compSpeed = (*a)[12]; c.satTone = (*a)[13]; c.satMix = (*a)[14]; c.deessHz = (*a)[15]; c.focusHz = (*a)[16];
            c.delayFeedback = (*a)[17]; c.delayTone = (*a)[18]; c.delayDuck = (*a)[19]; c.delayPingPong = (*a)[20];
            c.verbPredelayMs = (*a)[21]; c.verbTone = (*a)[22]; c.verbDuck = (*a)[23];
        }
        if (auto* a = vc["vals"].getArray(); a != nullptr && a->size() >= 27)
        {
            c.mudHz = (*a)[24]; c.presenceHz = (*a)[25]; c.airHz = (*a)[26];
        }
        if (auto* l = vc["limit"].getArray(); l != nullptr && l->size() >= 4)
        {
            c.limitOn = (*l)[0]; c.limitGainDb = (*l)[1]; c.limitCeilingDb = (*l)[2]; c.limitReleaseMs = (*l)[3];
        }
        c.analysis = vc["analysis"].toString();
    }
    if (auto* a = v["voiceFx"].getArray())
        for (auto& e : *a)
        {
            VoiceFx f;
            f.gainDb = e[1]; f.pan = e[2]; f.tone = e[3]; f.space = e[4]; f.echo = e[5]; f.warmth = e[6]; f.nostalgia = e[7]; f.chorus = e[8];
            if (! f.isDefault()) p.voiceFx[(int) e[0]] = f;
        }
    return p;
}

inline juce::var songToVar (const Song& s)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("title", s.title); o->setProperty ("bpm", s.bpm); o->setProperty ("key", s.key); o->setProperty ("minor", s.minor);
    o->setProperty ("style", (int) s.style);
    juce::Array<juce::var> secs;
    for (auto& sec : s.sections) secs.add (juce::Array<juce::var> { juce::String (sec.name), sec.startBar, sec.bars, sec.energy });
    o->setProperty ("sections", secs);
    juce::Array<juce::var> parts;
    for (auto& p : s.parts) parts.add (partToVar (p));
    o->setProperty ("parts", parts);
    juce::Array<juce::var> drums;
    for (auto& [note, path] : s.drumSamples) drums.add (juce::Array<juce::var> { note, path });
    o->setProperty ("drumSamples", drums);
    o->setProperty ("refTone", toneToVar (s.refTone));
    o->setProperty ("matchEqDb", floats (s.matchEqDb.data(), 10)); o->setProperty ("matchGainDb", s.matchGainDb);
    o->setProperty ("playbackMakeupDb", s.playbackMakeupDb); o->setProperty ("mixShaped", s.mixShaped);
    auto* g = new juce::DynamicObject();
    g->setProperty ("valid", s.groove.valid); g->setProperty ("swing16", s.groove.swing16); g->setProperty ("swing8", s.groove.swing8);
    g->setProperty ("snareLate", s.groove.snareLate); g->setProperty ("kickLate", s.groove.kickLate);
    g->setProperty ("accent", floats (s.groove.accent.data(), 16)); g->setProperty ("humanizeMs", s.groove.humanizeMs);
    g->setProperty ("amount", s.groove.amount);
    o->setProperty ("groove", g);
    return o;
}

inline bool songFromVar (const juce::var& v, Song& s)
{
    if (! v.isObject() || v["parts"].getArray() == nullptr) return false;
    s = {};
    s.title = v["title"].toString(); s.bpm = v["bpm"]; s.key = v["key"]; s.minor = v["minor"]; s.style = (Style) (int) v["style"];
    if (auto* a = v["sections"].getArray()) for (auto& e : *a) s.sections.push_back ({ e[0].toString().toStdString(), (int) e[1], (int) e[2], (float) e[3] });
    for (auto& p : *v["parts"].getArray()) s.parts.push_back (partFromVar (p));
    if (auto* a = v["drumSamples"].getArray()) for (auto& e : *a) s.drumSamples[(int) e[0]] = e[1].toString();
    s.refTone = toneFromVar (v["refTone"]);
    readFloats (v["matchEqDb"], s.matchEqDb.data(), 10);
    s.matchGainDb = v["matchGainDb"]; s.playbackMakeupDb = v["playbackMakeupDb"]; s.mixShaped = v["mixShaped"];
    if (const auto g = v["groove"]; g.isObject())
    {
        s.groove.valid = g["valid"]; s.groove.swing16 = g["swing16"]; s.groove.swing8 = g["swing8"];
        s.groove.snareLate = g["snareLate"]; s.groove.kickLate = g["kickLate"];
        readFloats (g["accent"], s.groove.accent.data(), 16);
        s.groove.humanizeMs = g.getProperty ("humanizeMs", 4.0f); s.groove.amount = g.getProperty ("amount", 1.0f);
    }
    return s.bpm > 0 && ! s.sections.empty();
}

} // namespace lp::song::file
