#pragma once
#include "../song/Vocal.h"
#include "AppFolder.h"
#include "StudioPlayer.h"
#include "../song/OneNote.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <set>
#include <tuple>
#include "../song/Song.h"
#include "../song/SongFile.h"
#include "../song/Chords.h"
#include "../song/Transcribe.h"
#include "../song/Hook.h"
#include "../song/Arrange.h"
#include "../song/Slice.h"
#include "../song/Chops.h"
#include "../song/Tune.h"
#include "../song/Library.h"
#include "../engine/Limiter.h"

// Runs song mode in the background so the music (and your DAW) never stutters:
// listening to a reference song, then writing and rendering new songs.
class SongJob : private juce::Thread
{
public:
    enum class Stage { Idle, Listening, Writing, Rendering, Done, Failed };

    enum class EditOp { Swap, Reverse, PitchUp, PitchDown, Add, Region, Grains, Key, Like, Dislike, Notes, SwapDrum, Feel, AddHook, AddChops, FromTake, Arrange, Add808, SliceDrums, AddTuned, Remove, Undo, Section, Rewrite, VoiceFx, VocalChain, VocalAnalyze, Chops, Tune, Tempo, AddSung, Silence, Flip, CopyBars, Create, Resound, Duplicate, AddMidi, MoveClip }; // Add: the "track" is the LoopKind to add; Key: track = key + 12 * minor
    struct GrainSettings { float amount = 0, sizeMs = 120, chaos = 0, position = 0; int rate = 2; };

    struct TrackInfo
    {
        juce::String name, source, remix;
        juce::File stem;
        bool canReverse = false, canSwap = false;
        int pitch = 0;
        bool reversed = false;
        int candidates = 0, candidate = 0;
        bool sample = false; // from your library (the knobs' effects apply live)
        int group = 0;       // 1 chords, 2 melody, 3 bass, 4 drums
        float space = 0, echo = 0, warmth = 0, nostalgia = 0; // its own effects to start with
        // for the editor: the sample it plays and which part of it
        juce::String samplePath;
        int loopBars = 0, regionStart = 0, regionBars = 0;
        bool isLoop = false;
        GrainSettings grains;
        juce::String keyText; // e.g. "G# major to C minor, down 5 st"
        bool locked = false;  // kept when the rest is written again
        bool vocal = false;   // a vocal track (it has the Vocal chain)
        bool tunable = false; // a vocal with its untouched recording kept (it has Auto-tune)
        lp::song::Spans silent;   // the stretches you deleted or trimmed in the arrangement (ticks)
        std::set<int> splitTicks; // where you cut its clips (ticks)
        juce::uint32 colour = 0;  // the colour you picked for it (0: its place in the palette)
        juce::String folder;      // the group (folder) it's in (empty: none)
        bool midi = false;        // a MIDI track (its clips show its notes)
    };

    struct Status
    {
        Stage stage = Stage::Idle;
        float progress = 0.0f;
        juce::String message;
        bool haveReference = false;
        juce::String referenceName;
        lp::song::Profile profile;
        bool haveSong = false;
        lp::song::Song song;
        lp::song::Rendered files;
        juce::File abletonSet;
        // your sample library
        bool scanning = false;
        int listening = 0;        // unlabelled samples still to be listened to (tempo and key by ear)
        int librarySounds = 0, libraryLoops = 0;
        juce::String usedSamples; // what this song took from your library
        std::vector<TrackInfo> tracks;
        int version = 0;          // goes up whenever a track's audio file changes
        std::vector<int> kindCounts; // loops of each LoopKind that fit this song's tempo (for "add instrument")
        bool editing = false;
        juce::Array<juce::File> takes;  // the takes written together (empty = just this one)
        int take = -1;                  // which of them is open
        juce::String undoWhat;          // what "undo" takes back (empty: nothing to undo)
        juce::String notice;            // a short word for the Studio after an edit ("keys now plays on..."), and when
        juce::uint32 noticeAt = 0;
        int mixInsertAt = -1, mixInsertSerial = 0; // an undone delete: its mixer row comes back here
        int vocalSerial = 0;                   // goes up whenever a vocal chain changes (the studio plays it live)
        juce::File renamedFrom, renamedTo;     // the song's folder before and after its last rename (the same song: the mixer stays)
    };

    SongJob() : juce::Thread ("Live Planet song mode", 16 * 1024 * 1024) { startThread (juce::Thread::Priority::low); } // loads your sample library right away
    ~SongJob() override { signalThreadShouldExit(); notify(); stopThread (20000); }

    // open a song written earlier (its folder), e.g. when your Ableton project is reopened
    void openSong (const juce::File& folder)
    {
        {
            const juce::ScopedLock sl (lock);
            if (status.haveSong && currentFolder == folder) return; // already open
            pendingReference = folder;
            task = Task::Open;
        }
        notify();
    }

    // give the open song a new name: its folder and files are renamed too, and everything that points at them
    void renameSong (const juce::String& newTitle)
    {
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return;
            pendingTitle = newTitle;
            task = Task::Rename;
        }
        notify();
    }

    void setReference (const juce::File& file)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingReference = file;
            task = Task::Listen;
        }
        startIfNeeded();
    }

    void clearReference()
    {
        const juce::ScopedLock sl (lock);
        status.haveReference = false;
        status.referenceName = {};
        status.profile = {};
    }

    // looks through your sample folders (Splice and any you add) in the background
    void scanLibrary (const juce::Array<juce::File>& folders)
    {
        {
            const juce::ScopedLock sl (lock);
            scanFolders = folders;
            pendingScan = true;
            status.scanning = true;
        }
        startIfNeeded();
    }

    static juce::File libraryCache()
    {
        return lp::appFolder().getChildFile ("library-v6.json"); // v6: unlabelled samples listened to, and loops' tempo labels checked against their length
    }

    void makeSong (const lp::song::Options& o, const lp::song::RenderSettings& rs, const lp::Weather& sky, bool useLibrary, bool onlySamples = false)
    {
        {
            const juce::ScopedLock sl (lock);
            useSamples = useLibrary;
            samplesOnly = onlySamples;
            options = o;
            settings = rs;
            weather = sky;
            task = Task::Write;
        }
        startIfNeeded();
    }

    // move the whole song to another key: every melodic sample is re-tuned (drums aren't), played parts transposed
    void setSongKey (int key, bool minor)
    {
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty()) return;
            edits.push_back ({ key + (minor ? 12 : 0), EditOp::Key });
            status.editing = true;
        }
        startIfNeeded();
    }

    // your DAW's tempo changed: the song is recorded again at it (so what plays in the plugin, sped up or
    // slowed down, is what you drag: never sped up like a record, which would change its key)
    void setSongBpm (double bpm)
    {
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty()) return;
            pendingBpm = bpm;
            edits.erase (std::remove_if (edits.begin(), edits.end(), [] (const std::pair<int, EditOp>& e) { return e.second == EditOp::Tempo; }), edits.end());
            edits.push_back ({ 0, EditOp::Tempo });
            status.editing = true;
        }
        startIfNeeded();
    }
    double songBpmNow() const { const juce::ScopedLock sl (lock); return current.parts.empty() ? 0.0 : current.bpm; }

    // "create": a loop from your library that matches what you typed ("a vibrant colorful synth"), in the song's tempo,
    // following the song's chords (each chord: the sample moved there), over these sections. kind: a hint (or None)
    void createLayer (const juce::String& words, lp::song::LoopKind kind, int firstSection, int sections)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingFlip = { firstSection, sections, 0 };
            pendingWords = words;
            edits.push_back ({ (int) kind, EditOp::Create });
            status.editing = true;
        }
        startIfNeeded();
    }
    juce::String pendingWords;

    // "change its sound": the track's notes (read from its audio, if it's a loop) played on a one-shot from your
    // library that matches what you typed ("a vibrant synth"); in its place, or as a new track next to it
    void resound (int track, const juce::String& words, bool replace, int firstSection = -1, int sections = 0)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingResound[track] = { words, replace };
            pendingResoundRange[track] = { firstSection, sections };
            edits.push_back ({ track, EditOp::Resound });
            status.editing = true;
        }
        startIfNeeded();
    }
    std::map<int, std::pair<juce::String, bool>> pendingResound;
    std::map<int, std::pair<int, int>> pendingResoundRange; // (only these sections; -1: the whole song)

    // "flip a sample": a loop of this kind from your library, in the song's key and tempo, chopped into something new,
    // over these sections (amount 1 light .. 3 heavy)
    void flipLayer (lp::song::LoopKind kind, int firstSection, int sections, int amount)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingFlip = { firstSection, sections, amount };
            edits.push_back ({ (int) kind, EditOp::Flip });
            status.editing = true;
        }
        startIfNeeded();
    }

    // the arrangement: a clip dragged to another section (option: a copy; else it moves). The new place plays the
    // clip's bars (repeated if it's longer); a move leaves the old place silent
    void copyBars (int track, int srcStart, int srcBars, int dstStart, int dstBars, bool move)
    {
        if (srcBars <= 0 || dstBars <= 0) return;
        {
            const juce::ScopedLock sl (lock);
            pendingCopies.push_back ({ track, { srcStart, srcBars, dstStart, dstBars, move ? 1 : 0 } });
            edits.push_back ({ track, EditOp::CopyBars });
            status.editing = true;
        }
        startIfNeeded();
    }

    // moved clips lose the stretch a..b (where they land): deleted, trimmed, or covered by another
    static void cutMoved (lp::song::Part& part, double a, double b)
    {
        std::vector<lp::song::Part::MovedClip> out;
        for (auto& c : part.moved)
        {
            if (c.dst1 <= a || c.dst0 >= b) { out.push_back (c); continue; }
            if (c.dst0 < a) { auto l = c; l.dst1 = a; out.push_back (l); }
            if (c.dst1 > b) { auto r = c; r.src0 += b - c.dst0; r.dst0 = b; out.push_back (r); }
        }
        part.moved = std::move (out);
    }

    // a clip (src0..src1, in ticks) moved, or copied, to start at dst (in ticks, any fraction: off the grid)
    void moveClip (int track, int src0, int src1, double dst, bool copy)
    {
        if (src1 <= src0) return;
        {
            const juce::ScopedLock sl (lock);
            pendingMoves.push_back ({ track, { (double) src0, (double) src1, dst, copy ? 1.0 : 0.0 } });
            edits.push_back ({ track, EditOp::MoveClip });
            status.editing = true;
        }
        startIfNeeded();
    }

    // the arrangement: delete bars of a track (it goes silent there), or bring them back (on = false)
    // stretches (in ticks, kTicksPerBar a bar) of a track made silent (deleted, trimmed away) or brought back
    void silenceTicks (int track, std::vector<std::pair<int, int>> spans, bool on = true)
    {
        if (spans.empty()) return;
        {
            const juce::ScopedLock sl (lock);
            pendingSilence.push_back ({ track, { std::move (spans), on } });
            edits.push_back ({ track, EditOp::Silence });
            status.editing = true;
        }
        startIfNeeded();
    }

    // play only part of a track's sample (in the song's bars; bars 0 = all of it)
    void setRegion (int track, int startBar, int bars)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingRegion[track] = { startBar, bars };
            edits.push_back ({ track, EditOp::Region });
            status.editing = true;
        }
        startIfNeeded();
    }

    // how much of the groove the drums use (0 = straight, 1 = as heard, 1.5 = more): re-records the drums
    void setFeel (int track, float amount)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingFeel = amount;
            edits.erase (std::remove_if (edits.begin(), edits.end(), [] (const std::pair<int, EditOp>& e) { return e.second == EditOp::Feel; }), edits.end());
            edits.push_back ({ track, EditOp::Feel });
            status.editing = true;
        }
        startIfNeeded();
    }
    lp::song::Groove groove() const { const juce::ScopedLock sl (lock); return current.groove; }

    // your own drum pattern (drawn in the editor): replaces the track's hits, re-recorded in the background
    void setNotes (int track, std::vector<lp::song::Note> notes)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingNotes[track] = std::move (notes);
            // only the newest drawing matters: drop an older one still waiting
            edits.erase (std::remove_if (edits.begin(), edits.end(), [track] (const std::pair<int, EditOp>& e)
                                         { return e.first == track && e.second == EditOp::Notes; }), edits.end());
            edits.push_back ({ track, EditOp::Notes });
            status.editing = true;
        }
        startIfNeeded();
    }

    // the chop pads window: a vocal chops track's recording, its chops and its notes
    struct ChopView { bool valid = false; juce::String path, name; std::vector<lp::song::ChopSlice> chops; std::vector<lp::song::Note> notes; double bpm = 90.0; int version = 0; };
    ChopView chopView (int track) const
    {
        const juce::ScopedLock sl (lock);
        ChopView v;
        if (track < 0 || track >= (int) current.parts.size()) return v;
        const auto& p = current.parts[(size_t) track];
        if (p.samplePath.isEmpty() || p.kind != lp::song::PartKind::Melody) return v;
        v.valid = true; v.path = p.samplePath; v.name = juce::String (p.name); v.chops = p.chops; v.notes = p.notes;
        v.bpm = current.bpm; v.version = status.version;
        return v;
    }
    // the Auto-tune window: a tuned vocal's settings (valid: it's a tuned vocal with its recording still there)
    struct TuneView { bool valid = false; lp::song::VocalTune tune; juce::String name; double bpm = 90.0; int version = 0; };
    TuneView tuneView (int track) const
    {
        const juce::ScopedLock sl (lock);
        TuneView v;
        if (track < 0 || track >= (int) current.parts.size()) return v;
        const auto& p = current.parts[(size_t) track];
        v.valid = p.tune.source.isNotEmpty() && juce::File (p.tune.source).existsAsFile();
        v.tune = p.tune; v.name = juce::String (p.name); v.bpm = current.bpm; v.version = status.version;
        return v;
    }
    // tuned again with new settings (in the background: the newest settings win)
    void setTune (int track, const lp::song::VocalTune& t)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingTune[track] = t;
            edits.erase (std::remove_if (edits.begin(), edits.end(), [track] (const std::pair<int, EditOp>& e)
                                         { return e.first == track && e.second == EditOp::Tune; }), edits.end());
            edits.push_back ({ track, EditOp::Tune });
            status.editing = true;
        }
        startIfNeeded();
    }
    static bool isChopTrack (const lp::song::Part& p) { return p.kind == lp::song::PartKind::Melody && p.name == "vocal chops" && p.samplePath.isNotEmpty(); }
    // the chops changed (moved, added, removed): `remap` says where each old chop went (-1: removed)
    void setChops (int track, std::vector<lp::song::ChopSlice> chops, std::vector<int> remap)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingChops[track] = { std::move (chops), std::move (remap) };
            edits.erase (std::remove_if (edits.begin(), edits.end(), [track] (const std::pair<int, EditOp>& e)
                                         { return e.first == track && e.second == EditOp::Chops; }), edits.end());
            edits.push_back ({ track, EditOp::Chops });
            status.editing = true;
        }
        startIfNeeded();
    }

    // a vocal track's chain (the Vocal chain window): it plays live in the studio, so nothing is recorded again;
    // this just keeps it with the song (saved in song.json)
    bool setVocalChain (int track, const lp::song::VocalChain& c) // (false: no such track)
    {
        const juce::ScopedLock sl (lock);
        if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return false;
        auto keep = c;
        if (keep.analysis.isEmpty()) keep.analysis = current.parts[(size_t) track].vocal.analysis;
        current.parts[(size_t) track].vocal = keep;
        status.song.parts = current.parts;
        ++status.vocalSerial;
        saveSession();
        return true;
    }
    int vocalSerialNow() const { const juce::ScopedLock sl (lock); return status.vocalSerial; }
    lp::song::VocalChain vocalChainOf (int track) const
    {
        const juce::ScopedLock sl (lock);
        if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
        return current.parts[(size_t) track].vocal;
    }
    // Analyze: listens to the vocal (without the chain) and sets the chain up for it
    void analyzeVocal (int track)
    {
        {
            const juce::ScopedLock sl (lock);
            edits.push_back ({ track, EditOp::VocalAnalyze });
            status.editing = true;
        }
        startIfNeeded();
    }

    // one drum sound's own mix and effects (the kick, the snare...): the drum track is re-recorded with it
    void setVoiceFx (int track, int note, lp::song::VoiceFx fx)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingVoiceFx[track][note] = fx;
            // only the newest settings matter: drop older ones still waiting
            edits.erase (std::remove_if (edits.begin(), edits.end(), [track] (const std::pair<int, EditOp>& e)
                                         { return e.first == track && e.second == EditOp::VoiceFx; }), edits.end());
            edits.push_back ({ track, EditOp::VoiceFx });
            status.editing = true;
        }
        startIfNeeded();
    }
    lp::song::VoiceFx voiceFxOf (int track, int note) const
    {
        const juce::ScopedLock sl (lock);
        if (auto pt = pendingVoiceFx.find (track); pt != pendingVoiceFx.end())
            if (auto pn = pt->second.find (note); pn != pt->second.end()) return pn->second;
        if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
        const auto& vf = current.parts[(size_t) track].voiceFx;
        auto it = vf.find (note);
        return it != vf.end() ? it->second : lp::song::VoiceFx {};
    }
    // which drums have their own effects (for marking them in the drum editor)
    std::set<int> notesWithFx (int track) const
    {
        const juce::ScopedLock sl (lock);
        std::set<int> r;
        if (status.haveSong && track >= 0 && track < (int) current.parts.size())
            for (auto& [n, f] : current.parts[(size_t) track].voiceFx) if (! f.isDefault()) r.insert (n);
        if (auto pt = pendingVoiceFx.find (track); pt != pendingVoiceFx.end())
            for (auto& [n, f] : pt->second) { if (f.isDefault()) r.erase (n); else r.insert (n); }
        return r;
    }

    // swap just one drum sound of the kit (the kick, the snare...) for another from your library.
    // dir +1 = next, -1 = back
    void swapDrum (int track, int note, int dir)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingDrumSwap[track] = { note, dir };
            edits.push_back ({ track, EditOp::SwapDrum });
            status.editing = true;
        }
        startIfNeeded();
    }

    // re-play a track as grains (re-recorded in the background)
    void setGrains (int track, GrainSettings g)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingGrains[track] = g;
            edits.push_back ({ track, EditOp::Grains });
            status.editing = true;
        }
        startIfNeeded();
    }

    // everything except the notes themselves: cheap enough to call while drawing
    // studio edits: each one redoes just that track's audio
    void editTrack (int track, EditOp op)
    {
        {
            const juce::ScopedLock sl (lock);
            edits.push_back ({ track, op });
            status.editing = true;
        }
        startIfNeeded();
    }

    // ---- your taste: "love it" (+1) or "not this" (-1) on a track. Remembered on disk, and every
    // later pick leans toward what you like: that sample, its pack, and the overall sound you go for.
    void rateTrack (int track, int rating) { editTrack (track, rating > 0 ? EditOp::Like : EditOp::Dislike); }

    // job thread (it reads what was heard in each sample)
    void applyRating (int track, int rating)
    {
        juce::StringArray paths;
        juce::String key;
        {
            const juce::ScopedLock sl (lock);
            if (track < 0 || track >= (int) current.parts.size()) return;
            const auto& p = current.parts[(size_t) track];
            if (p.samplePath.isNotEmpty()) paths.add (p.samplePath);
            if (p.kind == lp::song::PartKind::Drums) for (auto& [n, f] : current.drumSamples) paths.add (f);
            for (auto& h : p.fxHits) paths.addIfNotAlreadyThere (h.path);
            key = trackKey (p, current);
        }
        {
            const juce::ScopedLock tl (tasteLock);
            const int before = trackRatings.count (key) ? trackRatings[key] : 0;
            const int now = before == rating ? 0 : rating; // pressing it again takes it back
            trackRatings[key] = now;
            for (auto& path : paths)
            {
                if (now == 0) sampleTaste.erase (path); else sampleTaste[path] = now;
                if (const auto* e = library.find (path))
                {
                    auto& pk = packTaste[e->pack];
                    pk = juce::jlimit (-6.0f, 6.0f, pk + (float) (now - before) / (float) std::max (1, paths.size()));
                }
                // the sound you like: an average of the tones of loved samples
                auto it = keyCache.find (path);
                if (it != keyCache.end() && it->second.feel.valid && now != before)
                {
                    const auto& bands = it->second.feel.tone.bandsDb;
                    auto change = [&] (int r, float sign)
                    {
                        auto& sum = r > 0 ? likedBands : dislikedBands;
                        (r > 0 ? likedCount : dislikedCount) += sign;
                        for (int b = 0; b < 10; ++b) sum[(size_t) b] += sign * bands[(size_t) b];
                    };
                    if (before != 0) change (before, -1.0f); // taken back
                    if (now != 0) change (now, 1.0f);
                }
            }
            saveTaste();
        }
        if (rating < 0 && ratingOf (track) < 0) applyEdit (track, EditOp::Swap); // not this: try another right away
    }

    int ratingOf (int track) const
    {
        juce::String key;
        {
            const juce::ScopedLock sl (lock);
            if (track < 0 || track >= (int) current.parts.size()) return 0;
            key = trackKey (current.parts[(size_t) track], current);
        }
        const juce::ScopedLock tl (tasteLock);
        auto it = trackRatings.find (key);
        return it != trackRatings.end() ? it->second : 0;
    }

    // one track in full (its notes), plus the song's sections and drum sounds: for the drum editor
    struct PartView
    {
        bool valid = false;
        lp::song::PartKind kind = lp::song::PartKind::Loop;
        std::vector<lp::song::Note> notes;
        std::vector<lp::song::Section> sections;
        std::map<int, juce::String> drumSamples;
        juce::String title;
        int totalBars = 0;
        juce::String kitKey; // changes when the drum sounds change (swap, pitch)
        juce::String name, samplePath;
        int key = 0;
        bool minor = false;
        bool midi = false; // a MIDI track (its notes are yours, even none yet)
    };
    PartView partView (int track) const
    {
        const juce::ScopedLock sl (lock);
        PartView v;
        if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return v;
        const auto& p = current.parts[(size_t) track];
        v.valid = true; v.kind = p.kind; v.notes = p.notes;
        v.sections = current.sections; v.drumSamples = p.kitIn (current);
        v.title = current.title; v.totalBars = current.totalBars();
        v.kitKey << p.variant << "|" << p.pitchSemis;
        v.name = juce::String (p.name); v.samplePath = p.samplePath; v.key = current.key; v.minor = current.minor;
        v.midi = p.midi;
        for (auto& [n, f] : p.kitIn (current)) v.kitKey << "|" << n << f;
        for (auto& [n, f] : p.voiceFx) // a drum's own effects: the editor's sounds load again
            v.kitKey << "|fx" << n << ":" << f.gainDb << "," << f.pan << "," << f.tone << "," << f.space << "," << f.echo
                     << "," << f.warmth << "," << f.nostalgia << "," << f.chorus;
        return v;
    }
    // a played track's sound on every note from lo to hi, to hear notes in the note editor before the track
    // is re-recorded: its own sample (an 808, a pluck) moved to each note, or a plain tone for a built-in sound
    std::map<int, std::shared_ptr<juce::AudioBuffer<float>>> noteSounds (int track, int lo, int hi) const
    {
        juce::String path;
        bool bass = false;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
            path = current.parts[(size_t) track].samplePath;
            bass = current.parts[(size_t) track].kind == lp::song::PartKind::Bass;
        }
        const double sr = StudioPlayer::fileRate;
        juce::AudioBuffer<float> src;
        double root = bass ? 36.0 : 60.0;
        if (path.isNotEmpty())
        {
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (juce::File (path)) })
            {
                const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 4.0));
                juce::AudioBuffer<float> raw (2, len);
                rd->read (&raw, 0, len, 0, true, rd->numChannels > 1);
                if (rd->numChannels == 1) raw.copyFrom (1, 0, raw, 0, 0, len);
                root = lp::song::onenote::rootOf (raw, rd->sampleRate, root, path);
                // to the song's rate
                const double ratio = rd->sampleRate / sr;
                src.setSize (2, (int) (len / ratio));
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < src.getNumSamples(); ++i)
                    {
                        const double at = i * ratio; const int i0 = (int) at;
                        const float f = (float) (at - i0);
                        src.setSample (ch, i, i0 + 1 < len ? raw.getSample (ch, i0) + (raw.getSample (ch, i0 + 1) - raw.getSample (ch, i0)) * f : 0.0f);
                    }
            }
        }
        if (src.getNumSamples() == 0)
        {
            // a plain, soft tone (a bass a little fuller)
            src.setSize (2, (int) (sr * 1.5));
            const double hz = 440.0 * std::pow (2.0, (root - 69.0) / 12.0);
            for (int i = 0; i < src.getNumSamples(); ++i)
            {
                const double t = i / sr, ph = 2.0 * juce::MathConstants<double>::pi * hz * t;
                const float v = (float) ((std::sin (ph) + (bass ? 0.3 : 0.15) * std::sin (2 * ph)) * std::exp (-t * (bass ? 1.5 : 3.0)) * 0.5);
                src.setSample (0, i, v); src.setSample (1, i, v);
            }
        }
        std::map<int, std::shared_ptr<juce::AudioBuffer<float>>> kit;
        for (int note = lo; note <= hi; ++note)
        {
            const double step = std::pow (2.0, (note - root) / 12.0);
            const int n = std::min ((int) (src.getNumSamples() / step) - 2, (int) (sr * 3.0));
            if (n <= 64) continue;
            auto b = std::make_shared<juce::AudioBuffer<float>> (2, n);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* x = src.getReadPointer (ch);
                float* y = b->getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                {
                    const double at = i * step; const int i0 = (int) at;
                    y[i] = (x[i0] + (x[i0 + 1] - x[i0]) * (float) (at - i0)) * 0.85f;
                }
            }
            kit[note] = std::move (b);
        }
        return kit;
    }

    // every drum sound of a track's kit, one hit each, at the level they have in the track's file
    // (any thread; reads the track's file once, so not on the audio thread)
    std::map<int, std::shared_ptr<juce::AudioBuffer<float>>> drumHits (int track) const
    {
        lp::song::Song song;
        juce::File stem;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
            song = current;
            if (track < (int) status.tracks.size()) stem = status.tracks[(size_t) track].stem;
        }
        const auto& part = song.parts[(size_t) track];
        std::set<int> notes;
        for (auto& n : part.notes) notes.insert (n.pitch);
        for (auto& [n, f] : part.kitIn (song)) notes.insert (n);
        if (part.kit.empty()) for (int must : { 36, 38, 39, 42, 46, 45, 37, 70, 49 }) notes.insert (must);
        std::map<int, std::shared_ptr<juce::AudioBuffer<float>>> hits;
        float loudest = 0.0f;
        std::map<int, float> maxVel;
        for (auto& n : part.notes) maxVel[n.pitch] = std::max (maxVel[n.pitch], n.velocity);
        for (int note : notes)
        {
            auto b = lp::song::renderDrumHit (song, part, note, StudioPlayer::fileRate);
            if (b.getNumSamples() < 2) continue;
            const float pk = std::max (b.getMagnitude (0, 0, b.getNumSamples()), b.getMagnitude (1, 0, b.getNumSamples()));
            if (maxVel.count (note)) loudest = std::max (loudest, pk * maxVel[note]);
            hits[note] = std::make_shared<juce::AudioBuffer<float>> (std::move (b));
        }
        // the same loudness as in the track: its loudest moment vs. the loudest hit
        float stemPeak = 0.0f;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        if (std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (stem)); rd != nullptr)
        {
            juce::Range<float> lr[2];
            rd->readMaxLevels (0, rd->lengthInSamples, lr, 2);
            for (auto& r : lr) stemPeak = std::max ({ stemPeak, std::abs (r.getStart()), std::abs (r.getEnd()) });
        }
        const float g = loudest > 1e-4f && stemPeak > 1e-4f ? juce::jlimit (0.05f, 8.0f, stemPeak / loudest) : 0.6f;
        for (auto& [n, b] : hits) b->applyGain (g);
        { const juce::ScopedLock sl (lock); kitGain[track] = g; }
        return hits;
    }

    // one drum's hit with its own effects as you're setting them (before they're recorded into the track),
    // at the same loudness as the rest of the kit: heard at once while the drums play live
    std::shared_ptr<juce::AudioBuffer<float>> drumHitWith (int track, int note, const lp::song::VoiceFx& fx) const
    {
        lp::song::Song song;
        float g = 0.6f;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
            song = current;
            if (auto it = kitGain.find (track); it != kitGain.end()) g = it->second;
        }
        auto& part = song.parts[(size_t) track];
        part.voiceFx[note] = fx;
        auto b = lp::song::renderDrumHit (song, part, note, StudioPlayer::fileRate);
        if (b.getNumSamples() < 2) return {};
        b.applyGain (g);
        return std::make_shared<juce::AudioBuffer<float>> (std::move (b));
    }

    // the name of the last drum sound swapped in, and a counter that goes up with each swap
    std::pair<juce::String, int> lastDrumSwap() const { const juce::ScopedLock sl (lock); return { drumSwapName, drumSwapCount }; }
    // can a drum track's sounds be swapped one by one? (a kit from your library; a sliced loop keeps its own)
    bool kitIsSamples (int track = 0) const
    {
        const juce::ScopedLock sl (lock);
        if (track >= 0 && track < (int) current.parts.size() && ! current.parts[(size_t) track].kit.empty()) return false;
        return ! current.drumSamples.empty();
    }

    // the chords the song's tracks really play (two a bar at most), heard from their files.
    // (a written hook is left out: it follows the chords, it doesn't make them)
    static std::vector<lp::song::chords::Chord> songChords (const lp::song::Song& song, const std::vector<TrackInfo>& tracks)
    {
        const double barSamples = 4.0 * 60.0 / song.bpm * StudioPlayer::fileRate;
        const int bars = song.totalBars(), slots = bars * 2;
        const int len = (int) (bars * barSamples);
        std::vector<float> music ((size_t) len, 0.0f), bassLine ((size_t) len, 0.0f);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        bool anyBass = false;
        for (size_t i = 0; i < tracks.size() && i < song.parts.size(); ++i)
        {
            const auto& p = song.parts[i];
            const juce::String n (p.name);
            if (p.kind == lp::song::PartKind::Drums || p.kind == lp::song::PartKind::Fx || n.containsIgnoreCase ("drum")
                || n.containsIgnoreCase ("perc") || n.containsIgnoreCase ("transition") || n == "hook" || n == "vocal chops") continue;
            const bool isBass = p.kind == lp::song::PartKind::Bass || n.containsIgnoreCase ("bass");
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (tracks[i].stem));
            if (rd == nullptr) continue;
            juce::AudioBuffer<float> b (2, len);
            b.clear();
            rd->read (&b, 0, (int) std::min<juce::int64> (len, rd->lengthInSamples), 0, true, true);
            auto& dst = isBass ? bassLine : music;
            for (int k = 0; k < len; ++k) dst[(size_t) k] += 0.5f * (b.getSample (0, k) + b.getSample (1, k));
            anyBass = anyBass || isBass;
        }
        const auto mc = lp::song::barChroma (music.data(), len, StudioPlayer::fileRate, slots);
        const auto bc = anyBass ? lp::song::barChroma (bassLine.data(), len, StudioPlayer::fileRate, slots) : std::vector<std::array<float, 12>> {};
        return lp::song::chords::read (mc, bc, song.key, song.minor, 2.0);
    }

    // every MIDI part of the song in one file ("drag midi"): the drums, each played part (808, hook, bass lines,
    // melodies) on its own track, and the chords and bass your loops play (read from them), with the song's
    // sections as markers. Dropped in a DAW it becomes one MIDI track per part. Made once per version of the song.
    juce::File allMidi()
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        juce::File folder;
        int version = 0;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return {};
            song = current; tracks = status.tracks; folder = currentFolder; version = status.version;
        }
        const auto file = folder.getChildFile (song.title + " - midi.mid");
        if (allMidiVersion == version && file.existsAsFile()) return file;
        constexpr int tpq = 960;
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (tpq);
        juce::MidiMessageSequence conductor;
        conductor.addEvent (juce::MidiMessage::textMetaEvent (3, song.title), 0);
        conductor.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / song.bpm)), 0);
        conductor.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0);
        conductor.addEvent (juce::MidiMessage::keySignatureMetaEvent (0, song.minor), 0);
        for (auto& sec : song.sections) conductor.addEvent (juce::MidiMessage::textMetaEvent (6, sec.name), sec.startBar * 4.0 * tpq);
        conductor.addEvent (juce::MidiMessage::endOfTrack(), song.totalBars() * 4.0 * tpq);
        mf.addTrack (conductor);
        bool anyLoops = false;
        for (auto& part : song.parts)
        {
            anyLoops = anyLoops || part.kind == lp::song::PartKind::Loop;
            if (part.notes.empty() || part.kind == lp::song::PartKind::Loop || part.kind == lp::song::PartKind::Fx) continue;
            juce::MidiMessageSequence seq;
            seq.addEvent (juce::MidiMessage::textMetaEvent (3, juce::String (part.name)), 0);
            const int ch = part.kind == lp::song::PartKind::Drums ? 10 : 1;
            for (auto& n : part.notes)
            {
                seq.addEvent (juce::MidiMessage::noteOn (ch, juce::jlimit (0, 127, n.pitch), juce::jlimit (0.05f, 1.0f, n.velocity)), n.beat * tpq);
                seq.addEvent (juce::MidiMessage::noteOff (ch, juce::jlimit (0, 127, n.pitch)), std::max (n.beat * tpq + 1, (n.beat + n.length) * tpq - 1));
            }
            seq.sort();
            seq.updateMatchedPairs();
            mf.addTrack (seq);
        }
        if (anyLoops)
        {
            // what your loops play, as chords and a bass line (to double them, or swap in your own sounds)
            juce::MidiMessageSequence ch, bs;
            ch.addEvent (juce::MidiMessage::textMetaEvent (3, "chords (from your loops)"), 0);
            bs.addEvent (juce::MidiMessage::textMetaEvent (3, "bass (from your loops)"), 0);
            lp::song::chords::chordTracks (songChords (song, tracks), tpq, ch, bs, nullptr);
            mf.addTrack (ch);
            mf.addTrack (bs);
        }
        file.deleteFile();
        {
            juce::FileOutputStream os (file);
            if (! os.openedOk()) return {};
            mf.writeTo (os, 1);
        }
        allMidiVersion = version;
        return file;
    }

    // the song's sections: name and the bar it starts on (1 = the first bar)
    std::vector<std::pair<juce::String, int>> sectionList() const
    {
        const juce::ScopedLock sl (lock);
        std::vector<std::pair<juce::String, int>> r;
        if (! status.haveSong) return r;
        for (auto& sec : current.sections)
        {
            juce::String name (sec.name);
            r.push_back ({ name.substring (0, 1).toUpperCase() + name.substring (1), sec.startBar + 1 });
        }
        return r;
    }

    // the song's tempo and its sections as markers, in a MIDI file: "locators" for DAWs other than Ableton
    // (Logic, FL Studio, Cubase, Studio One, Reaper read markers and tempo from a MIDI file)
    juce::File locatorsMidi()
    {
        lp::song::Song song;
        juce::File folder;
        int version = 0;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return {};
            song = current; folder = currentFolder; version = status.version;
        }
        const auto file = folder.getChildFile (song.title + " - locators.mid");
        if (locatorsVersion == version && file.existsAsFile()) return file;
        constexpr int tpq = 960;
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (tpq);
        juce::MidiMessageSequence conductor;
        conductor.addEvent (juce::MidiMessage::textMetaEvent (3, song.title + " sections"), 0);
        conductor.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / song.bpm)), 0);
        conductor.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0);
        conductor.addEvent (juce::MidiMessage::keySignatureMetaEvent (0, song.minor), 0);
        for (auto& sec : song.sections)
        {
            juce::String name (sec.name);
            name = name.substring (0, 1).toUpperCase() + name.substring (1);
            conductor.addEvent (juce::MidiMessage::textMetaEvent (6, name), sec.startBar * 4.0 * tpq); // a marker
            conductor.addEvent (juce::MidiMessage::textMetaEvent (7, name), sec.startBar * 4.0 * tpq); // (a cue point too)
        }
        conductor.addEvent (juce::MidiMessage::endOfTrack(), song.totalBars() * 4.0 * tpq);
        mf.addTrack (conductor);
        file.deleteFile();
        juce::FileOutputStream os (file);
        if (! os.openedOk()) return {};
        mf.writeTo (os, 1);
        os.flush();
        locatorsVersion = version;
        return file;
    }

    // FL Studio's markers: a tiny FL project (.flp) with the song's tempo and every section as a playlist time marker.
    // FL can't read markers from MIDI or audio files, but dropping this on FL opens it as a project, ready for the stems.
    // (the file is FL's own event format: a header chunk, then a list of id + value events; see PyFLP for the layout)
    juce::File flpMarkers()
    {
        lp::song::Song song;
        juce::File folder;
        int version = 0;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return {};
            song = current; folder = currentFolder; version = status.version;
        }
        const auto file = folder.getChildFile (song.title + " - FL markers.flp");
        if (flpVersion == version && file.existsAsFile()) return file;

        constexpr int ppq = 96;
        juce::MemoryOutputStream ev;
        auto u8  = [&ev] (int id, int v) { ev.writeByte ((char) id); ev.writeByte ((char) v); };
        auto u16 = [&ev] (int id, int v) { ev.writeByte ((char) id); ev.writeShort ((short) v); };
        auto u32 = [&ev] (int id, juce::uint32 v) { ev.writeByte ((char) id); ev.writeInt ((int) v); };
        auto blob = [&ev] (int id, const juce::MemoryBlock& b)
        {
            ev.writeByte ((char) id);
            auto n = (juce::uint32) b.getSize();
            do { auto c = (juce::uint8) (n & 0x7f); n >>= 7; if (n) c |= 0x80; ev.writeByte ((char) c); } while (n); // (length as a varint)
            ev.write (b.getData(), b.getSize());
        };
        auto ascii = [&blob] (int id, const juce::String& t) { blob (id, juce::MemoryBlock (t.toRawUTF8(), t.getNumBytesAsUTF8() + 1)); };
        auto utf16 = [&blob] (int id, const juce::String& t)
        {
            const auto u = t.toUTF16();                                // (UTF-16, with its ending zero)
            blob (id, juce::MemoryBlock (u.getAddress(), u.sizeInBytes()));
        };
        ascii (199, "20.8.4.2576");                                   // FL version that wrote it (any FL from 20.8 on opens it)
        u32 (159, 2576);                                              // its build
        u32 (156, (juce::uint32) std::llround (song.bpm * 1000.0));   // tempo
        u8 (17, 4); u8 (18, 4);                                       // 4/4
        utf16 (194, song.title);                                      // project title
        u16 (99, 0);                                                  // arrangement 1 ...
        utf16 (241, "Arrangement");
        u8 (36, 0);                                                   // (its flags,
        blob (233, juce::MemoryBlock());                              //  and an empty playlist: FL reads the markers after these)
        for (auto& sec : song.sections)
        {
            juce::String name (sec.name);
            name = name.substring (0, 1).toUpperCase() + name.substring (1);
            u32 (148, (juce::uint32) (sec.startBar * 4 * ppq));         // ... its time markers: where (ticks),
            u8 (33, 4); u8 (34, 4);                                   // (a plain marker, 4/4)
            utf16 (205, name);                                        // and the name
        }
        u16 (100, 0);                                                 // arrangement 1 is the one showing

        juce::MemoryOutputStream out;
        out.write ("FLhd", 4); out.writeInt (6);
        out.writeShort (0);            // a project
        out.writeShort (0);            // no channels
        out.writeShort ((short) ppq);
        out.write ("FLdt", 4); out.writeInt ((int) ev.getDataSize());
        out.write (ev.getData(), ev.getDataSize());
        file.deleteFile();
        if (! file.replaceWithData (out.getData(), out.getDataSize())) return {};
        flpVersion = version;
        return file;
    }

    // Logic's markers: a silent audio file the length of the song with every section as a marker inside it.
    // Dropped on an audio track, Logic offers to import its markers (or: Navigate > Other > Import Marker from Audio File).
    juce::File markersWav (double sampleRate)
    {
        lp::song::Song song;
        juce::File folder;
        int version = 0;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return {};
            song = current; folder = currentFolder; version = status.version;
        }
        const double sr = sampleRate > 8000.0 ? sampleRate : 48000.0;
        const auto file = folder.getChildFile (song.title + " - markers.wav");
        // (the screen asks for it all the time: only make it again when the song or the rate changes)
        if (markersVersion == version && markersRate == sr && file.existsAsFile()) return file;
        juce::StringPairArray meta;
        int n = 0;
        for (auto& sec : song.sections)
        {
            juce::String name (sec.name);
            name = name.substring (0, 1).toUpperCase() + name.substring (1);
            const auto at = (juce::int64) std::llround (sec.startBar * 4.0 * 60.0 / song.bpm * sr);
            const juce::String c = "Cue" + juce::String (n), l = "CueLabel" + juce::String (n);
            meta.set (c + "Identifier", juce::String (n + 1));
            meta.set (c + "Order", juce::String (at)); // (the cue's "position": Logic reads this one, so it's the sample too)
            meta.set (c + "Offset", juce::String (at));
            meta.set (c + "BlockStart", "0");
            meta.set (c + "ChunkStart", "0");
            meta.set (l + "Identifier", juce::String (n + 1));
            meta.set (l + "Text", name);
            ++n;
        }
        meta.set ("NumCuePoints", juce::String (n));
        meta.set ("NumCueLabels", juce::String (n));
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (file), sr, 1, 16, meta, 0));
        if (w == nullptr) return {};
        const auto total = (juce::int64) std::llround (song.totalBars() * 4.0 * 60.0 / song.bpm * sr);
        juce::AudioBuffer<float> silence (1, 8192);
        silence.clear();
        for (juce::int64 pos = 0; pos < total; pos += 8192)
            w->writeFromAudioSampleBuffer (silence, 0, (int) std::min<juce::int64> (8192, total - pos));
        w.reset(); // (finished and closed before anyone drags it)
        markersVersion = version; markersRate = sr;
        return file;
    }

    // one played part's notes as MIDI (EDIT's "drag midi"): the 808, the hook, a bass line, the drums
    juce::File partMidi (int track)
    {
        lp::song::Song song;
        juce::File folder;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong || track < 0 || track >= (int) current.parts.size()) return {};
            song = current; folder = currentFolder;
        }
        const auto& part = song.parts[(size_t) track];
        if (part.notes.empty() || part.kind == lp::song::PartKind::Loop) return {};
        constexpr int tpq = 960;
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (tpq);
        juce::MidiMessageSequence seq;
        seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / song.bpm)), 0);
        seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0);
        seq.addEvent (juce::MidiMessage::textMetaEvent (3, juce::String (part.name)), 0);
        const int ch = part.kind == lp::song::PartKind::Drums ? 10 : 1;
        for (auto& n : part.notes)
        {
            seq.addEvent (juce::MidiMessage::noteOn (ch, juce::jlimit (0, 127, n.pitch), juce::jlimit (0.05f, 1.0f, n.velocity)), n.beat * tpq);
            seq.addEvent (juce::MidiMessage::noteOff (ch, juce::jlimit (0, 127, n.pitch)), std::max (n.beat * tpq + 1, (n.beat + n.length) * tpq - 1));
        }
        seq.sort();
        seq.updateMatchedPairs();
        mf.addTrack (seq);
        // (in its own folder so the clip keeps the part's plain name in your DAW)
        const auto file = folder.getChildFile ("midi").getChildFile (juce::String (part.name) + ".mid");
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        juce::FileOutputStream os (file);
        if (! os.openedOk()) return {};
        mf.writeTo (os, 1);
        return file;
    }

    // the song's chords and bass as MIDI ("drag chords"): read from what its tracks really play, so it
    // matches the song even after swaps and key changes. Made once per version of the song.
    juce::File chordsMidi (juce::String* summary = nullptr)
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        juce::File folder;
        int version = 0;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return {};
            song = current; tracks = status.tracks; folder = currentFolder; version = status.version;
        }
        const auto file = folder.getChildFile (song.title + " - chords and bass.mid");
        if (chordsVersion == version && file.existsAsFile()) { if (summary) *summary = chordsSummary; return file; }
        const auto chords = songChords (song, tracks);
        lp::song::chords::writeMidi (chords, song.bpm, song.title, file);
        juce::StringArray names;
        for (auto& c : chords) if (c.valid && (names.isEmpty() || names[names.size() - 1] != lp::song::chords::name (c))) names.add (lp::song::chords::name (c));
        chordsSummary = names.joinIntoString ("  ");
        chordsVersion = version;
        if (summary) *summary = chordsSummary;
        return file;
    }

    // melodic one-shots in your library (keys, bass, 808s, synth hits, vocal shots), by pack: for sample instruments
    std::map<juce::String, juce::StringArray> oneShots() const
    {
        const juce::ScopedLock sl (lock);
        std::map<juce::String, juce::StringArray> out;
        using SK = lp::song::SampleKind;
        for (auto& e : library.all())
        {
            if (! (e.kind == SK::OneShot || e.kind == SK::Bass808)) continue;
            if (! packOn ((int) lp::song::Library::sourceOf (e.path), e.pack)) continue; // only packs you've switched on
            if (e.bpm > 0.0 || e.loop != lp::song::LoopKind::None) continue; // loops are for songs
            const auto lower = e.path.toLowerCase();
            if (lower.contains ("loop") || lower.contains ("fill") || lower.contains ("drum")) continue;
            out[e.pack].add (e.path);
        }
        for (auto& [k, v] : out) v.sort (true);
        return out;
    }

    lp::song::PartKind kindOf (int track) const
    {
        const juce::ScopedLock sl (lock);
        return status.haveSong && track >= 0 && track < (int) current.parts.size() ? current.parts[(size_t) track].kind : lp::song::PartKind::Loop;
    }

    Status getStatus() const
    {
        const juce::ScopedLock sl (lock);
        Status s;
        s.scanning = status.scanning;
        s.librarySounds = status.librarySounds;
        s.libraryLoops = status.libraryLoops;
        s.kindCounts = status.kindCounts;
        s.usedSamples = status.usedSamples;
        s.tracks = status.tracks;
        s.version = status.version;
        s.editing = status.editing;
        s.takes = status.takes;
        s.take = status.take;
        s.undoWhat = status.undoWhat;
        s.notice = status.notice; s.noticeAt = status.noticeAt;
        s.mixInsertAt = status.mixInsertAt;
        s.mixInsertSerial = status.mixInsertSerial;
        s.stage = status.stage;
        s.progress = status.progress;
        s.message = status.message;
        s.haveReference = status.haveReference;
        s.referenceName = status.referenceName;
        s.profile.valid = status.profile.valid;
        s.profile.bpm = status.profile.bpm;
        s.profile.key = status.profile.key;
        s.profile.minor = status.profile.minor;
        s.profile.lengthSeconds = status.profile.lengthSeconds;
        s.profile.density = status.profile.density;
        s.profile.sustain = status.profile.sustain;
        s.profile.lowSustain = status.profile.lowSustain;
        s.profile.tone = status.profile.tone;
        s.profile.brightness = status.profile.brightness;
        s.profile.hasStems = status.profile.hasStems;
        s.profile.vocalsHeard = status.profile.vocalsHeard;
        s.profile.stemDb = status.profile.stemDb;
        for (auto& sec : status.profile.sections)
            s.profile.sections.push_back ({ sec.label, sec.startBar, sec.bars, sec.energy, {}, {} });
        s.haveSong = status.haveSong;
        s.song.title = status.song.title;
        s.song.bpm = status.song.bpm;
        s.song.playbackMakeupDb = status.song.playbackMakeupDb;
        s.song.key = status.song.key;
        s.song.minor = status.song.minor;
        s.song.sections = status.song.sections;
        s.files = status.files;
        s.abletonSet = status.abletonSet;
        return s;
    }
    bool isBusy() const { const juce::ScopedLock sl (lock); return status.stage == Stage::Listening || status.stage == Stage::Writing || status.stage == Stage::Rendering; }

    // where songs are saved: ~/Music/Live Planet/Songs
    static juce::File songsFolder()
    {
        return lp::appFolder().getChildFile ("Songs");
    }

    // a song's folder after any renames (a project saved before a rename still finds its song)
    static juce::File followRenames (juce::File folder)
    {
        const auto map = juce::JSON::parse (lp::appFolder().getChildFile ("renamed-songs.json"));
        for (int hop = 0; hop < 20 && ! folder.getChildFile ("song.json").existsAsFile(); ++hop)
        {
            const auto next = map.getProperty (juce::Identifier (folder.getFullPathName().toLowerCase()), {}).toString();
            if (next.isEmpty() || ! juce::File::isAbsolutePath (next)) break;
            folder = juce::File (next);
        }
        return folder;
    }

    // the Ableton helper device reads this to find the newest song
    static juce::File latestPointer()
    {
        return lp::appFolder().getChildFile ("latest-song.json");
    }

    std::function<juce::File (const lp::song::Song&, const lp::song::Rendered&)> writeAbletonSet; // set by the processor

private:
    enum class Task { None, Listen, Write, Open, Rename };

    void startIfNeeded()
    {
        if (! isThreadRunning()) startThread (juce::Thread::Priority::low);
        notify();
    }

    static void mark (const char* what)
    {
        if (! std::getenv ("LP_TIMING")) return;
        static double last = juce::Time::getMillisecondCounterHiRes();
        const double now = juce::Time::getMillisecondCounterHiRes();
        std::fprintf (stderr, "[timing] %-28s %.1f s\n", what, (now - last) / 1000.0);
        last = now;
    }

    void setStage (Stage s, float p, const juce::String& msg)
    {
        if (std::getenv ("LP_TIMING")) // for tuning speed: how long each step took
        {
            static double last = juce::Time::getMillisecondCounterHiRes();
            const double now = juce::Time::getMillisecondCounterHiRes();
            std::fprintf (stderr, "[timing] +%.1f s  -> %s\n", (now - last) / 1000.0, msg.toRawUTF8());
            last = now;
        }
        const juce::ScopedLock sl (lock);
        status.stage = s;
        status.progress = p;
        status.message = msg;
    }

    void run() override
    {
        juce::ScopedNoDenormals noDenormals; // fading filter tails are very slow on CPUs otherwise
        loadTaste();
        // start with the library found last time, so songs can use it straight away
        loadFeatures();
        loadHeard();
        if (library.load (libraryCache()))
        {
            const juce::ScopedLock sl (lock);
            status.librarySounds = library.size();
            status.libraryLoops = library.loopCount();
            status.listening = (int) toHear.size();
        }
        while (! threadShouldExit())
        {
            bool scanNow = false;
            juce::Array<juce::File> folders;
            {
                const juce::ScopedLock sl (lock);
                scanNow = pendingScan;
                pendingScan = false;
                folders = scanFolders;
            }
            std::vector<std::pair<int, EditOp>> todo;
            {
                const juce::ScopedLock sl (lock);
                std::swap (todo, edits);
            }
            if (! todo.empty())
            {
                for (auto& [tr, op] : todo)
                {
                    if (op == EditOp::Undo) { undoLast(); continue; }
                    // what the song was before this change, so it can be undone
                    Snapshot snap;
                    int v0 = 0;
                    const bool record = op != EditOp::Like && op != EditOp::Dislike;
                    {
                        const juce::ScopedLock sl (lock);
                        snap.song = current; snap.tracks = status.tracks; v0 = status.version;
                        snap.what = describe (tr, op);
                        snap.removedAt = op == EditOp::Remove ? tr : -1;
                    }
                    applyEdit (tr, op);
                    if (record)
                    {
                        const juce::ScopedLock sl (lock);
                        if (status.haveSong && status.version != v0 && ! snap.tracks.empty())
                        {
                            history.push_back (std::move (snap));
                            if (history.size() > 40) history.erase (history.begin());
                            status.undoWhat = history.back().what;
                        }
                    }
                }
                const juce::ScopedLock sl (lock);
                status.editing = ! edits.empty();
                continue;
            }
            if (scanNow)
            {
                lp::song::Library fresh;
                fresh.scan (folders, 60000, &heardMap);
                toHear = fresh.unheard;
                fresh.save (libraryCache());
                saveHeard();
                const juce::ScopedLock sl (lock);
                library = fresh;
                status.scanning = false;
                status.librarySounds = library.size();
                status.libraryLoops = library.loopCount();
                status.listening = (int) toHear.size();
                continue;
            }
            Task t;
            juce::File ref;
            lp::song::Options o;
            lp::song::RenderSettings rs;
            lp::Weather sky;
            {
                const juce::ScopedLock sl (lock);
                t = task;
                task = Task::None;
                ref = pendingReference;
                o = options; rs = settings; sky = weather;
            }
            try
            {
                if (t == Task::Listen) listen (ref);
                else if (t == Task::Write) writeTakes (o, rs, sky);
                else if (t == Task::Open) openSaved (ref);
                else if (t == Task::Rename) renameOpenSong();
                else if (! toHear.empty()) hearSome(); // nothing else to do: listen to a few unlabelled samples
                else wait (-1);
            }
            catch (const std::bad_alloc&)
            {
                setStage (Stage::Failed, 0.0f, "not enough memory for a song this long. try sketch, or a shorter reference.");
            }
            catch (const std::exception& e)
            {
                setStage (Stage::Failed, 0.0f, juce::String ("something went wrong: ") + e.what());
            }
            catch (...)
            {
                setStage (Stage::Failed, 0.0f, "something went wrong writing the song.");
            }
        }
    }

    // ---- unlabelled samples: listened to a few at a time when nothing else is happening
    // (so writing a song never waits), remembered on disk so each file is only listened to once
    lp::song::Library::HeardMap heardMap;
    std::vector<std::pair<juce::String, juce::String>> toHear;
    int heardSinceSave = 0;
    static juce::File heardFile() { return lp::appFolder().getChildFile ("sample-heard.json"); }
    static juce::File toHearFile() { return lp::appFolder().getChildFile ("sample-to-hear.json"); }

    void loadHeard()
    {
        auto v = juce::JSON::parse (heardFile());
        if (auto* obj = v.getDynamicObject())
            for (auto& prop : obj->getProperties())
            {
                const auto& a = prop.value;
                if (! a.isArray() || a.size() < 6) continue;
                lp::song::Library::Heard h;
                h.size = (juce::int64) a[0]; h.kind = (int) a[1]; h.loop = (int) a[2]; h.bpm = (double) a[3]; h.key = (int) a[4]; h.minor = (bool) a[5];
                heardMap[prop.name.toString()] = h;
            }
        // samples still waiting from last time (the app was closed while it listened)
        if (auto q = juce::JSON::parse (toHearFile()); q.isArray())
            for (auto& r : *q.getArray())
                if (r.isArray() && r.size() >= 2) toHear.push_back ({ r[0].toString(), r[1].toString() });
    }

    void saveHeard()
    {
        auto obj = std::make_unique<juce::DynamicObject>();
        for (auto& [path, h] : heardMap)
            obj->setProperty (juce::Identifier (path), juce::Array<juce::var> { h.size, h.kind, h.loop, h.bpm, h.key, h.minor });
        heardFile().getParentDirectory().createDirectory();
        heardFile().replaceWithText (juce::JSON::toString (juce::var (obj.release()), true));
        juce::Array<juce::var> q;
        for (auto& [path, root] : toHear) q.add (juce::Array<juce::var> { path, root });
        toHearFile().replaceWithText (juce::JSON::toString (q, true));
        heardSinceSave = 0;
    }

    void hearSome()
    {
        // a handful (or a few hundred quick label checks), then back to the loop (a song or an edit asked
        // for meanwhile goes first)
        const auto until = juce::Time::getMillisecondCounter() + 300;
        for (int n = 0; n < 12 && ! toHear.empty() && ! threadShouldExit() && juce::Time::getMillisecondCounter() < until;)
        {
            const auto [path, root] = toHear.back();
            toHear.pop_back();
            const juce::File f (path);
            const auto said = lp::song::Library::parse (f, juce::File (root));
            const bool labelled = said.kind == lp::song::SampleKind::Loop && said.bpm > 0.0;
            if (! f.existsAsFile()) { if (labelled) library.replace (path, nullptr); continue; }
            lp::song::LibraryEntry e;
            bool usable = false;
            try { usable = lp::song::Library::checkLabel (f, juce::File (root), e); } catch (...) { usable = false; }
            heardMap[path] = lp::song::Library::heardOf (e, f.getSize(), usable);
            if (labelled)
            {
                // already in the library as its name says: corrected, or left out
                if (! usable) library.replace (path, nullptr);
                else if (e.bpm != said.bpm) { library.replace (path, &e); ++n; }
            }
            else
            {
                ++n;
                if (usable) library.add (e);
            }
            ++heardSinceSave;
        }
        const bool done = toHear.empty();
        if (done || heardSinceSave >= 1500)
        {
            library.save (libraryCache());
            saveHeard();
        }
        const juce::ScopedLock sl (lock);
        status.librarySounds = library.size();
        status.libraryLoops = library.loopCount();
        status.listening = (int) toHear.size();
    }

    void listen (const juce::File& file)
    {
        setStage (Stage::Listening, 0.1f, "listening to " + file.getFileNameWithoutExtension() + "...");
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        if (reader == nullptr)
        {
            setStage (Stage::Failed, 0.0f, "couldn't open that file. try a wav, aiff, flac or mp3.");
            return;
        }
        const auto maxLen = (juce::int64) (reader->sampleRate * 60.0 * 8.0); // up to 8 minutes
        const int len = (int) std::min (reader->lengthInSamples, maxLen);
        juce::AudioBuffer<float> buf ((int) reader->numChannels, len);
        reader->read (&buf, 0, len, 0, true, true);
        std::vector<float> mono ((size_t) len), side;
        for (int i = 0; i < len; ++i)
        {
            float v = 0;
            for (int ch = 0; ch < buf.getNumChannels(); ++ch) v += buf.getSample (ch, i);
            mono[(size_t) i] = v / (float) buf.getNumChannels();
        }
        if (buf.getNumChannels() >= 2) // the stereo picture tells the vocals (in the middle) from the rest
        {
            side.resize ((size_t) len);
            for (int i = 0; i < len; ++i) side[(size_t) i] = 0.5f * (buf.getSample (0, i) - buf.getSample (1, i));
        }
        setStage (Stage::Listening, 0.5f, "finding tempo, key and sections, splitting it into parts...");
        // producers often put the tempo and key in the name ("todavia-140-cm"): trust that over listening,
        // and measure the groove and sections on that tempo's grid
        const auto hint = lp::song::Library::parse (file, file.getParentDirectory());
        const double knownBpm = hint.bpm >= 60.0 && hint.bpm <= 200.0 ? hint.bpm : 0.0;
        auto profile = lp::song::analyse (mono.data(), len, reader->sampleRate, knownBpm, side.empty() ? nullptr : side.data());
        profile.sourceName = file.getFileNameWithoutExtension();
        if (profile.valid && hint.key >= 0) { profile.key = hint.key; profile.minor = hint.minor; }
        const juce::ScopedLock sl (lock);
        if (! profile.valid)
        {
            status.stage = Stage::Failed;
            status.message = "that's too short or too quiet to learn a song's feel from (it needs at least 8 seconds). A recording of your "
                             "voice? Drop it on Vocals > Create with AI (I sing it) or on Draw & sing instead.";
            return;
        }
        status.profile = profile;
        status.haveReference = true;
        status.referenceName = profile.sourceName;
        status.stage = Stage::Idle;
        status.progress = 0.0f;
        status.message = {};
    }

    // one song, or (takes = 3) three versions of it to pick from: the same sections, tempo and key, so
    // any track of one fits into another; only the sounds differ
    void writeTakes (const lp::song::Options& o, const lp::song::RenderSettings& rs, const lp::Weather& sky)
    {
        { const juce::ScopedLock sl (lock); status.takes.clear(); }
        write (o, rs, sky);
        if (o.takes <= 1) return;
        juce::File first;
        lp::song::Song song1;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong || status.stage != Stage::Done) return;
            first = currentFolder; song1 = current;
        }
        juce::Array<juce::File> takes { first };
        juce::StringArray used; // what the takes so far used: the next take reaches for other sounds
        auto noteUsed = [&]
        {
            const juce::ScopedLock sl (lock);
            for (auto& p : current.parts) if (p.samplePath.isNotEmpty()) used.addIfNotAlreadyThere (p.samplePath);
            for (auto& [n, f] : current.drumSamples) if (const auto* e = library.find (f)) used.addIfNotAlreadyThere ("pack:" + e->pack);
        };
        noteUsed();
        for (int k = 2; k <= o.takes && ! threadShouldExit(); ++k)
        {
            auto o2 = o;
            o2.avoid = used;
            o2.pickSeed = o.seed + 7919u * (juce::uint32) k;
            o2.titleSuffix = " (take " + juce::String (k) + ")";
            o2.dawBpm = song1.bpm;                       // the same tempo...
            o2.promptKey = song1.key; o2.promptMinor = song1.minor; o2.shiftKey = false; // ...and key
            o2.style = (int) song1.style;
            setStage (Stage::Writing, 0.02f, "writing take " + juce::String (k) + " of " + juce::String (o.takes) + "...");
            write (o2, rs, sky);
            noteUsed();
            const juce::ScopedLock sl (lock);
            if (status.haveSong && currentFolder != first && ! takes.contains (currentFolder)) takes.add (currentFolder);
        }
        // every take knows the others (saved in each, so they come back with the project)
        for (auto& f : takes)
        {
            auto v = juce::JSON::parse (f.getChildFile ("song.json"));
            if (auto* obj = v.getDynamicObject())
            {
                juce::StringArray paths;
                for (auto& t : takes) paths.add (t.getFullPathName());
                obj->setProperty ("takes", lp::song::file::strings (paths));
                f.getChildFile ("song.json").replaceWithText (juce::JSON::toString (v));
            }
        }
        openSaved (first);
        const juce::ScopedLock sl (lock);
        status.message = juce::String (takes.size()) + " takes written: click Take 1, 2, 3 to compare, and mix takes to combine them";
    }

public:
    // a new structure for the song (sections moved, resized, added, removed, duplicated): every track
    // follows it, and the song is recorded again (your mixer, master and takes stay)
    void rearrange (std::vector<lp::song::arrange::Item> plan)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingPlan = std::move (plan);
            edits.push_back ({ 0, EditOp::Arrange });
            status.editing = true;
        }
        startIfNeeded();
    }

    // a catchy vocal-chop hook for the song, sung with your own vocal's syllables (a new track)
    void addChopHookFrom (const juce::File& vocal)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingOwnVocal = vocal;
            edits.push_back ({ 0, EditOp::AddChops });
            status.editing = true;
        }
        startIfNeeded();
    }
    bool hasSong() const { const juce::ScopedLock sl (lock); return status.haveSong; }
    std::pair<int, bool> songKey() const { const juce::ScopedLock sl (lock); return { current.key, current.minor }; }

    // your vocal, auto-tuned to the song's key, as a new track (natural or hard)
    // a vocal sung by the voice helper (from the Voice page) as a new track: it starts at bar 1 (silent until its
    // section), keeps its recording untouched (so Auto-tune can work on it) and has the Vocal chain
    // a file made for this song (a sung vocal, or an AI layer: an instrument), as a new track playing from bar 1
    // (replace: a track of that name already there gets the new file instead, keeping its mixer and effects)
    void addSungVocal (const juce::File& vocal, const juce::String& name, const juce::String& about, bool isVocal = true,
                       const juce::String& source = "voice helper", bool replace = false)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingSung = { vocal, name, about };
            pendingSungReplace = replace;
            pendingSungIsVocal = isVocal;
            pendingSungSource = source;
            edits.push_back ({ 0, EditOp::AddSung });
            status.editing = true;
        }
        startIfNeeded();
    }

    void addTunedVocal (const juce::File& vocal, bool hard)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingOwnVocal = vocal;
            pendingTuneHard = hard;
            edits.push_back ({ 0, EditOp::AddTuned });
            status.editing = true;
        }
        startIfNeeded();
    }

    // where the kicks are (in beats), for the pump: the drum track's kicks, or every beat where the music plays
    std::vector<double> kickBeats() const
    {
        const juce::ScopedLock sl (lock);
        std::vector<double> k;
        for (auto& p : current.parts)
            if (p.kind == lp::song::PartKind::Drums)
                for (auto& n : p.notes) if (n.pitch == 36) k.push_back (n.beat);
        if (k.empty())
            for (auto& sec : current.sections)
                if (sec.energy >= 0.35f)
                    for (int b = sec.startBar * 4; b < (sec.startBar + sec.bars) * 4; ++b) k.push_back (b);
        return k;
    }

    // switch to take i (A/B while it plays: the studio reloads the tracks, the position stays)
    void openTake (int i)
    {
        juce::File f;
        {
            const juce::ScopedLock sl (lock);
            if (i < 0 || i >= status.takes.size()) return;
            f = status.takes[i];
        }
        openSong (f);
    }

    // the tracks of another take (for "mix takes")
    std::vector<std::pair<juce::String, juce::String>> takeTracks (int i) const
    {
        juce::File f;
        {
            const juce::ScopedLock sl (lock);
            if (i < 0 || i >= status.takes.size()) return {};
            f = status.takes[i];
        }
        std::vector<std::pair<juce::String, juce::String>> out;
        const auto v = juce::JSON::parse (f.getChildFile ("song.json"));
        if (auto* parts = v["song"]["parts"].getArray())
            for (auto& p : *parts) out.push_back ({ p["name"].toString(), niceSource (p["source"].toString()) });
        return out;
    }

    // put track `src` of take `take` in place of track `dst` here (dst = -1: add it)
    void useFromTake (int dst, int take, int src)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingFromTake = { take, src };
            edits.push_back ({ dst, EditOp::FromTake });
            status.editing = true;
        }
        startIfNeeded();
    }
private:

    void write (const lp::song::Options& o, const lp::song::RenderSettings& rs, const lp::Weather& sky)
    {
        setStage (Stage::Writing, 0.02f, "writing a new song...");
        lp::song::Profile ref;
        {
            const juce::ScopedLock sl (lock);
            if (status.haveReference) ref = status.profile;
        }
        bool useLib, onlySamples;
        {
            const juce::ScopedLock sl (lock);
            useLib = useSamples && library.size() > 0;
            onlySamples = samplesOnly && library.size() > 0;
        }
        auto opts = o;
        juce::String noteForYou;
        lp::song::LibraryPicks picks;
        juce::String used;
        const auto target = lp::song::chooseTarget (ref, sky, o);
        const juce::uint32 pickSeed = o.pickSeed != 0 ? o.pickSeed : o.seed; // takes: same song, other sounds
        if (useLib || onlySamples)
        {
            setStage (Stage::Writing, 0.03f, "looking through your samples...");
            refreshUsable();
            picks = lp::song::pickFromLibrary (usableLib, target, pickSeed, [] (const juce::String& path, double bpm) { return loopBars (path, bpm); },
                                               {}, [this, &target] (const juce::String& path) { return tuneFor (path, target.key, target.minor); },
                                               [this, &ref, &target] (const juce::String& path) { return soundsLike (path, ref, target.wish); });
            // a take: other sounds than the takes before it (they come first among the good matches)
            if (! o.avoid.isEmpty())
            {
                for (auto& c : picks.loopSet)
                    std::stable_partition (c.options.begin(), c.options.end(), [&] (const lp::song::LoopOption& op) { return ! o.avoid.contains (op.entry->path); });
                for (auto& pk : picks.drumPacks)
                    if (! o.avoid.contains ("pack:" + pk) && pk != picks.drumPack)
                    {
                        const auto other = lp::song::pickFromLibrary (usableLib, target, pickSeed, [] (const juce::String& path, double bpm) { return loopBars (path, bpm); },
                                                                     pk, {}, {});
                        if (! other.drums.empty()) { picks.drums = other.drums; picks.drumPack = other.drumPack; }
                        break;
                    }
            }
            if (picks.loop != nullptr)
            {
                const bool tempoSet = o.dawBpm > 0.0 || o.promptBpm > 0.0 || o.genreBpm > 0.0;
                opts.forceBpm = tempoSet ? target.bpm : (picks.loopBpm > 0 ? picks.loopBpm : picks.loop->bpm);
                opts.forceKey = target.key;          // same key or its relative: the notes match either way
                opts.forceMinor = target.minor;
            }
        }
        if (onlySamples && picks.loopSet.empty())
        {
            setStage (Stage::Failed, 0.0f, "no loops in your library match this key and tempo. try \"write another\", or turn off samples only.");
            return;
        }
        auto song = lp::song::generate (ref, sky, opts);
        song.title += o.titleSuffix;
        // the drums' feel: the reference's own swing and timing, or one that suits the style
        song.groove = ref.valid && ref.groove.valid ? ref.groove : lp::song::styleGroove (song.style);
        song.groove.valid = true;
        song.drumSamples = picks.drums;
        if (ref.valid && ref.hasStems)
        {
            const auto adj = balanceFromRef (ref);
            for (size_t si = 0; si < song.sections.size(); ++si)
            {
                const auto& sec = song.sections[si];
                const auto present = refPresence (ref, sec.name);
                const bool nextIsChorus = si + 1 < song.sections.size() && baseName (song.sections[si + 1].name) == "chorus";
                const double b0 = sec.startBar * 4.0, b1 = (sec.startBar + sec.bars) * 4.0, fillFrom = nextIsChorus ? b1 - 4.0 : b1;
                for (auto& part : song.parts)
                {
                    const bool drums = part.kind == lp::song::PartKind::Drums, bass = part.kind == lp::song::PartKind::Bass;
                    if ((drums && ! present[lp::song::StemDrums]) || (bass && ! present[lp::song::StemBass]))
                        part.notes.erase (std::remove_if (part.notes.begin(), part.notes.end(), [&] (const lp::song::Note& nt)
                            { return nt.beat >= b0 && nt.beat < (drums ? fillFrom : b1); }), part.notes.end()); // (the fill into a chorus stays)
                }
            }
            for (auto& part : song.parts)
            {
                using PK = lp::song::PartKind;
                if (part.kind == PK::Bass) part.mixDb += adj[lp::song::StemBass];
                else if (part.kind == PK::Melody) part.mixDb += adj[lp::song::StemVocals];
                else if (part.kind == PK::Chords || part.kind == PK::Pad || part.kind == PK::Counter) part.mixDb += adj[lp::song::StemMusic];
            }
        }
        song.refTone = ref.valid ? ref.tone : lp::song::Tone {};

        // where each sound came from, and how it was changed, for the studio
        for (auto& part : song.parts)
        {
            using PK = lp::song::PartKind;
            if (part.kind == PK::Drums)
            {
                part.source = song.drumSamples.empty() ? juce::String ("loopwright: ") + lp::song::styleName (song.style) + " kit"
                                                       : kitLabel (picks) + picks.drumPack + " kit";
                part.remix = song.drumSamples.empty() ? "a new groove, played on coded drums"
                                                      : juce::String ("one-shots re-sequenced into a new ") + lp::song::styleName (song.style) + " groove";
                part.candidates = picks.drumPacks;
            }
            else if (part.kind == PK::Bass)
            {
                part.source = juce::String ("loopwright: ") + (part.variant == 1 ? "808" : "bass");
                part.remix = "new bass line on the song's chords";
            }
            else
            {
                part.source = juce::String ("loopwright: ") + lp::profileFor (part.sound).name;
                part.remix = "new notes written for this song";
            }
        }

        // kit sounds that turned out to be loops are cut into their hits
        if (cutKitLoops (song))
            for (auto& part : song.parts)
                if (part.kind == lp::song::PartKind::Drums && part.kit.empty())
                    part.remix = "drum loops cut into their hits: each row plays its own sound, in the loop's own pattern";

        // loops from your library, placed by section
        auto addLoop = [&] (const lp::song::LoopChoice& choice, const juce::String& name, std::initializer_list<const char*> sections)
        {
            lp::song::Part loop;
            loop.name = name.toStdString();
            loop.kind = lp::song::PartKind::Loop;
            for (auto& opt : choice.options) { loop.candidates.add (opt.entry->path); loop.candidateTunes.add (opt.tune); }
            loop.samplePath = loop.candidates[0];
            loop.autoTune = loop.candidateTunes[0];
            loop.loopBars = songBars (loop.samplePath, choice.options[0].entry->bpm, song.bpm);
            if (loop.loopBars <= 0) return;
            for (auto& sec : song.sections)
                for (auto want : sections)
                    if (sec.name.rfind (want, 0) == 0)
                        for (int b = sec.startBar; b + loop.loopBars <= sec.startBar + sec.bars; b += loop.loopBars)
                            loop.loopStartBars.push_back (b);
            if (loop.loopStartBars.empty()) return;
            const double fileBpm = choice.options[0].entry->bpm;
            double m = 1.0;
            for (double mm : { 0.5, 1.0, 2.0 }) if (std::abs (fileBpm * mm - song.bpm) < std::abs (fileBpm * m - song.bpm)) m = mm;
            const double fit = (song.bpm / (fileBpm * m) - 1.0) * 100.0;
            loop.source = sourceLabel (loop.samplePath) + juce::File (loop.samplePath).getFileNameWithoutExtension();
            loop.remix = remixText (loop, fit, song);
            song.parts.push_back (loop);
        };

        if (onlySamples)
        {
            // samples only: no coded instruments, the song is built from your loops and one-shots
            song.parts.erase (std::remove_if (song.parts.begin(), song.parts.end(), [&] (const lp::song::Part& p2)
                { return p2.kind != lp::song::PartKind::Drums || song.drumSamples.empty(); }), song.parts.end());
            // a full band from your library: drums, percussion, bass, up to three melodic instruments
            // (a different mix each time), a pad, a vocal and an fx
            using LK = lp::song::LoopKind;
            lp::song::LoopChoice *drumC = nullptr, *percC = nullptr, *bassC = nullptr, *vocalC = nullptr, *padC = nullptr, *fxC = nullptr;
            std::vector<lp::song::LoopChoice*> melodic;
            for (auto& c : picks.loopSet)
                switch (c.kind)
                {
                    case LK::Drums: drumC = &c; break;
                    case LK::Perc:  percC = &c; break;
                    case LK::Bass:  bassC = &c; break;
                    case LK::Vocal: vocalC = &c; break;
                    case LK::Pad:   padC = &c; break;
                    case LK::FX:    fxC = &c; break;
                    default:        melodic.push_back (&c); break;
                }
            // the main loop's instrument leads; the others are shuffled by the song's seed
            juce::Random mix ((juce::int64) pickSeed * 13 + 5);
            for (size_t i = melodic.size(); i > 2; --i) std::swap (melodic[i - 1], melodic[1 + (size_t) mix.nextInt ((int) i - 1)]);
            // instruments you asked for go first (and all of them play)
            size_t wanted = 0;
            for (int want : o.wantKinds)
                for (size_t i = wanted; i < melodic.size(); ++i)
                    if ((int) melodic[i]->kind == want) { std::rotate (melodic.begin() + (long) wanted, melodic.begin() + (long) i, melodic.begin() + (long) i + 1); ++wanted; break; }
            juce::StringArray missing;
            for (int want : o.wantKinds)
            {
                bool found = false;
                for (auto& c : picks.loopSet) found = found || (int) c.kind == want;
                if (! found) missing.add (lp::song::loopKindName ((lp::song::LoopKind) want));
            }
            if (! missing.isEmpty()) noteForYou = "no " + missing.joinIntoString (" / ") + " loops in your library fit this song";
            const bool kit = ! song.drumSamples.empty();
            // chords that agree: everything that plays with the main loop is picked (from its options) for
            // chords that match it bar by bar; if none match well, that sound only plays where the main loop doesn't
            std::map<const lp::song::LoopChoice*, bool> clashes;
            if (! melodic.empty() && ! melodic[0]->options.empty())
            {
                const auto& lead = melodic[0]->options[0];
                const int leadBars = songBars (lead.entry->path, lead.entry->bpm, song.bpm);
                const auto& leadCh = chordsOf (lead.entry->path);
                for (auto* c : { bassC, padC, vocalC })
                    if (c != nullptr) melodic.push_back (c);
                for (size_t i = 1; i < melodic.size(); ++i)
                {
                    auto* c = melodic[i];
                    float best = -1.0f;
                    std::vector<std::pair<float, lp::song::LoopOption>> scored;
                    for (auto& opt : c->options)
                    {
                        const int bars = songBars (opt.entry->path, opt.entry->bpm, song.bpm);
                        const float agree = lp::song::chordAgreement (leadCh, lead.tune, leadBars, chordsOf (opt.entry->path), opt.tune, bars);
                        best = std::max (best, agree);
                        scored.push_back ({ agree * 2.0f + opt.like - (float) std::abs (opt.tune) * 0.05f - (o.avoid.contains (opt.entry->path) ? 1.5f : 0.0f), opt });
                    }
                    std::stable_sort (scored.begin(), scored.end(), [] (auto& a, auto& b) { return a.first > b.first; });
                    c->options.clear();
                    for (auto& [sc, opt] : scored) c->options.push_back (opt);
                    clashes[c] = best >= 0.0f && best < 0.75f;
                }
                melodic.resize (melodic.size() - (size_t) ((bassC != nullptr) + (padC != nullptr) + (vocalC != nullptr)));
            }
            // a produced arrangement: each loop has a role, and plays (and is treated) section by section
            auto addArranged = [&] (const lp::song::LoopChoice& choice, const juce::String& name, Role role)
            {
                lp::song::Part loop;
                loop.name = name.toStdString();
                loop.kind = lp::song::PartKind::Loop;
                for (auto& opt : choice.options) { loop.candidates.add (opt.entry->path); loop.candidateTunes.add (opt.tune); }
                loop.samplePath = loop.candidates[0];
                loop.autoTune = loop.candidateTunes[0];
                loop.loopBars = songBars (loop.samplePath, choice.options[0].entry->bpm, song.bpm);
                if (loop.loopBars <= 0) return;
                const bool clash = clashes.count (&choice) && clashes[&choice] && role != Role::Bass;
                arrange (loop, song, clash ? Role::Fourth : role, kit, ref, clash);
                // mixed by role: the lead and the low end up front and centred, the rest a little back and to the sides
                switch (role)
                {
                    case Role::Main:     loop.mixDb = +5.5f; loop.pan = 0.0f;   break;
                    case Role::Second:   loop.mixDb = -2.0f; loop.pan = -0.3f;  break;
                    case Role::Third:    loop.mixDb = -5.0f; loop.pan = 0.35f;  break;
                    case Role::Fourth:   loop.mixDb = -6.0f; loop.pan = -0.45f; break;
                    case Role::Bass:     loop.mixDb = +1.0f; loop.pan = 0.0f;   break;
                    case Role::DrumLoop: loop.mixDb = kit ? -4.0f : +3.0f; loop.pan = 0.0f; break;
                    case Role::Perc:     loop.mixDb = -6.0f; loop.pan = 0.25f;  break;
                    case Role::Pad:      loop.mixDb = -7.0f; loop.pan = 0.0f;   break;
                    case Role::Vocal:    loop.mixDb = +7.0f; loop.pan = 0.0f;   break;
                    case Role::Fx:       loop.mixDb = -3.0f; loop.pan = 0.0f;   break;
                }
                const auto adj = balanceFromRef (ref);
                const int stem = stemFor (role);
                if (stem >= 0) loop.mixDb += adj[(size_t) stem];
                if (std::none_of (loop.barSrc.begin(), loop.barSrc.end(), [] (int v) { return v >= 0; }) && loop.swellBars.empty()) return;
                loop.source = sourceLabel (loop.samplePath) + juce::File (loop.samplePath).getFileNameWithoutExtension();
                loop.remix = remixText (loop, 0.0, song) + arrangementText (loop)
                           + (clash ? ". plays on its own (its chords don't match the main loop's)" : juce::String());
                song.parts.push_back (loop);
            };
            if (drumC != nullptr)  addArranged (*drumC, "drum loop", Role::DrumLoop);
            if (percC != nullptr)  addArranged (*percC, "percussion", Role::Perc);
            if (bassC != nullptr)  addArranged (*bassC, "bass loop", Role::Bass);
            const Role melodicRoles[4] = { Role::Main, Role::Second, Role::Third, Role::Fourth };
            for (size_t i = 0; i < melodic.size() && i < (wanted > 3 ? 4u : 3u); ++i)
                addArranged (*melodic[i], lp::song::loopKindName (melodic[i]->kind), melodicRoles[i]);
            if (padC != nullptr)   addArranged (*padC, "pad", Role::Pad);
            if (vocalC != nullptr) addArranged (*vocalC, "vocal", Role::Vocal);
            if (fxC != nullptr && usableLib.fxOfKind (lp::song::SampleKind::Riser).empty()) addArranged (*fxC, "fx", Role::Fx);
        }
        else if (picks.loop != nullptr && ! picks.loopSet.empty())
            addLoop (picks.loopSet.front(), "loop", { "chorus", "bridge" });

        // transition FX from your library at every change of section
        if (useLib || onlySamples)
        {
            juce::StringArray packs;
            packs.add (picks.drumPack);
            for (auto& part : song.parts)
                if (const auto* e = library.find (part.samplePath)) packs.addIfNotAlreadyThere (e->pack);
            auto tr = makeTransitions (song, pickSeed, packs, target.genreWords);
            if (! tr.fxHits.empty())
            {
                // a crash sample takes over from the kit's stand-in crash on the chorus "one"
                bool hasCrash = false;
                for (auto& h : tr.fxHits) hasCrash = hasCrash || library.find (h.path) != nullptr && library.find (h.path)->kind == lp::song::SampleKind::Crash;
                if (hasCrash)
                    for (auto& part : song.parts)
                        if (part.kind == lp::song::PartKind::Drums)
                            for (auto& sec : song.sections)
                                if (baseName (sec.name) == "chorus")
                                    part.notes.erase (std::remove_if (part.notes.begin(), part.notes.end(), [&] (const lp::song::Note& n)
                                        { return n.pitch == 46 && std::abs (n.beat - sec.startBar * 4.0) < 0.01; }), part.notes.end());
                song.parts.push_back (tr);
            }
        }

        for (auto& part : song.parts)
            if (part.kind == lp::song::PartKind::Loop || part.kind == lp::song::PartKind::Fx || (part.kind == lp::song::PartKind::Drums && ! song.drumSamples.empty()))
                used << (used.isEmpty() ? "" : "  -  ") << juce::String (part.name) << ": " << part.source.fromFirstOccurrenceOf (": ", false, false);

        auto folder = songsFolder().getChildFile (juce::File::createLegalFileName (song.title));
        for (int n = 2; folder.exists(); ++n)
            folder = songsFolder().getChildFile (juce::File::createLegalFileName (song.title + " " + juce::String (n)));

        mark ("ready to record");
        setStage (Stage::Rendering, 0.05f, "recording \"" + song.title + "\"...");
        saveFeatures(); // what was heard while choosing, remembered for next time
        lp::song::Rendered files;
        const bool ok = lp::song::render (song, rs, folder, files,
                                          [this] (float p) { const juce::ScopedLock sl (lock); status.progress = 0.05f + 0.9f * p; },
                                          [this] { return threadShouldExit(); });
        if (! ok)
        {
            setStage (Stage::Failed, 0.0f, "couldn't save the song. is your Music folder writable?");
            return;
        }
        mark ("recorded");
        juce::File als;
        if (writeAbletonSet) als = writeAbletonSet (song, files);
        latestPointer().getParentDirectory().createDirectory();
        latestPointer().replaceWithText (files.planFile.loadFileAsString());

        song.matchEqDb = files.matchEqDb;  // edited tracks later get the same tone and level
        song.matchGainDb = files.matchGainDb;
        song.playbackMakeupDb = files.playbackMakeupDb;
        song.mixShaped = true;
        const juce::ScopedLock sl (lock);
        current = song;
        currentRs = rs;
        currentFolder = folder;
        currentPicksDrumPacks = picks.drumPacks;
        currentTarget = target;
        currentRef = ref;
        currentSeed = o.seed;
        status.tracks.clear();
        for (int i = 0; i < (int) song.parts.size(); ++i)
            status.tracks.push_back (info (song.parts[(size_t) i], files.stems[i], song));
        ++status.version;
        status.song = song;
        status.usedSamples = used;
        finishedMix = files.mixAudio;
        finishedBpm = song.bpm;
        files.mixAudio.reset();
        status.files = files;  // (without the audio itself)
        status.take = status.takes.indexOf (folder);
        status.abletonSet = als;
        status.kindCounts.assign (lp::song::kNumLoopKinds, 0);
        for (int k = 1; k < lp::song::kNumLoopKinds; ++k)
            status.kindCounts[(size_t) k] = (int) usableLib.loopsOfKind ((lp::song::LoopKind) k, song.bpm).size();
        status.haveSong = true;
        history.clear();
        status.undoWhat = {};
        status.stage = Stage::Done;
        status.progress = 1.0f;
        status.message = "\"" + song.title + "\" is ready. locators: drag the locators button onto any track in ableton";
        if (o.dawBpm > 0.0 && std::abs (song.bpm - o.dawBpm) > 0.5)
            status.message = "\"" + song.title + "\" is at " + juce::String (song.bpm, 0) + " bpm: set your project to " + juce::String (song.bpm, 0)
                           + " (the locators helper does it for you)";
        if (noteForYou.isNotEmpty()) status.message << ". " << noteForYou;
        saveSession();
    }

    // semitones to put a sample in the song's key (99 = it has no clear key). Listens once per file.
    struct Heard { lp::song::KeyReading reading; bool clear = false; int key = -1; bool minor = false; lp::song::Tone tone; lp::song::Feel feel;
                   std::vector<std::array<float, 12>> chords; bool chordsRead = false; };

    // the notes in each bar of a loop (read once, remembered)
    const std::vector<std::array<float, 12>>& chordsOf (const juce::String& path)
    {
        tuneFor (path, 0, false); // make sure it has been listened to (key and sound) first
        auto& h = keyCache[path];
        if (h.chordsRead) return h.chords;
        h.chordsRead = true;
        featuresDirty = true;
        const auto* e = library.find (path);
        if (e == nullptr || e->bpm <= 0) return h.chords;
        const int bars = loopBars (path, e->bpm);
        if (bars <= 0) return h.chords;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (path)));
        if (rd == nullptr) return h.chords;
        const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 90.0));
        juce::AudioBuffer<float> b ((int) rd->numChannels, len);
        rd->read (&b, 0, len, 0, true, true);
        std::vector<float> mono ((size_t) len);
        for (int i = 0; i < len; ++i) { float v = 0; for (int ch = 0; ch < b.getNumChannels(); ++ch) v += b.getSample (ch, i); mono[(size_t) i] = v; }
        h.chords = lp::song::barChroma (mono.data(), len, rd->sampleRate, bars);
        return h.chords;
    }

    // how much a sample sounds like your reference (0..1)
    // how well a sample fits, 0..1: its tone against the matching part of the reference (a bass loop against
    // the reference's bass...), held vs. plucky and busy against the reference, and the words you typed
    float soundsLike (const juce::String& path, const lp::song::Profile& ref, const lp::song::SoundWish& wish)
    {
        tuneFor (path, 0, false); // listens once (key and sound), remembered on disk
        auto it = keyCache.find (path);
        if (it == keyCache.end() || ! it->second.feel.valid)
        {
            double sum = 0.5, weight = 1;
            addTaste (path, nullptr, [&] (double v, double w) { sum += juce::jlimit (0.0, 1.0, v) * w; weight += w; });
            return (float) (sum / weight);
        }
        const auto& f = it->second.feel;
        const auto* e = library.find (path);
        using LK = lp::song::LoopKind;
        const LK kind = e != nullptr ? e->loop : LK::Other;
        double sum = 0, weight = 0;
        auto add = [&] (double v, double w) { sum += juce::jlimit (0.0, 1.0, v) * w; weight += w; };

        // tone: shaped like the matching part of the reference
        if (ref.valid && ref.hasStems)
        {
            const int stem = kind == LK::Bass ? lp::song::StemBass : (kind == LK::Drums || kind == LK::Perc) ? lp::song::StemDrums
                           : kind == LK::Vocal ? lp::song::StemVocals : lp::song::StemMusic;
            const int b0 = stem == lp::song::StemBass ? 0 : (stem == lp::song::StemDrums ? 1 : 3), b1 = stem == lp::song::StemBass ? 5 : 9;
            double ma = 0, mb = 0; int n = 0;
            for (int b = b0; b <= b1; ++b) { ma += f.tone.bandsDb[(size_t) b]; mb += ref.stemBands[(size_t) stem][(size_t) b]; ++n; }
            ma /= n; mb /= n;
            double num = 0, da = 0, db = 0;
            for (int b = b0; b <= b1; ++b)
            {
                const double x = f.tone.bandsDb[(size_t) b] - ma, y = ref.stemBands[(size_t) stem][(size_t) b] - mb;
                num += x * y; da += x * x; db += y * y;
            }
            const double corr = num / std::sqrt (std::max (1e-9, da * db));
            add ((corr + 1.0) * 0.5, 3.0);
        }
        else if (ref.valid && ref.tone.valid)
            add (lp::song::toneLikeness (f.tone, ref.tone), 2.0);
        // held vs. plucky (melodic sounds), busy (drums)
        const bool melodic = kind != LK::Drums && kind != LK::Perc && kind != LK::FX && kind != LK::Bass;
        if (ref.valid && melodic) add (1.0 - std::abs (f.sustain - (ref.sustain > 0.83f ? 0.75f : 0.4f)) * 2.0, 1.5);
        if (ref.valid && (kind == LK::Drums || kind == LK::Perc)) add (1.0 - std::abs (f.busy - ref.density) * 1.5, 1.5);
        // the words you typed
        const double octaves = std::log2 (std::max (200.0f, f.tone.rolloffHz) / 1500.0); // < 0 dark, > 0 bright
        if (wish.dark)   add (0.5 - wish.dark * octaves * 0.35, 2.0);
        if (wish.lofi)   add (0.5 - wish.lofi * (octaves * 0.25 + (f.tone.airDb + 30.0f) / 40.0), 2.0);
        if (wish.airy)   add (0.5 + wish.airy * (f.tone.airDb + 30.0f) / 30.0, 1.5);
        if (wish.punchy) add (0.5 + wish.punchy * (f.tone.crestDb - 12.0f) / 10.0, 1.5);
        if (wish.plucky && melodic) add (0.5 + wish.plucky * (0.5f - f.sustain) * 1.5, 2.0);
        if (wish.warm)   add (0.5 + wish.warm * ((f.tone.bandsDb[3] + f.tone.bandsDb[4]) * 0.5f - f.tone.bandsDb[7]) / 20.0, 1.5);
        addTaste (path, &f, add);
        return weight > 0 ? (float) (sum / weight) : 0.5f;
    }

    // ---- taste, remembered in taste.json
    juce::CriticalSection tasteLock;
    std::map<juce::String, int> sampleTaste;   // sample file -> +1 / -1
    std::map<juce::String, float> packTaste;   // pack -> running score
    std::map<juce::String, int> trackRatings;  // what a track's buttons show (by what it plays)
    std::array<float, 10> likedBands {}, dislikedBands {}; // summed tone of loved / not-this samples
    float likedCount = 0.0f, dislikedCount = 0.0f;

    // a rating belongs to the sounds a track plays (so it follows them, not the track's name)
    static juce::String trackKey (const lp::song::Part& p, const lp::song::Song& song)
    {
        if (p.samplePath.isNotEmpty()) return p.samplePath;
        juce::String k (p.name);
        if (p.kind == lp::song::PartKind::Drums) for (auto& [n, f] : song.drumSamples) k << "|" << f;
        for (auto& h : p.fxHits) k << "|" << h.path;
        return k;
    }
    static juce::File tasteFile() { return lp::appFolder().getChildFile ("taste.json"); }

    void saveTaste() // tasteLock held
    {
        auto* o = new juce::DynamicObject();
        auto* sm = new juce::DynamicObject();
        for (auto& [k, v] : sampleTaste) sm->setProperty (k, v);
        auto* pm = new juce::DynamicObject();
        for (auto& [k, v] : packTaste) pm->setProperty (k, v);
        auto* tm = new juce::DynamicObject();
        for (auto& [k, v] : trackRatings) if (v != 0) tm->setProperty (k, v);
        o->setProperty ("samples", sm); o->setProperty ("packs", pm); o->setProperty ("tracks", tm);
        o->setProperty ("likedBands", lp::song::file::floats (likedBands.data(), 10));
        o->setProperty ("likedCount", likedCount);
        o->setProperty ("dislikedBands", lp::song::file::floats (dislikedBands.data(), 10));
        o->setProperty ("dislikedCount", dislikedCount);
        tasteFile().replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    void loadTaste()
    {
        const auto v = juce::JSON::parse (tasteFile());
        const juce::ScopedLock tl (tasteLock);
        if (auto* o = v["samples"].getDynamicObject()) for (auto& p : o->getProperties()) sampleTaste[p.name.toString()] = (int) p.value;
        if (auto* o = v["packs"].getDynamicObject()) for (auto& p : o->getProperties()) packTaste[p.name.toString()] = (float) p.value;
        if (auto* o = v["tracks"].getDynamicObject()) for (auto& p : o->getProperties()) trackRatings[p.name.toString()] = (int) p.value;
        lp::song::file::readFloats (v["likedBands"], likedBands.data(), 10);
        lp::song::file::readFloats (v["dislikedBands"], dislikedBands.data(), 10);
        likedCount = v["likedCount"]; dislikedCount = v["dislikedCount"];
    }

    // how much a sample suits what you've told it you like (adds to soundsLike's score)
    void addTaste (const juce::String& path, const lp::song::Feel* feel, const std::function<void (double, double)>& add)
    {
        const juce::ScopedLock tl (tasteLock);
        auto s = sampleTaste.find (path);
        if (s != sampleTaste.end()) add (s->second > 0 ? 1.0 : 0.0, s->second > 0 ? 3.0 : 8.0); // "not this" nearly rules it out
        if (const auto* e = library.find (path))
        {
            auto pk = packTaste.find (e->pack);
            if (pk != packTaste.end() && std::abs (pk->second) > 0.01f) add (0.5 + 0.12 * pk->second, 1.5);
        }
        const float rated = likedCount + dislikedCount;
        if (feel != nullptr && feel->valid && rated >= 2.0f)
        {
            // the sound you like: toward what you loved, away from what you didn't
            // (correlation of the sample's tone with that direction)
            std::array<float, 10> want {};
            double ma = 0, mb = 0;
            for (int b = 1; b < 10; ++b)
            {
                const float liked = likedCount > 0.5f ? likedBands[(size_t) b] / likedCount : 0.0f;
                const float notLiked = dislikedCount > 0.5f ? dislikedBands[(size_t) b] / dislikedCount : 0.0f;
                want[(size_t) b] = likedCount > 0.5f && dislikedCount > 0.5f ? liked - notLiked : (likedCount > 0.5f ? liked : -notLiked);
                ma += feel->tone.bandsDb[(size_t) b]; mb += want[(size_t) b];
            }
            ma /= 9; mb /= 9;
            double num = 0, da = 0, db = 0;
            for (int b = 1; b < 10; ++b)
            {
                const double x = feel->tone.bandsDb[(size_t) b] - ma, y = want[(size_t) b] - mb;
                num += x * y; da += x * x; db += y * y;
            }
            add ((num / std::sqrt (std::max (1e-9, da * db)) + 1.0) * 0.5, std::min (2.0, 0.5 + (double) rated * 0.15));
        }
    }

    // what was heard in each sample, kept on disk so your library is only listened to once
    static juce::File featuresFile() { return lp::appFolder().getChildFile ("sample-features.json"); }
    bool featuresDirty = false;

    void loadFeatures()
    {
        auto v = juce::JSON::parse (featuresFile());
        if (auto* obj = v.getDynamicObject())
            for (auto& prop : obj->getProperties())
            {
                const auto& a = prop.value;
                if (! a.isArray() || a.size() < 38) continue;
                Heard h;
                h.key = (int) a[0]; h.minor = (bool) a[1]; h.clear = (bool) a[2];
                for (int i = 0; i < 24; ++i) h.reading.scores[(size_t) i] = (float) (double) a[3 + i];
                h.reading.best = (float) (double) a[27]; h.reading.hasThird = (bool) a[28];
                auto& t = h.feel.tone;
                for (int i = 0; i < 10; ++i) t.bandsDb[(size_t) i] = (float) (double) a[29 + i];
                if (a.size() >= 45)
                {
                    t.rolloffHz = (float) (double) a[39]; t.airDb = (float) (double) a[40]; t.rmsDb = (float) (double) a[41];
                    t.crestDb = (float) (double) a[42]; h.feel.sustain = (float) (double) a[43]; h.feel.busy = (float) (double) a[44];
                    t.valid = h.feel.valid = true;
                }
                if (a.size() >= 46 && (int) a[45] >= 0)
                {
                    const int nb = (int) a[45];
                    h.chordsRead = a.size() >= 46 + nb * 12;
                    for (int bi = 0; h.chordsRead && bi < nb; ++bi)
                    {
                        std::array<float, 12> bar {};
                        for (int k = 0; k < 12; ++k) bar[(size_t) k] = (float) (double) a[46 + bi * 12 + k];
                        h.chords.push_back (bar);
                    }
                }
                h.tone = t;
                keyCache[prop.name.toString()] = h;
            }
    }

    void saveFeatures()
    {
        if (! featuresDirty) return;
        auto obj = std::make_unique<juce::DynamicObject>();
        for (auto& [path, h] : keyCache)
        {
            juce::Array<juce::var> a { h.key, h.minor, h.clear };
            for (float v : h.reading.scores) a.add (v);
            a.add (h.reading.best); a.add (h.reading.hasThird);
            for (float v : h.feel.tone.bandsDb) a.add (v);
            a.add (h.feel.tone.rolloffHz); a.add (h.feel.tone.airDb); a.add (h.feel.tone.rmsDb); a.add (h.feel.tone.crestDb);
            a.add (h.feel.sustain); a.add (h.feel.busy);
            a.add (h.chordsRead ? (int) h.chords.size() : -1);
            for (auto& bar : h.chords) for (float v : bar) a.add (v);
            obj->setProperty (juce::Identifier (path), a);
        }
        featuresFile().getParentDirectory().createDirectory();
        featuresFile().replaceWithText (juce::JSON::toString (juce::var (obj.release()), true));
        featuresDirty = false;
    }

    // semitones to put a loop into the song's key (99 = too unsure): listens to it, and checks the file name
    int tuneFor (const juce::String& path, int songKey, bool songMinor)
    {
        auto it = keyCache.find (path);
        if (it == keyCache.end())
        {
            Heard h;
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (path)));
            if (rd != nullptr && rd->lengthInSamples > 0)
            {
                const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 20.0));
                juce::AudioBuffer<float> b ((int) rd->numChannels, len);
                rd->read (&b, 0, len, 0, true, true);
                std::vector<float> mono ((size_t) len);
                for (int i = 0; i < len; ++i)
                {
                    float v = 0;
                    for (int ch = 0; ch < b.getNumChannels(); ++ch) v += b.getSample (ch, i);
                    mono[(size_t) i] = v;
                }
                h.clear = lp::song::detectKey (mono.data(), len, rd->sampleRate, h.key, h.minor, &h.reading);
                h.feel = lp::song::measureFeel (mono.data(), len, rd->sampleRate);
                h.tone = h.feel.tone;
                featuresDirty = true;
            }
            it = keyCache.emplace (path, h).first;
        }
        const auto* e = library.find (path);
        return lp::song::loopTune (it->second.reading, it->second.clear, e != nullptr ? e->key : -1, e != nullptr && e->minor, songKey, songMinor);
    }

    juce::String remixText (const lp::song::Part& loop, double fitPercent, const lp::song::Song& song) const
    {
        juce::String t = "plays as recorded";
        if (const auto* e = library.find (loop.samplePath); e != nullptr && e->bpm > 0)
        {
            double m = 1.0;
            for (double mm : { 0.5, 1.0, 2.0 }) if (std::abs (e->bpm * mm - song.bpm) < std::abs (e->bpm * m - song.bpm)) m = mm;
            fitPercent = (song.bpm / (e->bpm * m) - 1.0) * 100.0;
            if (std::abs (fitPercent) > 1.2)
                t = "stretched " + juce::String (juce::roundToInt (e->bpm)) + " > " + juce::String (song.bpm, 0) + " bpm, pitch kept"
                    + (m != 1.0 ? juce::String (m > 1.0 ? " (half-time loop)" : " (double-time loop)") : juce::String());
        }
        if (t == "plays as recorded" && std::abs (fitPercent) > 0.05)
            t << ", fitted to " << juce::roundToInt (song.bpm) << " bpm (" << (fitPercent > 0 ? "+" : "") << juce::String (fitPercent, 1) << "%)";
        const juce::String songKey = juce::String (lp::noteName (song.key)) + (song.minor ? " minor" : " major");
        const auto* e = library.find (loop.samplePath);
        juce::String was;
        if (auto h = keyCache.find (loop.samplePath); h != keyCache.end())
        {
            bool usedName = false;
            lp::song::loopTune (h->second.reading, h->second.clear, e != nullptr ? e->key : -1, e != nullptr && e->minor, song.key, song.minor, &usedName);
            if (usedName && e != nullptr) was = juce::String (" (labelled ") + lp::noteName (e->key) + (e->minor ? " minor)" : " major)");
            else if (h->second.key >= 0) was = juce::String (" (heard in ") + lp::noteName (h->second.key) + (h->second.minor ? " minor)" : " major)");
        }
        if (loop.autoTune != 0)
            t << ", tuned " << (loop.autoTune > 0 ? "+" : "") << loop.autoTune << " st into " << songKey << was;
        else
            t << ", already in " << songKey;
        t << ", arranged into this song's sections";
        return t;
    }

    std::map<juce::String, Heard> keyCache;

    // the song in a new key: melodic samples re-tuned from their own key, played parts moved, the mix rebuilt
    void retuneSong (int key, bool minor)
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            song = current;
            tracks = status.tracks;
        }
        if (song.parts.empty() || (song.key == key && song.minor == minor)) return;
        using PK = lp::song::PartKind;
        using LK = lp::song::LoopKind;
        // played parts move by the shortest way between the two keys' home notes (relative keys count as the same)
        const int shift = lp::song::tuneShift (song.key, song.minor, key, minor);
        song.key = key;
        song.minor = minor;
        for (size_t i = 0; i < song.parts.size() && i < tracks.size(); ++i)
        {
            auto& part = song.parts[i];
            bool changed = false;
            if (part.kind == PK::Loop)
            {
                const auto* e = library.find (part.samplePath);
                const bool untuned = e != nullptr && (e->loop == LK::Drums || e->loop == LK::Perc || e->loop == LK::FX);
                if (untuned) continue;
                for (int c = 0; c < part.candidates.size(); ++c)
                {
                    const int t = tuneFor (part.candidates[c], key, minor);
                    if (c < part.candidateTunes.size()) part.candidateTunes.set (c, t == 99 ? 0 : t);
                }
                const int t = tuneFor (part.samplePath, key, minor);
                part.autoTune = t == 99 ? 0 : t;
                part.remix = remixText (part, 0.0, song) + arrangementText (part);
                changed = true;
            }
            else if (part.kind != PK::Drums && part.kind != PK::Fx && shift != 0)
            {
                for (auto& nt : part.notes) nt.pitch += shift;
                changed = true;
            }
            if (! changed) continue;
            {
                const juce::ScopedLock sl (lock);
                status.message = "moving \"" + juce::String (part.name) + "\" to " + lp::noteName (key) + (minor ? " minor" : " major") + "...";
            }
            juce::AudioBuffer<float> buf;
            if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
            const auto stem = currentFolder.getChildFile ("stems").getChildFile (
                juce::String ((int) i + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (" + lp::noteName (key) + (minor ? "m" : "") + " " + juce::String (++editCounter) + ").wav");
            if (! writeStem (stem, buf, currentRs.sampleRate)) return;
            tracks[i] = info (part, stem, song);
        }
        rebuildMix (song, tracks);
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks = tracks;
        status.message = "\"" + song.title + "\" is now in " + lp::noteName (key) + (minor ? " minor" : " major");
        ++status.version;
        saveSession();
    }

    // the full mix again from the tracks (after a key change), through the same limiter
    void rebuildMix (const lp::song::Song& song, const std::vector<TrackInfo>& tracks)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        juce::AudioBuffer<float> mix;
        for (auto& t : tracks)
        {
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (t.stem));
            if (rd == nullptr) continue;
            const int n = (int) rd->lengthInSamples;
            if (mix.getNumSamples() < n) mix.setSize (2, n, true, true);
            juce::AudioBuffer<float> b (2, n);
            rd->read (&b, 0, n, 0, true, true);
            for (int ch = 0; ch < 2; ++ch) mix.addFrom (ch, 0, b, ch, 0, n);
        }
        if (mix.getNumSamples() == 0) return;
        lp::Limiter lim;
        lim.prepare (currentRs.sampleRate, -1.0f);
        lim.process (mix.getWritePointer (0), mix.getWritePointer (1), mix.getNumSamples(), song.playbackMakeupDb);
        writeStem (currentFolder.getChildFile (song.title + " - full mix.wav"), mix, currentRs.sampleRate);
    }

    // a track's info, with what happened to its key
    TrackInfo info (const lp::song::Part& p, const juce::File& stem, const lp::song::Song& song) const
    {
        auto t = trackInfo (p, stem);
        if (p.kind == lp::song::PartKind::Loop)
            if (const auto* e = library.find (p.samplePath); e != nullptr && e->loop != lp::song::LoopKind::Drums
                                                                && e->loop != lp::song::LoopKind::Perc && e->loop != lp::song::LoopKind::FX)
            {
                const juce::String songKey = juce::String (lp::noteName (song.key)) + (song.minor ? " minor" : " major");
                const int tune = p.autoTune;
                // spelled out ("A# minor", not "A#m", which reads as major once it's in capitals)
                juce::String from = e->key >= 0 ? juce::String (lp::noteName (e->key)) + (e->minor ? " minor" : " major") : juce::String ("its own key");
                t.keyText = tune == 0 ? "in " + songKey + " already"
                                      : from + " to " + songKey + ", " + (tune > 0 ? "up " : "down ") + juce::String (std::abs (tune)) + " st";
            }
        return t;
    }

public:
    // a sample's name as people read it: "CK_118_pluck_arp_01_Asmin" -> "CK 118 pluck arp 01 · A# minor"
    // (sample makers write a sharp as "s": Asmin = A# minor, Fsmaj = F# major)
    static juce::String niceName (const juce::String& raw)
    {
        auto words = juce::StringArray::fromTokens (raw.replaceCharacters ("_-", "  "), " ", "");
        words.removeEmptyStrings();
        for (int i = 0; i < words.size(); ++i)
        {
            const auto w = words[i];
            const auto lw = w.toLowerCase();
            if (w.isEmpty() || juce::String ("ABCDEFG").indexOfChar (juce::CharacterFunctions::toUpperCase (w[0])) < 0) continue;
            juce::String rest = lw.substring (1), acc;
            if (rest.startsWith ("#")) { acc = "#"; rest = rest.substring (1); }
            else if (rest.startsWith ("s") && ! rest.startsWith ("sus")) { acc = "#"; rest = rest.substring (1); }
            else if (rest.startsWith ("b") && rest != "b") { acc = "b"; rest = rest.substring (1); }
            juce::String quality;
            if (rest == "maj" || rest == "major") quality = " major";
            else if (rest == "min" || rest == "minor" || rest == "m") quality = " minor";
            else if (! (rest.isEmpty() && i == words.size() - 1 && w.length() <= 2)) continue; // not a key ("bass", "arp"...)
            words.set (i, juce::String::fromUTF8 ("\xc2\xb7 ") + w.substring (0, 1).toUpperCase() + acc + quality);
        }
        return words.joinIntoString (" ");
    }
    // the source line with the sample's name made readable
    static juce::String niceSource (const juce::String& source)
    {
        const int colon = source.indexOf (": ");
        if (colon < 0) return source;
        return source.substring (0, colon + 2) + niceName (source.substring (colon + 2));
    }
private:

    // where a sound came from, as shown in the studio ("splice: ...", "wavs: ...", "folder: ...")
    static juce::String sourceLabel (const juce::String& path)
    {
        switch (lp::song::Library::sourceOf (path))
        {
            case lp::song::Library::Source::Splice: return "splice: ";
            case lp::song::Library::Source::Wavs:   return "wavs: ";
            default:                                return "folder: ";
        }
    }
    static juce::String kitLabel (const lp::song::LibraryPicks& picks)
    {
        return picks.drums.empty() ? juce::String ("splice: ") : sourceLabel (picks.drums.begin()->second);
    }
    static bool isLibrarySource (const juce::String& s)
    {
        return s.startsWith ("splice") || s.startsWith ("wavs") || s.startsWith ("folder") || s.startsWith ("library");
    }

    static TrackInfo trackInfo (const lp::song::Part& p, const juce::File& stem)
    {
        TrackInfo t;
        t.name = p.name;
        t.locked = p.locked;
        t.silent = p.silent;
        for (auto& c : p.moved)
        {
            // (a moved clip shows where it plays now, with its own silent stretches)
            t.silent.remove ((int) std::round (c.dst0), (int) std::round (c.dst1));
            for (auto [a, b] : c.mask)
            {
                const double x = std::max (c.dst0, a - c.src0 + c.dst0), y = std::min (c.dst1, b - c.src0 + c.dst0);
                if (y > x) t.silent.add ((int) std::round (x), (int) std::round (y));
            }
        }

        t.splitTicks = p.splitTicks;
        t.colour = p.colour;
        t.folder = p.group;
        t.midi = p.midi;
        t.source = p.source;
        t.remix = p.remix;
        t.stem = stem;
        t.pitch = p.pitchSemis;
        t.reversed = p.reversed;
        t.canReverse = p.kind == lp::song::PartKind::Loop || (p.kind == lp::song::PartKind::Drums && isLibrarySource (p.source));
        t.canSwap = ! (p.kind == lp::song::PartKind::Loop && p.candidates.size() <= 1); // a loop needs another one to swap to
        t.candidates = p.candidates.size();
        t.candidate = p.candidate;
        t.sample = isLibrarySource (p.source);
        {
            const auto lower = juce::String (p.name).toLowerCase() + " " + p.source.toLowerCase();
            t.vocal = p.vocal.on || lower.contains ("vocal") || lower.contains ("vox") || lower.contains ("chop");
        }
        t.tunable = p.tune.source.isNotEmpty();
        const juce::String n (p.name);
        if (p.kind == lp::song::PartKind::Drums || p.kind == lp::song::PartKind::Fx || n.contains ("drum") || n == "percussion") t.group = 4;
        else if (p.kind == lp::song::PartKind::Bass || n.contains ("bass"))                t.group = 3;
        else if (n == "keys" || n == "guitar" || n == "pad" || n == "strings" || n == "loop" || p.kind == lp::song::PartKind::Chords || p.kind == lp::song::PartKind::Pad)
            t.group = 1;
        else t.group = 2;
        // its own effects to start with, like a mixer would set them
        const juce::String nm (p.name);
        if (p.kind == lp::song::PartKind::Fx)                 { t.space = 0.25f; }
        else if (nm == "vocal")                               { t.space = 0.32f; t.echo = 0.16f; t.warmth = 0.1f; }
        else if (nm == "pad" || p.kind == lp::song::PartKind::Pad) { t.space = 0.4f; t.warmth = 0.15f; }
        else if (t.group == 4)                                { t.space = nm == "percussion" ? 0.14f : 0.06f; t.echo = nm == "percussion" ? 0.06f : 0.0f; }
        else if (t.group == 3)                                { t.warmth = 0.12f; }
        else if (nm == "bells" || nm == "pluck" || nm == "lead" || p.kind == lp::song::PartKind::Melody)
                                                              { t.space = 0.24f; t.echo = 0.12f; t.warmth = 0.1f; }
        else                                                  { t.space = 0.2f; t.echo = 0.05f; t.warmth = 0.12f; }
        t.samplePath = p.samplePath;
        t.loopBars = p.loopBars;
        t.regionStart = p.regionStart;
        t.regionBars = p.regionBars;
        t.isLoop = p.kind == lp::song::PartKind::Loop;
        t.grains = { p.grainAmount, p.grainSizeMs, p.grainChaos, p.grainPosition, p.grainRate };
        return t;
    }

    // adds a track: a loop of one kind from your library, in tempo and in key, placed where that kind fits
    std::array<int, 3> pendingFlip { 0, 0, 2 };
    // flipSections > 0: a flipped sample over those sections only (else the loop as it is, where a producer would put it)
    void applyResound (int tr)
    {
        std::pair<juce::String, bool> req;
        std::pair<int, int> range { -1, 0 };
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            req = pendingResound[tr];
            if (auto r = pendingResoundRange.find (tr); r != pendingResoundRange.end()) range = r->second;
            song = current;
            tracks = status.tracks;
        }
        // tr -1: a new part, written here on the song's chords (always in key); else that track's notes
        const bool fromChords = tr < 0;
        if (! fromChords && (tr >= (int) song.parts.size() || tr >= (int) tracks.size())) return;
        using PK = lp::song::PartKind;
        lp::song::Part blank;
        blank.name = "your chords";
        blank.kind = PK::Melody;
        const auto& was = fromChords ? blank : song.parts[(size_t) tr];
        auto say = [this] (const juce::String& m)
        {
            const juce::ScopedLock sl (lock);
            status.message = status.notice = m;
            status.noticeAt = juce::Time::getMillisecondCounter();
        };
        // its notes: the ones it plays (a part Loopwright wrote), or read out of its audio (a loop)
        std::vector<lp::song::Note> notes;
        const bool written = fromChords || (! was.notes.empty() && was.kind != PK::Drums && was.kind != PK::Loop && was.kind != PK::Fx);
        // (only the sections picked are listened to: much quicker than the whole song)
        double fromBeat = 0.0, toBeat = song.totalBars() * 4.0;
        if (range.first >= 0 && range.second > 0 && range.first < (int) song.sections.size())
        {
            const auto& a = song.sections[(size_t) range.first];
            const auto& b = song.sections[(size_t) juce::jlimit (0, (int) song.sections.size() - 1, range.first + range.second - 1)];
            fromBeat = a.startBar * 4.0; toBeat = (b.startBar + b.bars) * 4.0;
        }
        if (fromChords) notes = partOnChords (req.first, song, songChords (song, tracks), fromBeat, toBeat);
        else if (written) notes = was.notes;
        else
        {
            say ("listening to the notes in " + juce::String (was.name) + "...");
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (tracks[(size_t) tr].stem));
            if (rd == nullptr) { say ("couldn't read " + juce::String (was.name)); return; }
            const double secPerBeat = 60.0 / song.bpm;
            const juce::int64 start = (juce::int64) (fromBeat * secPerBeat * rd->sampleRate);
            const int len = (int) juce::jlimit<juce::int64> (0, rd->lengthInSamples - start, (juce::int64) ((toBeat - fromBeat + 1.0) * secPerBeat * rd->sampleRate));
            juce::AudioBuffer<float> b (2, std::max (1, len));
            b.clear();
            rd->read (&b, 0, len, start, true, true);
            std::vector<float> mono ((size_t) len);
            for (int i = 0; i < len; ++i) mono[(size_t) i] = 0.5f * (b.getSample (0, i) + b.getSample (1, i));
            lp::song::transcribe::Options o;
            o.bpm = song.bpm; o.key = song.key; o.minor = song.minor;
            const juce::String nm (was.name);
            if (was.kind == PK::Bass || nm.containsIgnoreCase ("bass") || nm == "808") { o.lowest = 24; o.highest = 64; o.maxVoices = 1; }
            // one voice (a vocal, a hum, a lead line): its melody, followed note by note. Else every note it plays.
            const bool bassLine = was.kind == PK::Bass || nm.containsIgnoreCase ("bass") || nm == "808";
            const bool oneVoice = ! bassLine && (nm.startsWith ("vocal (") || was.tune.source.isNotEmpty()
                               || [&nm] { for (auto* w : { "vocal", "voice", "vox", "hum", "sing", "lead", "flute", "sax", "trumpet", "whistle" })
                                              if (nm.containsIgnoreCase (w)) return true; return false; }());
            if (oneVoice) { o.lowest = 36; o.highest = 96; }
            notes = oneVoice ? lp::song::transcribe::melodyOf (mono.data(), len, rd->sampleRate, o)
                             : lp::song::transcribe::notesOf (mono.data(), len, rd->sampleRate, o);
            for (auto& n : notes) n.beat += fromBeat; // (back to the song's time)
        }
        if (range.first >= 0 && range.second > 0 && range.second < (int) song.sections.size() && range.first < (int) song.sections.size())
        {
            // only the sections picked
            const auto& a = song.sections[(size_t) range.first];
            const auto& b = song.sections[(size_t) juce::jlimit (0, (int) song.sections.size() - 1, range.first + range.second - 1)];
            const double from = a.startBar * 4.0, to = (b.startBar + b.bars) * 4.0;
            notes.erase (std::remove_if (notes.begin(), notes.end(), [&] (const lp::song::Note& n) { return n.beat < from - 1e-6 || n.beat >= to - 1e-6; }), notes.end());
            for (auto& n : notes) n.length = std::min (n.length, to - n.beat);
        }
        if (notes.empty() && fromChords) { say ("couldn't read the song's chords there"); return; }
        if (notes.empty()) { say ("couldn't hear any notes in " + juce::String (was.name) + (range.first >= 0 ? " there" : "") + " (drums and noise have none)"); return; }
        // the sound: the one-shots in your library whose names match your words best, and that play one steady note
        say ("finding a sound for \"" + req.first + "\"...");
        const auto shots = oneShotsFor (req.first, 6);
        lp::song::Part part;
        part.kind = PK::Melody;
        part.notes = notes;
        const bool fromLibrary = ! shots.isEmpty();
        if (fromLibrary)
        {
            part.resound = true;
            part.candidates = shots;
            part.samplePath = part.candidates[0];
        }
        else
        {
            // nothing in your library fits the words: one of Loopwright's own sounds that does
            using S = lp::SoundId;
            const auto& w = req.first;
            auto has = [&w] (std::initializer_list<const char*> l) { for (auto* x : l) if (w.containsIgnoreCase (x)) return true; return false; };
            part.sound = has ({ "rhodes", "electric piano", "epiano" }) ? S::Rhodes : has ({ "piano", "keys" }) ? S::FeltPiano
                       : has ({ "organ" }) ? S::Organ : has ({ "string", "violin" }) ? S::Strings : has ({ "cello" }) ? S::Cello
                       : has ({ "choir", "vocal", "voice" }) ? S::Choir : has ({ "harp" }) ? S::Harp : has ({ "kalimba" }) ? S::Kalimba
                       : has ({ "marimba" }) ? S::Marimba : has ({ "vibe", "vibraphone" }) ? S::Vibes : has ({ "bell", "celesta", "music box" }) ? S::Celesta
                       : has ({ "flute", "ocarina", "woodwind" }) ? S::Ocarina : has ({ "guitar", "nylon" }) ? S::Nylon
                       : has ({ "melodica", "accordion" }) ? S::Melodica : has ({ "glass", "shimmer", "sparkle", "bright", "vibrant" }) ? S::Glass
                       : S::Vapor; // (synth, pad, dreamy...)
        }
        juce::String nm = req.first.trim();
        for (auto* lead : { "create ", "make ", "a ", "an " }) if (nm.startsWithIgnoreCase (lead)) nm = nm.substring ((int) strlen (lead)).trim();
        if (nm.length() > 24) nm = nm.substring (0, 22).trim() + "..";
        part.name = (nm.isEmpty() ? juce::String ("new sound") : nm).toStdString();
        part.source = fromLibrary ? sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension()
                                  : juce::String ("loopwright: ") + lp::profileFor (part.sound).name;
        part.remix = fromChords ? juce::String ("a new part on the song's chords, played on this sound")
                                : "the notes of " + juce::String (was.name) + (written ? "" : " (read from its audio)") + ", played on this sound";
        part.mixDb = was.mixDb;
        part.silent = was.silent; part.barFrom = was.barFrom; part.splitTicks = was.splitTicks;
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int at = req.second ? tr : (int) song.parts.size();
        if (! req.second && (int) song.parts.size() >= StudioPlayer::maxTracks) { say ("the song is full: remove a track first"); return; }
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (at + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (sound " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        if (req.second) song.parts[(size_t) tr] = part; else song.parts.push_back (part);
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        if (req.second) status.tracks[(size_t) tr] = info (part, stem, song);
        else status.tracks.push_back (info (part, stem, song));
        status.message = status.notice = (fromChords ? juce::String ("a new part on your chords") : juce::String (was.name)) + " now plays on "
                       + (fromLibrary ? juce::File (part.samplePath).getFileNameWithoutExtension() : juce::String (lp::profileFor (part.sound).name))
                       + " (" + juce::String ((int) notes.size()) + " notes)";
        status.noticeAt = juce::Time::getMillisecondCounter();
        ++status.version;
        saveSession();
    }

    // a new part on the song's chords, in the way the words ask: held chords (pad, keys, strings), an arpeggio
    // (pluck, arp, bell, and by default), a melody (lead), or the roots (bass). Every note is a chord tone: in key.
    static std::vector<lp::song::Note> partOnChords (const juce::String& words, const lp::song::Song& song,
                                                     const std::vector<lp::song::chords::Chord>& chords, double fromBeat, double toBeat)
    {
        std::vector<lp::song::Note> out;
        auto has = [&words] (std::initializer_list<const char*> l) { for (auto* x : l) if (words.containsIgnoreCase (x)) return true; return false; };
        const int style = has ({ "bass", "808", "sub" }) ? 3 : has ({ "lead", "melody", "hook", "topline" }) ? 2
                        : has ({ "pad", "keys", "piano", "chord", "string", "organ", "rhodes", "choir", "ambient" }) ? 0 : 1;
        if (style == 2)
        {
            juce::String where;
            for (auto n : lp::song::hook::write (song, chords, (juce::uint32) words.hashCode(), false, where))
                if (n.beat >= fromBeat - 1e-6 && n.beat < toBeat - 1e-6) out.push_back (n);
            return out;
        }
        auto tones = [] (const lp::song::chords::Chord& c)
        {
            std::vector<int> t { 0, c.minor || c.dim ? 3 : 4, c.dim ? 6 : 7 };
            if (c.seventh) t.push_back (c.sevenInterval);
            return t;
        };
        // runs of the same chord (each slot is 2 beats)
        const int s0 = std::max (0, (int) std::floor (fromBeat / 2.0)), s1 = std::min ((int) chords.size(), (int) std::ceil (toBeat / 2.0));
        for (int s = s0; s < s1;)
        {
            int e = s + 1;
            const auto& c = chords[(size_t) s];
            while (e < s1 && chords[(size_t) e].valid == c.valid && chords[(size_t) e].root == c.root && chords[(size_t) e].minor == c.minor) ++e;
            if (c.valid)
            {
                const double b0 = s * 2.0, b1 = e * 2.0;
                const auto t = tones (c);
                if (style == 0)
                {
                    // held: the chord around middle C, its root low enough to sit under the rest
                    int root = 48 + c.root;
                    if (root < 52) root += 12;
                    for (int iv : t) out.push_back ({ b0, b1 - b0 - 0.05, root + iv, 0.7f });
                }
                else if (style == 3)
                {
                    const int root = 36 + c.root;
                    for (double b = b0; b < b1 - 1e-6; b += 1.0) out.push_back ({ b, 0.9, root, (std::fmod (b, 4.0) < 0.01) ? 0.95f : 0.75f });
                }
                else
                {
                    // an arpeggio in 8ths: up through the chord and its octave, and back
                    const int root = 60 + c.root - (c.root > 7 ? 12 : 0);
                    std::vector<int> up;
                    for (int iv : t) up.push_back (root + iv);
                    up.push_back (root + 12);
                    std::vector<int> pat (up);
                    for (int k = (int) up.size() - 2; k > 0; --k) pat.push_back (up[(size_t) k]);
                    int k = 0;
                    for (double b = b0; b < b1 - 1e-6; b += 0.5, ++k)
                        out.push_back ({ b, 0.45, pat[(size_t) (k % (int) pat.size())], (std::fmod (b, 1.0) < 0.01) ? 0.9f : 0.7f });
                }
            }
            s = e;
        }
        return out;
    }

    // the loop kinds a word points to ("synth" -> synth, lead, pluck, pad)
    static std::vector<lp::song::LoopKind> kindsInWords (const juce::String& w)
    {
        using LK = lp::song::LoopKind;
        std::vector<LK> k;
        auto has = [&w] (std::initializer_list<const char*> l) { for (auto* x : l) if (w.containsIgnoreCase (x)) return true; return false; };
        if (has ({ "synth", "analog", "saw", "supersaw" })) for (LK x : { LK::Synth, LK::Lead, LK::Pluck, LK::Pad }) k.push_back (x);
        if (has ({ "lead" })) k.push_back (LK::Lead);
        if (has ({ "pluck", "arp" })) k.push_back (LK::Pluck);
        if (has ({ "pad", "ambient", "atmos" })) k.push_back (LK::Pad);
        if (has ({ "key", "piano", "rhodes", "organ", "epiano" })) k.push_back (LK::Keys);
        if (has ({ "guitar", "gtr" })) k.push_back (LK::Guitar);
        if (has ({ "bass", "808", "sub" })) k.push_back (LK::Bass);
        if (has ({ "string", "violin", "cello", "orchestra" })) k.push_back (LK::Strings);
        if (has ({ "brass", "horn", "trumpet", "sax" })) k.push_back (LK::Brass);
        if (has ({ "flute", "woodwind", "clarinet" })) k.push_back (LK::Woodwind);
        if (has ({ "bell", "kalimba", "mallet", "marimba", "vibraphone" })) k.push_back (LK::Mallet);
        if (has ({ "vocal", "vox", "choir", "voice" })) k.push_back (LK::Vocal);
        return k;
    }

    // words to look for in a sample's name or pack, for what you typed (a few synonyms for how it should feel)
    static juce::StringArray searchWords (const juce::String& typed)
    {
        juce::StringArray out;
        static const std::map<juce::String, juce::StringArray> feel {
            { "vibrant", { "bright", "vibrant", "shimmer", "sparkle", "glow" } }, { "colorful", { "bright", "color", "colour", "prism", "rainbow" } },
            { "colourful", { "bright", "color", "colour", "prism" } }, { "bright", { "bright", "shine", "sparkle" } },
            { "dark", { "dark", "night", "moody", "shadow" } }, { "warm", { "warm", "analog", "vintage", "soft" } },
            { "dreamy", { "dream", "ethereal", "airy", "float" } }, { "sad", { "sad", "melancholy", "emotional", "minor" } },
            { "happy", { "happy", "bright", "sunny", "uplift" } }, { "lofi", { "lofi", "lo-fi", "dusty", "vinyl", "tape" } },
            { "lo-fi", { "lofi", "lo-fi", "dusty", "vinyl", "tape" } }, { "hard", { "hard", "aggressive", "dirty", "distort" } },
            { "smooth", { "smooth", "soft", "silk", "mellow" } }, { "retro", { "retro", "80s", "vintage", "analog" } } };
        juce::StringArray tokens;
        tokens.addTokens (typed.toLowerCase(), " ,.-/", "");
        tokens.removeEmptyStrings();
        static const juce::StringArray skip { "a", "an", "the", "create", "make", "some", "with", "and", "of", "for", "me", "please", "layer", "sound", "that" };
        for (auto& t : tokens)
        {
            if (skip.contains (t)) continue;
            out.addIfNotAlreadyThere (t);
            if (auto f = feel.find (t); f != feel.end()) for (auto& x : f->second) out.addIfNotAlreadyThere (x);
        }
        return out;
    }

    // words: "create" (a loop matching them, following the song's chords); else flipSections > 0: a flip
    void addInstrument (lp::song::LoopKind kind, int flipFirst = 0, int flipSections = 0, int flipAmount = 2, juce::String words = {})
    {
        using LK = lp::song::LoopKind;
        lp::song::Song song;
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            song = current;
        }
        // favour packs already in the song (same vibe), then the genre, shuffled so adding twice gives something new
        juce::StringArray packsInSong;
        for (auto& p : song.parts)
            if (const auto* e = library.find (p.samplePath)) packsInSong.addIfNotAlreadyThere (e->pack);
        const auto styleBit = 1u << (int) song.style;
        juce::Random rng;
        std::vector<std::pair<float, const lp::song::LibraryEntry*>> pool;
        refreshUsable();
        const bool create = words.isNotEmpty();
        if (create)
        {
            // every melodic loop that fits the tempo, scored by how well its name matches what you typed
            auto wanted = kindsInWords (words);
            if (kind != LK::None && kind != LK::Other) wanted.push_back (kind);
            const auto look = searchWords (words);
            for (int k = 1; k < lp::song::kNumLoopKinds; ++k)
            {
                const LK lk = (LK) k;
                if (lk == LK::Drums || lk == LK::Perc || lk == LK::FX) continue;
                const bool kindOk = wanted.empty() || std::find (wanted.begin(), wanted.end(), lk) != wanted.end();
                if (! kindOk) continue;
                for (auto* e : usableLib.loopsOfKind (lk, song.bpm))
                {
                    bool used = false;
                    for (auto& p : song.parts) used = used || p.samplePath == e->path;
                    if (used) continue;
                    const auto name = (e->path + " " + e->pack).toLowerCase();
                    float score = rng.nextFloat() * 1.5f + ((e->styles & styleBit) ? 1.0f : 0.0f);
                    for (auto& w : look) if (w.length() > 2 && name.contains (w)) score += 4.0f;
                    if (! wanted.empty() && wanted.front() == lk) score += 2.0f; // (the kind you named first)
                    pool.push_back ({ score, e });
                }
            }
        }
        else
        for (auto* e : usableLib.loopsOfKind (kind, song.bpm))
        {
            bool used = false;
            for (auto& p : song.parts) used = used || p.samplePath == e->path;
            if (used) continue;
            pool.push_back ({ (packsInSong.contains (e->pack) ? 2.5f : 0.0f) + ((e->styles & styleBit) ? 1.5f : 0.0f) + rng.nextFloat() * 2.0f, e });
        }
        std::sort (pool.begin(), pool.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        const bool tonal = create || (kind != LK::Drums && kind != LK::Perc && kind != LK::FX);
        lp::song::Part part;
        part.name = lp::song::loopKindName (kind);
        part.kind = lp::song::PartKind::Loop;
        int bars = 0;
        struct Found { const lp::song::LibraryEntry* e; int bars, tune; float like; };
        std::vector<Found> found;
        for (size_t i = 0; i < pool.size() && i < 40 && found.size() < 8; ++i)
        {
            const auto* e = pool[i].second;
            const int b = songBars (e->path, e->bpm, song.bpm);
            if (b <= 0) continue;
            const int tune = tonal ? tuneFor (e->path, song.key, song.minor) : 0;
            if (tune == 99) continue;
            found.push_back ({ e, b, tune, soundsLike (e->path, currentRef, currentTarget.wish) });
        }
        // the ones that sound most like your reference first (what you typed decides, when you typed something)
        if (! create)
            std::stable_sort (found.begin(), found.end(), [] (const Found& a, const Found& b)
                { return a.like * 3.0f - (float) std::abs (a.tune) * 0.35f > b.like * 3.0f - (float) std::abs (b.tune) * 0.35f; });
        for (size_t i = 0; i < found.size() && i < 5; ++i)
        {
            if (i == 0) bars = found[i].bars;
            part.candidates.add (found[i].e->path);
            part.candidateTunes.add (found[i].tune);
        }
        if (part.candidates.isEmpty())
        {
            const juce::ScopedLock sl (lock);
            status.message = create ? "nothing in your library matches \"" + words + "\" at this tempo: try other words, or flip a sample"
                                    : juce::String ("no ") + part.name + " loops in your library fit this song's key and tempo";
            status.notice = status.message;
            status.noticeAt = juce::Time::getMillisecondCounter();
            return;
        }
        part.samplePath = part.candidates[0];
        part.autoTune = part.candidateTunes[0];
        part.loopBars = bars;
        const bool flip = flipSections > 0 && ! create;
        std::vector<std::string> where { "verse", "chorus" };
        if (create && flipSections > 0)
        {
            // over the sections you picked, following the song's chords: each half bar the sample moves to its chord
            const int a = juce::jlimit (0, (int) song.sections.size() - 1, flipFirst);
            const int b = juce::jlimit (a + 1, (int) song.sections.size(), flipFirst + flipSections);
            const int from = song.sections[(size_t) a].startBar, to = song.sections[(size_t) b - 1].startBar + song.sections[(size_t) b - 1].bars;
            for (int bb = from; bb < to; bb += bars) part.loopStartBars.push_back (bb);
            ensureBarSrc (part, song.totalBars());
            for (int bb = 0; bb < (int) part.barSrc.size(); ++bb) if (bb < from || bb >= to) part.barSrc[(size_t) bb] = -1;
            std::vector<TrackInfo> tracks;
            { const juce::ScopedLock sl (lock); tracks = status.tracks; }
            const auto chords = songChords (song, tracks);
            for (int s = from * 2; s < to * 2 && s < (int) chords.size(); ++s)
            {
                if (! chords[(size_t) s].valid) continue;
                int d = ((chords[(size_t) s].root - song.key) % 12 + 12) % 12;
                if (d > 6) d -= 12;
                if (d != 0) part.slotShift[s] = d;
            }
            juce::String nm = words.trim();
            for (auto* lead : { "create ", "make ", "a ", "an " }) if (nm.startsWithIgnoreCase (lead)) nm = nm.substring ((int) strlen (lead)).trim();
            if (nm.length() > 28) nm = nm.substring (0, 26).trim() + "..";
            part.name = nm.isEmpty() ? std::string ("layer") : nm.toStdString();
            where.clear();
        }
        else if (flip)
        {
            // over the sections you picked, the loop repeated
            where.clear();
            const int a = juce::jlimit (0, (int) song.sections.size() - 1, flipFirst);
            const int b = juce::jlimit (a + 1, (int) song.sections.size(), flipFirst + flipSections);
            const int from = song.sections[(size_t) a].startBar, to = song.sections[(size_t) b - 1].startBar + song.sections[(size_t) b - 1].bars;
            for (int bb = from; bb < to; bb += bars) part.loopStartBars.push_back (bb);
            // (a loop longer than what's left still plays its first bars, then stops at the end of the stretch)
            ensureBarSrc (part, song.totalBars());
            for (int bb = 0; bb < (int) part.barSrc.size(); ++bb) if (bb < from || bb >= to) part.barSrc[(size_t) bb] = -1;
            juce::Random r;
            part.flipSeed = (juce::uint32) r.nextInt (0x7ffffff0) + 1u;
            part.flipAmount = flipAmount;
            part.name = "flip (" + std::string (lp::song::loopKindName (kind)) + ")";
        }
        else if (kind == LK::Pad)                            where = { "intro", "bridge", "outro" };
        else if (kind == LK::FX)                        where = { "pre-chorus" };
        else if (kind == LK::Perc || kind == LK::Drums) where = { "pre-chorus", "chorus" };
        else if (kind == LK::Vocal)                     where = { "chorus", "bridge" };
        for (auto& sec : song.sections)
            for (auto& want : where)
                if (sec.name.rfind (want, 0) == 0)
                    for (int b = sec.startBar; b + bars <= sec.startBar + sec.bars; b += bars)
                        part.loopStartBars.push_back (b);
        if (part.loopStartBars.empty())
            for (int b = 0; b + bars <= song.totalBars(); b += bars) part.loopStartBars.push_back (b);
        part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
        part.remix = remixText (part, 0.0, song) + (create ? " (follows the song's chords)" : flip ? " (flipped: chopped and re-ordered)" : " (added by you)");
        saveFeatures();
        song.parts.push_back (part);
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int tr = (int) song.parts.size() - 1;
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (added " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.push_back (info (part, stem, song));
        status.message = "added " + juce::String (part.name) + ": " + juce::File (part.samplePath).getFileNameWithoutExtension();
        ++status.version;
        saveSession();
    }

public:
    // one section made different: 0 hit harder, 1 breakdown (no drums or bass, filtered), 2 build into the next section
    void varySection (int section, int how)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingVary = { section, how };
            edits.push_back ({ section, EditOp::Section });
            status.editing = true;
        }
        startIfNeeded();
    }
private:
    std::pair<int, int> pendingVary { -1, 0 };

    // a loop placed as whole repeats gets a bar-by-bar plan (so single bars can be changed)
    static void ensureBarSrc (lp::song::Part& p, int totalBars)
    {
        if (! p.barSrc.empty() || p.kind != lp::song::PartKind::Loop || p.loopBars <= 0) return;
        p.barSrc.assign ((size_t) totalBars, -1);
        for (int s0 : p.loopStartBars)
            for (int k = 0; k < p.loopBars && s0 + k < totalBars; ++k) p.barSrc[(size_t) (s0 + k)] = k;
    }

    void applyVary()
    {
        std::pair<int, int> req;
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            req = pendingVary;
            song = current; tracks = status.tracks;
        }
        if (req.first < 0 || req.first >= (int) song.sections.size()) return;
        using PK = lp::song::PartKind;
        auto& sec = song.sections[(size_t) req.first];
        const int a = sec.startBar, b = sec.startBar + sec.bars, total = song.totalBars();
        const double A = a * 4.0, B = b * 4.0;
        std::vector<bool> changed (song.parts.size(), false);
        auto lower = [] (const std::string& n) { return juce::String (n).toLowerCase(); };
        juce::String what;
        for (size_t i = 0; i < song.parts.size(); ++i)
        {
            auto& p = song.parts[i];
            const auto nm = lower (p.name);
            const bool drumsLike = p.kind == PK::Drums || nm.contains ("drum") || nm.contains ("perc");
            const bool bassLike = p.kind == PK::Bass || nm.contains ("bass") || nm == "808";
            if (p.kind == PK::Fx || nm.contains ("transition")) continue;
            if (p.kind == PK::Loop) ensureBarSrc (p, total);
            if (req.second == 0)
            {
                // ---- hit harder: everything plays, wide open, a crash on the one and busier hats
                if (p.kind == PK::Loop && ! p.barSrc.empty() && p.loopBars > 0)
                {
                    for (int x = a; x < b && x < (int) p.barSrc.size(); ++x)
                        if (p.barSrc[(size_t) x] < 0) { p.barSrc[(size_t) x] = (x - a) % p.loopBars; changed[i] = true; }
                    for (int x = a; x < b; ++x)
                        if (p.barFilter.erase (x) + p.chopBars.erase (x) > 0) changed[i] = true;
                }
                if (p.kind == PK::Drums)
                {
                    bool crash = false;
                    for (auto& n : p.notes) crash = crash || (n.pitch == 49 && std::abs (n.beat - A) < 0.01);
                    if (! crash) p.notes.push_back ({ A, 1.0, 49, 0.9f });
                    // hats on every 8th where there were none
                    std::set<long> hats;
                    for (auto& n : p.notes) if ((n.pitch == 42 || n.pitch == 46) && n.beat >= A && n.beat < B) hats.insert (std::lround (n.beat * 2.0));
                    for (double t = A; t < B; t += 0.5) if (! hats.count (std::lround (t * 2.0))) p.notes.push_back ({ t, 0.25, 42, std::fmod (t, 1.0) < 0.01 ? 0.75f : 0.55f });
                    for (auto& n : p.notes) if (n.beat >= A && n.beat < B) n.velocity = std::min (1.0f, n.velocity * 1.1f);
                    changed[i] = true;
                }
                else if (! p.notes.empty())
                {
                    for (auto& n : p.notes) if (n.beat >= A && n.beat < B) { n.velocity = std::min (1.0f, n.velocity * 1.12f); changed[i] = true; }
                }
                what = "hits harder";
            }
            else if (req.second == 1)
            {
                // ---- breakdown: the drums and bass drop out, the rest muffled, opening up again by the end
                if (drumsLike || bassLike)
                {
                    if (! p.barSrc.empty())
                        for (int x = a; x < b && x < (int) p.barSrc.size(); ++x) if (p.barSrc[(size_t) x] >= 0) { p.barSrc[(size_t) x] = -1; changed[i] = true; }
                    const auto n0 = p.notes.size();
                    p.notes.erase (std::remove_if (p.notes.begin(), p.notes.end(), [&] (const lp::song::Note& n) { return n.beat >= A && n.beat < B; }), p.notes.end());
                    changed[i] = changed[i] || p.notes.size() != n0;
                }
                else if (p.kind == PK::Loop && ! p.barSrc.empty())
                {
                    for (int x = a; x < b; ++x) p.barFilter[x] = 0.22f + 0.78f * (float) (x - a) / (float) std::max (1, b - a);
                    p.barFilter[b] = 1.0f;
                    changed[i] = true;
                }
                else if (! p.notes.empty())
                {
                    for (auto& n : p.notes) if (n.beat >= A && n.beat < B) { n.velocity *= 0.75f; changed[i] = true; }
                }
                what = "is a breakdown";
            }
            else
            {
                // ---- build into the next section: a snare roll that speeds up and gets louder, the music opening up,
                // and a beat of silence right before the next section hits
                const int buildBars = std::min (2, b - a);
                const double R = (b - buildBars) * 4.0;
                if (p.kind == PK::Drums)
                {
                    p.notes.erase (std::remove_if (p.notes.begin(), p.notes.end(), [&] (const lp::song::Note& n) { return n.beat >= B - 1.0 && n.beat < B; }), p.notes.end());
                    const double half = R + (B - 1.0 - R) * 0.5;
                    for (double t = R; t < B - 1.0 - 1e-6; t += (t < half ? 0.5 : 0.25))
                        p.notes.push_back ({ t, 0.2, 38, 0.45f + 0.5f * (float) ((t - R) / std::max (1.0, B - 1.0 - R)) });
                    changed[i] = true;
                }
                else if (p.kind == PK::Loop && ! p.barSrc.empty())
                {
                    for (int x = b - buildBars; x < b; ++x) p.barFilter[x] = 0.35f + 0.65f * (float) (x - (b - buildBars)) / (float) buildBars;
                    p.barFilter[b] = 1.0f;
                    p.gapBars.insert (b - 1);
                    changed[i] = true;
                }
                else if (! p.notes.empty())
                {
                    const auto n0 = p.notes.size();
                    p.notes.erase (std::remove_if (p.notes.begin(), p.notes.end(), [&] (const lp::song::Note& n) { return n.beat >= B - 1.0 && n.beat < B; }), p.notes.end());
                    changed[i] = p.notes.size() != n0;
                }
                what = "builds into what comes next";
            }
            std::sort (p.notes.begin(), p.notes.end(), [] (const lp::song::Note& x, const lp::song::Note& y) { return x.beat < y.beat; });
        }
        if (req.second == 0) sec.energy = std::min (1.0f, sec.energy + 0.15f);
        if (req.second == 1) sec.energy = std::max (0.15f, sec.energy - 0.3f);
        int n = 0, done = 0;
        for (bool c : changed) n += c ? 1 : 0;
        for (size_t i = 0; i < song.parts.size() && ! threadShouldExit(); ++i)
        {
            if (! changed[i]) continue;
            {
                const juce::ScopedLock sl (lock);
                status.message = juce::String (sec.name) + ": recording " + juce::String (song.parts[i].name) + " (" + juce::String (++done) + " of " + juce::String (n) + ")...";
            }
            juce::AudioBuffer<float> buf;
            if (! lp::song::renderPart (song, song.parts[i], currentRs, buf, [this] { return threadShouldExit(); })) return;
            const auto stem = currentFolder.getChildFile ("stems").getChildFile (
                juce::String ((int) i + 1).paddedLeft ('0', 2) + " " + juce::String (song.parts[i].name) + " (edit " + juce::String (++editCounter) + ").wav");
            if (! writeStem (stem, buf, currentRs.sampleRate)) return;
            tracks[i] = info (song.parts[i], stem, song);
        }
        rebuildMix (song, tracks);
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks = tracks;
        status.message = juce::String (sec.name) + " " + what;
        ++status.version;
        saveSession();
    }

    void retempoSong()
    {
        lp::song::Song song;
        double bpm;
        {
            const juce::ScopedLock sl (lock);
            song = current;
            bpm = pendingBpm;
        }
        if (song.sections.empty() || bpm < 30.0 || std::abs (song.bpm - bpm) < 0.05) return;
        const double was = song.bpm;
        song.bpm = bpm;
        setStage (Stage::Rendering, 0.05f, "your DAW is at " + juce::String (bpm, bpm == std::round (bpm) ? 0 : 1) + " bpm: recording \"" + song.title + "\" at that tempo...");
        const auto sub = currentFolder.getChildFile ("tempo " + juce::String (bpm, 1) + " " + juce::String (++editCounter));
        lp::song::Rendered files;
        const bool ok = lp::song::render (song, currentRs, sub, files,
                                          [this] (float p) { const juce::ScopedLock sl (lock); status.progress = 0.05f + 0.9f * p; },
                                          [this] { return threadShouldExit(); });
        if (! ok) { setStage (Stage::Failed, 0.0f, "couldn't record the song at the new tempo"); return; }
        song.matchEqDb = files.matchEqDb; song.matchGainDb = files.matchGainDb;
        song.playbackMakeupDb = files.playbackMakeupDb; song.mixShaped = true;
        juce::File als;
        if (writeAbletonSet) als = writeAbletonSet (song, files);
        files.folder = currentFolder;
        files.mixAudio.reset();
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.clear();
        for (int i = 0; i < (int) song.parts.size(); ++i)
            status.tracks.push_back (info (song.parts[(size_t) i], files.stems[i], song));
        status.files = files;
        if (als.existsAsFile()) status.abletonSet = als;
        ++status.version;
        status.stage = Stage::Done;
        status.progress = 1.0f;
        status.message = "\"" + song.title + "\" is now at " + juce::String (bpm, bpm == std::round (bpm) ? 0 : 1) + " bpm (was " + juce::String (was, was == std::round (was) ? 0 : 1)
                       + "), same key: drag the tracks again for the new tempo";
        saveSession();
    }

    void applyArrange()
    {
        std::vector<lp::song::arrange::Item> plan;
        lp::song::Song old;
        {
            const juce::ScopedLock sl (lock);
            plan = pendingPlan;
            old = current;
        }
        if (plan.empty() || old.sections.empty()) return;
        auto song = lp::song::arrange::rebuild (old, plan);
        setStage (Stage::Rendering, 0.05f, "rebuilding \"" + song.title + "\" in its new shape...");
        const auto sub = currentFolder.getChildFile ("arrangement " + juce::String (++editCounter));
        lp::song::Rendered files;
        const bool ok = lp::song::render (song, currentRs, sub, files,
                                          [this] (float p) { const juce::ScopedLock sl (lock); status.progress = 0.05f + 0.9f * p; },
                                          [this] { return threadShouldExit(); });
        if (! ok) { setStage (Stage::Failed, 0.0f, "couldn't record the new arrangement"); return; }
        song.matchEqDb = files.matchEqDb; song.matchGainDb = files.matchGainDb;
        song.playbackMakeupDb = files.playbackMakeupDb; song.mixShaped = true;
        juce::File als;
        if (writeAbletonSet) als = writeAbletonSet (song, files);
        files.folder = currentFolder; // the same song (so your mixer and master stay), in its new shape
        files.mixAudio.reset();
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.clear();
        for (int i = 0; i < (int) song.parts.size(); ++i)
            status.tracks.push_back (info (song.parts[(size_t) i], files.stems[i], song));
        status.files = files;
        if (als.existsAsFile()) status.abletonSet = als;
        ++status.version;
        status.stage = Stage::Done;
        status.progress = 1.0f;
        status.message = "\"" + song.title + "\" rebuilt: " + juce::String (song.totalBars()) + " bars, " + juce::String ((int) song.sections.size()) + " sections";
        saveSession();
    }

    // A drum "one-shot" in the kit that is really a loop (a whole hat pattern, a full beat) would play the whole
    // loop at every hit of its row. Such a file is cut instead: its row plays one hit from it (the kick row a kick,
    // the hats a hat), and plays the loop's own pattern for that sound, so the grid shows what's in the loop.
    struct KitLoop { bool loop = false; std::map<int, juce::String> sounds; int common = 42; float commonShare = 0; std::vector<lp::song::Note> pattern; double beats = 0; };
    std::map<juce::String, KitLoop> kitLoops;      // by file (only used on the job's thread)
    std::map<juce::String, juce::String> cutFrom;  // a cut hit -> the loop it came from

    const KitLoop& kitLoopOf (const juce::String& path)
    {
        if (auto it = kitLoops.find (path); it != kitLoops.end()) return it->second;
        auto& k = kitLoops[path];
        const juce::File file (path);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (file));
        if (rd == nullptr || rd->sampleRate < 8000.0) return k;
        const double sr = rd->sampleRate, secs = (double) rd->lengthInSamples / sr;
        if (secs < 0.9 || secs > 40.0) return k; // a hit (a kick, a snare with its tail), or not a drum loop
        const int len = (int) rd->lengthInSamples;
        juce::AudioBuffer<float> b (2, len);
        b.clear();
        rd->read (&b, 0, len, 0, true, rd->numChannels > 1);
        if (rd->numChannels == 1) b.copyFrom (1, 0, b, 0, 0, len);
        const auto hits = lp::song::slice::findHits (b, sr);
        // one sound and its tail is a one-shot; hits spread over more than half a second are a loop
        if (hits.size() < 4 || (double) (hits.back().at - hits.front().at) / sr < 0.6) return k;
        k.loop = true;
        std::map<int, float> loudest;
        std::map<int, int> count;
        for (auto& h : hits) { loudest[h.cls] = std::max (loudest[h.cls], h.level); ++count[h.cls]; }
        int most = 0;
        for (auto& [c, n] : count) if (n > most) { most = n; k.common = c; }
        k.commonShare = (float) most / (float) hits.size();
        // each kind's sound: its loudest hit, up to the next one
        const auto dir = lp::appFolder().getChildFile ("kit cuts");
        dir.createDirectory();
        const auto tag = juce::String::toHexString (path.hashCode64()) + "-" + juce::String (len);
        for (auto& [cls, lv] : loudest)
        {
            size_t best = 0;
            for (size_t i = 0; i < hits.size(); ++i) if (hits[i].cls == cls && hits[i].level >= lv * 0.999f) { best = i; break; }
            const auto f = dir.getChildFile (file.getFileNameWithoutExtension().substring (0, 40) + " " + tag + " " + juce::String (cls) + ".wav");
            if (! f.existsAsFile())
            {
                const int a0 = hits[best].at;
                const int a1 = std::min ({ len, best + 1 < hits.size() ? hits[best + 1].at : len, a0 + (int) ((cls == 46 ? 0.9 : 0.6) * sr) });
                if (a1 - a0 < 64) continue;
                juce::AudioBuffer<float> one (2, a1 - a0);
                for (int ch = 0; ch < 2; ++ch) one.copyFrom (ch, 0, b, ch, a0, a1 - a0);
                const int fade = std::min ((a1 - a0) / 3, (int) (0.02 * sr));
                one.applyGainRamp (a1 - a0 - fade, fade, 1.0f, 0.0f);
                if (! writeStem (f, one, sr)) continue;
            }
            k.sounds[cls] = f.getFullPathName();
            cutFrom[f.getFullPathName()] = path;
        }
        // its pattern, if its tempo can be told (the name's, if it fits its length, else by ear)
        lp::song::LibraryEntry e;
        if (lp::song::Library::checkLabel (file, file.getParentDirectory(), e) && e.kind == lp::song::SampleKind::Loop && e.bpm > 0)
        {
            const double beats = std::round (secs * e.bpm / 240.0) * 4.0;
            if (beats >= 4.0 && beats <= 64.0)
            {
                k.beats = beats;
                for (auto& h : hits)
                {
                    double beat = (double) h.at / sr * e.bpm / 60.0;
                    const double q = std::round (beat * 4.0) / 4.0;
                    if (std::abs (beat - q) < 0.08) beat = q;
                    if (beat >= beats - 0.05) continue;
                    const float vel = juce::jlimit (0.2f, 1.0f, std::sqrt (h.level / std::max (1e-6f, loudest[h.cls])));
                    k.pattern.push_back ({ std::max (0.0, beat), 0.25, h.cls, vel });
                }
            }
        }
        return k;
    }

    // which of a cut loop's sounds a kit row plays (-1: none fits)
    static int cutKindFor (const KitLoop& k, int note, bool exact)
    {
        const int want = note == 36 ? 36 : (note == 38 || note == 39) ? 38 : note == 42 ? 42 : note == 46 ? 46 : 70;
        if (k.sounds.count (want)) return want;
        if (want == 42 && k.sounds.count (46)) return 46;
        if (want == 46 && k.sounds.count (42)) return 42;
        if (exact) return -1;
        return k.sounds.count (k.common) ? k.common : (k.sounds.empty() ? -1 : k.sounds.begin()->first);
    }

    // cuts every loop in the song's kit (see KitLoop); true if there were any
    bool cutKitLoops (lp::song::Song& song)
    {
        if (song.drumSamples.empty()) return false;
        bool any = false;
        std::map<int, std::pair<const KitLoop*, int>> rows; // row -> the loop and kind of hit whose pattern it plays
        std::set<std::pair<juce::String, int>> used;
        for (auto [note, path] : song.drumSamples)
        {
            if (note == 49) continue; // a crash rings: one hit is right
            const auto& k = kitLoopOf (path);
            if (! k.loop) continue;
            any = true;
            const int exact = cutKindFor (k, note, true), c = exact >= 0 ? exact : cutKindFor (k, note, false);
            if (c < 0) continue;
            song.drumSamples[note] = k.sounds.at (c);
            // its pattern: of the sound this row is for, or (a loop that is mostly one sound, like a hat loop) of that sound
            const bool fits = exact >= 0 || (c == k.common && k.commonShare >= 0.6f);
            if (fits && k.beats > 0 && used.insert ({ path, c }).second) rows[note] = { &k, c };
        }
        if (rows.empty()) return any;
        for (auto& part : song.parts)
        {
            if (part.kind != lp::song::PartKind::Drums || ! part.kit.empty()) continue;
            for (auto& [note, kc] : rows)
            {
                const auto& k = *kc.first;
                const int loopBars = std::max (1, (int) (k.beats / 4.0));
                std::set<int> bars; // where the song plays this row: the loop's pattern goes there instead
                for (auto& n : part.notes) if (n.pitch == note) bars.insert ((int) std::floor (n.beat / 4.0 + 1e-6));
                part.notes.erase (std::remove_if (part.notes.begin(), part.notes.end(), [note = note] (const lp::song::Note& n) { return n.pitch == note; }), part.notes.end());
                for (int bar : bars)
                {
                    int from = 0;
                    for (auto& sec : song.sections) if (bar >= sec.startBar && bar < sec.startBar + sec.bars) from = sec.startBar;
                    const double at = ((bar - from) % loopBars) * 4.0;
                    for (auto& pn : k.pattern)
                        if (pn.pitch == kc.second && pn.beat >= at && pn.beat < at + 4.0)
                            part.notes.push_back ({ bar * 4.0 + pn.beat - at, 0.25, note, pn.velocity });
                }
            }
            std::stable_sort (part.notes.begin(), part.notes.end(), [] (const lp::song::Note& a, const lp::song::Note& b) { return a.beat < b.beat; });
        }
        return any;
    }

    // a drum loop track becomes a drum track you can edit: every hit found in it, sorted into kick, snare,
    // hats and percussion, each with a sound cut from the loop itself (its own kit)
    void sliceDrums (int tr)
    {
        lp::song::Song song;
        juce::File stem;
        {
            const juce::ScopedLock sl (lock);
            if (tr < 0 || tr >= (int) current.parts.size() || current.parts[(size_t) tr].kind != lp::song::PartKind::Loop) return;
            song = current;
            stem = status.tracks[(size_t) tr].stem;
        }
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (stem));
        if (rd == nullptr) return;
        const double sr = rd->sampleRate;
        const int len = (int) rd->lengthInSamples;
        juce::AudioBuffer<float> b (2, len);
        rd->read (&b, 0, len, 0, true, true);
        auto hits = lp::song::slice::findHits (b, sr);
        if (hits.size() < 4) { const juce::ScopedLock sl (lock); status.message = "couldn't find clear hits in this loop"; return; }
        float peak = 0;
        for (auto& h : hits) peak = std::max (peak, h.level);
        // each kind's sound: its loudest clean hit (up to the next hit, at most 0.6 s), cut from the loop
        const auto dir = currentFolder.getChildFile ("slices");
        dir.createDirectory();
        std::map<int, juce::String> kit;
        std::map<int, float> loudest;
        for (auto& h : hits) loudest[h.cls] = std::max (loudest[h.cls], h.level);
        for (auto& [cls, lv] : loudest)
        {
            size_t best = 0;
            for (size_t i = 0; i < hits.size(); ++i) if (hits[i].cls == cls && hits[i].level >= lv * 0.999f) best = i;
            const int a0 = hits[best].at;
            const int a1 = std::min ({ len, best + 1 < hits.size() ? hits[best + 1].at : len, a0 + (int) (0.6 * sr) });
            juce::AudioBuffer<float> one (2, a1 - a0);
            for (int ch = 0; ch < 2; ++ch) one.copyFrom (ch, 0, b, ch, a0, a1 - a0);
            const int fade = std::min ((a1 - a0) / 3, (int) (0.02 * sr));
            one.applyGainRamp (a1 - a0 - fade, fade, 1.0f, 0.0f);
            const auto f = dir.getChildFile (juce::String (tr + 1) + " " + juce::String (song.parts[(size_t) tr].name) + " " + juce::String (cls) + " (" + juce::String (++editCounter) + ").wav");
            if (writeStem (f, one, sr)) kit[cls] = f.getFullPathName();
        }
        // the hits as notes, on the 16th grid (the song's groove puts the feel back)
        const double spb = sr * 60.0 / song.bpm;
        std::vector<lp::song::Note> notes;
        for (auto& h : hits)
        {
            double beat = h.at / spb;
            const double q = std::round (beat * 4.0) / 4.0;
            if (std::abs (beat - q) < 0.08) beat = q;
            const float vel = juce::jlimit (0.2f, 1.0f, std::sqrt (h.level / std::max (1e-6f, loudest[h.cls])));
            notes.push_back ({ beat, 0.25, h.cls, vel });
        }
        auto& part = song.parts[(size_t) tr];
        const auto loopName = juce::File (part.samplePath).getFileNameWithoutExtension();
        part.kind = lp::song::PartKind::Drums;
        part.kit = kit;
        part.notes = notes;
        part.samplePath = {};
        part.candidates.clear();
        part.autoTune = 0; part.regionStart = 0; part.regionBars = 0;
        part.barSrc.clear(); part.loopStartBars.clear();
        std::map<int, int> count;
        for (auto& h : hits) ++count[h.cls];
        part.source = "sliced: " + loopName;
        part.remix = "sliced into " + juce::String ((int) hits.size()) + " hits: " + juce::String (count[36]) + " kicks, "
                   + juce::String (count[38]) + " snares, " + juce::String (count[42] + count[46]) + " hats, " + juce::String (count[70]) + " other. edit them on the grid";
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const auto newStem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (sliced " + juce::String (++editCounter) + ").wav");
        if (! writeStem (newStem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks[(size_t) tr] = info (part, newStem, song);
        status.message = juce::String (part.name) + ": " + part.remix;
        ++status.version;
        saveSession();
    }

    void addTuned()
    {
        lp::song::Song song;
        juce::File vocal;
        bool hard;
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            song = current; vocal = pendingOwnVocal; hard = pendingTuneHard;
            pendingOwnVocal = juce::File();
        }
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (vocal));
        if (rd == nullptr) return;
        setStage (Stage::Done, 1.0f, "tuning your vocal to " + juce::String (lp::noteName (song.key)) + (song.minor ? " minor..." : " major..."));
        const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 600.0));
        juce::AudioBuffer<float> in (2, len);
        rd->read (&in, 0, len, 0, true, rd->numChannels > 1);
        if (rd->numChannels == 1) in.copyFrom (1, 0, in, 0, 0, len);
        double avg = 0.0;
        lp::song::VocalTune vt;
        vt.source = vocal.getFullPathName();
        vt.key = song.key; vt.scale = song.minor ? 1 : 0;
        vt.speed = hard ? 0.0f : 0.35f; vt.humanize = hard ? 0.0f : 0.45f; vt.amount = 1.0f;
        auto out = lp::song::tune::apply (in, rd->sampleRate, tuneSettings (vt), &avg);
        const auto dir = currentFolder.getChildFile ("vocals");
        dir.createDirectory();
        const auto tuned = dir.getChildFile (vocal.getFileNameWithoutExtension() + (hard ? " (tuned hard).wav" : " (tuned).wav"));
        if (! writeStem (tuned, out, rd->sampleRate)) return;
        lp::song::Part part;
        part.kind = lp::song::PartKind::Melody;
        part.name = hard ? "vocal (tuned hard)" : "vocal (tuned)";
        part.samplePath = tuned.getFullPathName();
        part.tune = vt;
        part.source = "your vocal: " + vocal.getFileNameWithoutExtension();
        part.remix = juce::String ("auto-tuned to ") + lp::noteName (song.key) + (song.minor ? " minor" : " major") + (hard ? ", hard" : ", natural")
                   + ": it was off by " + juce::String (juce::roundToInt (avg * 100.0)) + " cents on average. starts at bar 1";
        song.parts.push_back (part);
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int tr = (int) song.parts.size() - 1;
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + part.name + " (added " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.push_back (info (part, stem, song));
        status.message = "your vocal, tuned to the song, is a new track (" + part.remix + ")";
        ++status.version;
        saveSession();
    }

    void addSung()
    {
        lp::song::Song song;
        std::tuple<juce::File, juce::String, juce::String> what;
        bool isVocal = true, replace = false;
        juce::String sungSource;
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty()) return;
            song = current; what = pendingSung; isVocal = pendingSungIsVocal; sungSource = pendingSungSource; replace = pendingSungReplace;
        }
        const auto& [file, name, about] = what;
        if (! file.existsAsFile()) return;
        const std::string partName = ((isVocal ? "vocal (" : "layer (") + name + ")").toStdString(); // ("vocal (" and "layer (" play the file from bar 1)
        int existing = -1;
        if (replace)
            for (int i = 0; i < (int) song.parts.size(); ++i) if (song.parts[(size_t) i].name == partName) existing = i;
        if (existing < 0 && (int) song.parts.size() >= StudioPlayer::maxTracks) return;
        lp::song::Part part = existing >= 0 ? song.parts[(size_t) existing] : lp::song::Part();
        part.kind = lp::song::PartKind::Melody;
        part.name = partName;
        part.samplePath = file.getFullPathName();
        if (isVocal) part.tune.source = file.getFullPathName();     // Auto-tune starts from it, untouched
        part.tune.key = song.minor ? song.key : (song.key + 9) % 12;
        part.tune.scale = 1;
        part.source = sungSource + ": " + name;
        part.remix = about;
        if (existing >= 0) song.parts[(size_t) existing] = part; else song.parts.push_back (part);
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int tr = existing >= 0 ? existing : (int) song.parts.size() - 1;
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (added " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        if (existing >= 0 && existing < (int) status.tracks.size()) status.tracks[(size_t) existing] = info (part, stem, song);
        else status.tracks.push_back (info (part, stem, song));
        // a new vocal: its chain set up for it straight away (EQ, compression, de-ess, air), as Analyze does
        if (existing < 0 && isVocal) { edits.push_back ({ tr, EditOp::VocalAnalyze }); status.editing = true; }
        status.message = juce::String (part.name) + (existing >= 0 ? " has its new take"
                                                    : isVocal ? " is a new track: its Vocal chain and Auto-tune are on the Vocals tab" : " is a new track");
        ++status.version;
        saveSession();
    }

    static lp::song::tune::Settings tuneSettings (const lp::song::VocalTune& v)
    {
        lp::song::tune::Settings s;
        s.key = v.key; s.scale = v.scale; s.speed = v.speed; s.humanize = v.humanize; s.amount = v.amount; s.removed = v.removed;
        return s;
    }

    void add808()
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            song = current; tracks = status.tracks;
        }
        lp::song::Part part;
        part.kind = lp::song::PartKind::Bass;
        part.name = "808";
        part.variant = 1;
        const auto seed = currentSeed * 17u + (juce::uint32) song.parts.size();
        const auto bassLine = bassNotes (song, tracks);
        const bool followsLoop = std::count_if (bassLine.begin(), bassLine.end(), [] (int v) { return v >= 0; }) > 8;
        part.notes = write808 (song, songChords (song, tracks), seed, bassLine);
        if (part.notes.empty()) { const juce::ScopedLock sl (lock); status.message = "no beat to follow yet: add drums first"; return; }
        part.candidates = oneShotsFor (song, true, seed);
        if (! part.candidates.isEmpty())
        {
            part.samplePath = part.candidates[0];
            part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
        }
        else part.source = "loopwright: 808";
        int glides = 0;
        for (auto& n : part.notes) glides += n.glide ? 1 : 0;
        part.remix = juce::String (followsLoop ? "plays your bass loop's notes, on your kick" : "follows your chords and kick") + ", with " + juce::String (glides) + " slides. swap: another 808";
        song.parts.push_back (part);
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int tr = (int) song.parts.size() - 1;
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " 808 (added " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.push_back (info (part, stem, song));
        status.message = followsLoop ? "808 added: it plays your bass loop's notes on your kick (try muting the bass loop)"
                                     : "808 added: it follows your chords and kick";
        ++status.version;
        saveSession();
    }

    // ---- undo: the song as it was before each change (its tracks' files stay on disk, so going back is instant)
    struct Snapshot
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        juce::String what;
        int removedAt = -1;
    };
    std::vector<Snapshot> history;

    juce::String describe (int tr, EditOp op) const
    {
        const juce::String name = tr >= 0 && tr < (int) status.tracks.size() ? status.tracks[(size_t) tr].name : juce::String();
        auto on = [&] (const char* what) { return name.isNotEmpty() ? juce::String (what) + " " + name : juce::String (what); };
        switch (op)
        {
            case EditOp::Swap: return on ("swap");
            case EditOp::Reverse: return on ("reverse");
            case EditOp::PitchUp: case EditOp::PitchDown: return on ("pitch");
            case EditOp::Add: return "add instrument";
            case EditOp::Region: return on ("bars of");
            case EditOp::Silence: return on ("delete in");
            case EditOp::CopyBars: return on ("clip copy in");
            case EditOp::MoveClip: return on ("clip move in");
            case EditOp::Flip: return "flip a sample";
            case EditOp::Create: return "create a layer";
            case EditOp::Resound: return on ("sound of");
            case EditOp::Duplicate: return on ("duplicate of");
            case EditOp::AddMidi: return "add a MIDI track";
            case EditOp::Grains: return on ("grains on");
            case EditOp::Key: return "key change";
            case EditOp::Notes: return on ("notes of");
            case EditOp::Chops: return on ("chops of");
            case EditOp::Tune: return on ("tuning of");
            case EditOp::SwapDrum: return on ("drum swap in");
            case EditOp::VoiceFx: return on ("drum effects in");
            case EditOp::VocalAnalyze: return on ("vocal analysis of");
            case EditOp::Feel: return "drum feel";
            case EditOp::AddHook: return "add hook";
            case EditOp::AddChops: return "add vocal chops";
            case EditOp::FromTake: return "track from a take";
            case EditOp::Arrange: return "arrangement";
            case EditOp::Tempo: return "tempo change";
            case EditOp::AddSung: return "add a track";
            case EditOp::Add808: return "add 808";
            case EditOp::SliceDrums: return on ("slice");
            case EditOp::AddTuned: return "add tuned vocal";
            case EditOp::Remove: return on ("delete");
            case EditOp::Section: return "section change";
            case EditOp::Rewrite: return "write the rest again";
            default: return "change";
        }
    }

    void undoLast()
    {
        Snapshot s;
        {
            const juce::ScopedLock sl (lock);
            if (history.empty() || ! status.haveSong) return;
            s = std::move (history.back());
            history.pop_back();
        }
        rebuildMix (s.song, s.tracks);
        const juce::ScopedLock sl (lock);
        current = s.song;
        status.song = s.song;
        status.tracks = s.tracks;
        if (s.removedAt >= 0) { status.mixInsertAt = s.removedAt; ++status.mixInsertSerial; }
        status.message = "undone: " + s.what;
        status.undoWhat = history.empty() ? juce::String() : history.back().what;
        ++status.version;
        saveSession();
    }

public:
    void undo() { editTrack (-1, EditOp::Undo); }

    // lock a track you love: "write the rest again" leaves it as it is
    void setLocked (int track, bool on)
    {
        const juce::ScopedLock sl (lock);
        if (track < 0 || track >= (int) current.parts.size() || track >= (int) status.tracks.size()) return;
        current.parts[(size_t) track].locked = on;
        status.tracks[(size_t) track].locked = on;
        status.song = current;
        saveSession();
    }
    // the colour a track shows in the arrangement (0: back to its palette colour); nothing is re-recorded
    void setColour (int track, juce::uint32 argb)
    {
        const juce::ScopedLock sl (lock);
        if (track < 0 || track >= (int) current.parts.size() || track >= (int) status.tracks.size()) return;
        current.parts[(size_t) track].colour = argb;
        status.tracks[(size_t) track].colour = argb;
        status.song = current;
        saveSession();
    }
    // tracks into a group (a folder), by name; an empty name takes them out of theirs. Nothing is re-recorded.
    void setGroup (const std::vector<int>& tracks, const juce::String& name)
    {
        const juce::ScopedLock sl (lock);
        for (int t : tracks)
            if (t >= 0 && t < (int) current.parts.size() && t < (int) status.tracks.size())
            {
                current.parts[(size_t) t].group = name;
                status.tracks[(size_t) t].folder = name;
            }
        status.song = current;
        saveSession();
    }
    // a group renamed (every track in it)
    void renameGroup (const juce::String& from, const juce::String& to)
    {
        const juce::ScopedLock sl (lock);
        for (size_t t = 0; t < current.parts.size() && t < status.tracks.size(); ++t)
            if (current.parts[t].group == from) { current.parts[t].group = to; status.tracks[t].folder = to; }
        status.song = current;
        saveSession();
    }
    // a track's name, as you'd like it shown
    void renameTrack (int track, const juce::String& name)
    {
        const juce::ScopedLock sl (lock);
        if (track < 0 || track >= (int) current.parts.size() || track >= (int) status.tracks.size() || name.trim().isEmpty()) return;
        current.parts[(size_t) track].name = name.trim().toStdString();
        status.tracks[(size_t) track].name = name.trim();
        status.song = current;
        ++status.version;
        saveSession();
    }
    // a new MIDI track, empty, on a sound: one of Loopwright's own (sound >= 0), or the one-shot in your library that
    // fits the words; you write its notes in the note editor
    void addMidiTrack (int builtInSound, const juce::String& words)
    {
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            pendingMidi = { builtInSound, words };
            edits.push_back ({ 0, EditOp::AddMidi });
            status.editing = true;
        }
        startIfNeeded();
    }
    std::pair<int, juce::String> pendingMidi;
    // a MIDI track on a sound you made (the Grains page's sound, held as one note): its notes play that sound
    void addMidiTrackOnSound (const juce::File& sound, const juce::String& label, const juce::String& grainsJson = {})
    {
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            pendingMidi = { -2, label };
            pendingMidiSound = sound;
            pendingMidiGrains = grainsJson;
            edits.push_back ({ 0, EditOp::AddMidi });
            status.editing = true;
        }
        startIfNeeded();
    }
    juce::File pendingMidiSound;
    juce::String pendingMidiGrains; // (a Grains track: its settings)
    // a Grains MIDI track's sound and settings (false: not one)
    bool grainsOf (int track, juce::String& path, juce::String& json) const
    {
        const juce::ScopedLock sl (lock);
        if (track < 0 || track >= (int) current.parts.size()) return false;
        const auto& p = current.parts[(size_t) track];
        if (p.grains.isEmpty()) return false;
        path = p.samplePath; json = p.grains;
        return true;
    }
    // the one-shot in your library whose name fits the words best (empty: none fits)
    juce::String oneShotFor (const juce::String& words)
    {
        const auto list = oneShotsFor (words, 1);
        return list.isEmpty() ? juce::String() : list[0];
    }
    // any sound in your library whose name (or pack) has the words, best first (for Grains: loops, one-shots, anything)
    juce::StringArray librarySearch (const juce::String& words, int howMany)
    {
        refreshUsable();
        const auto look = searchWords (words);
        std::vector<std::pair<int, juce::String>> hits;
        const juce::ScopedLock sl (lock); // (the library can be re-read on the worker thread)
        for (auto& e : usableLib.all())
        {
            const auto name = (juce::File (e.path).getFileNameWithoutExtension() + " " + e.pack).toLowerCase();
            int score = 0;
            for (auto& w : look) if (w.length() > 1 && name.contains (w)) ++score;
            if (score > 0 || look.isEmpty()) hits.push_back ({ score, e.path });
        }
        std::stable_sort (hits.begin(), hits.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        juce::StringArray out;
        for (auto& h : hits) { if (out.size() >= howMany) break; out.add (h.second); }
        return out;
    }
    // the one-shots that fit the words best, best first, and that really play ONE steady note (no arps, chords,
    // riffs or slides: those sound off key when moved to each note). Each is listened to before it's offered.
    juce::StringArray oneShotsFor (const juce::String& words, int howMany)
    {
        refreshUsable();
        const auto look = searchWords (words);
        const auto kinds = kindsInWords (words);
        juce::Random rng;
        std::vector<std::pair<float, juce::String>> pool;
        static const juce::StringArray manyNotes { "arp", "chord", "loop", "riff", "phrase", "melody", "seq", "progression", "strum", "run", "fill", "bpm" };
        for (auto& e : usableLib.all())
        {
            if (e.kind != lp::song::SampleKind::OneShot) continue;
            const auto file = juce::File (e.path).getFileNameWithoutExtension().toLowerCase();
            bool skip = false;
            for (auto& m : manyNotes) skip = skip || file.contains (m);
            if (skip) continue;
            const auto name = (e.path + " " + e.pack).toLowerCase();
            float score = rng.nextFloat();
            for (auto& w : look) if (w.length() > 2 && name.contains (w)) score += 4.0f;
            for (auto k : kinds) if (e.loop == k) score += 3.0f;
            if (score >= 1.0f) pool.push_back ({ score, e.path });
        }
        std::sort (pool.begin(), pool.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        juce::StringArray out;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        int listened = 0;
        for (auto& [score, path] : pool)
        {
            if (out.size() >= howMany || listened >= 40) break;
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (path)));
            if (rd == nullptr || rd->sampleRate < 8000.0) continue;
            ++listened;
            const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 2.0));
            juce::AudioBuffer<float> b ((int) rd->numChannels, len);
            rd->read (&b, 0, len, 0, true, true);
            const auto heard = lp::song::onenote::read (b, rd->sampleRate);
            if (heard.voiced > 0.3f && heard.steady > 0.75f && heard.body > 0.2f) out.add (path); // (one note, held)
        }
        return out;
    }
    // a copy of a track, under the last one (the same sound, its own file: change either on its own after)
    void duplicateTrack (int track)
    {
        {
            const juce::ScopedLock sl (lock);
            if (track < 0 || track >= (int) current.parts.size() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            edits.push_back ({ track, EditOp::Duplicate });
            status.editing = true;
        }
        startIfNeeded();
    }
    // a cut in a track's clip at the start of this bar (on = false: joined again); nothing is re-recorded
    void setSplit (int track, int bar, bool on)
    {
        const juce::ScopedLock sl (lock);
        if (track < 0 || track >= (int) current.parts.size() || track >= (int) status.tracks.size()) return;
        auto& s = current.parts[(size_t) track].splitTicks;
        if (on) s.insert (bar); else s.erase (bar);
        status.tracks[(size_t) track].splitTicks = s;
        status.song = current;
        saveSession();
    }
    // every track that isn't locked gets a new take (new sounds, new parts); the locked ones stay
    void rewriteUnlocked() { editTrack (-1, EditOp::Rewrite); }
private:

    // a track taken out of the song (its file stays in the song folder, in case you drag it later)
    void removeTrack (int tr)
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            if (tr < 0 || tr >= (int) current.parts.size() || tr >= (int) status.tracks.size() || current.parts.size() <= 1) return;
            song = current; tracks = status.tracks;
        }
        const juce::String name (song.parts[(size_t) tr].name);
        song.parts.erase (song.parts.begin() + tr);
        tracks.erase (tracks.begin() + tr);
        rebuildMix (song, tracks); // the full mix without it
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks = tracks;
        status.message = "\"" + name + "\" removed";
        ++status.version;
        saveSession();
    }

    void applyFromTake (int dst)
    {
        std::pair<int, int> req;
        juce::File f;
        lp::song::Song song;
        {
            const juce::ScopedLock sl (lock);
            req = pendingFromTake;
            if (req.first < 0 || req.first >= status.takes.size()) return;
            f = status.takes[req.first];
            song = current;
        }
        const auto v = juce::JSON::parse (f.getChildFile ("song.json"));
        lp::song::Song other;
        if (! lp::song::file::songFromVar (v["song"], other)) return;
        const auto stems = lp::song::file::readStrings (v["stems"]);
        if (req.second < 0 || req.second >= (int) other.parts.size() || req.second >= stems.size()) return;
        auto part = other.parts[(size_t) req.second];
        const juce::File stem (stems[req.second]);
        if (! stem.existsAsFile()) return;
        if (part.kind == lp::song::PartKind::Drums) song.drumSamples = other.drumSamples; // its kit comes with it
        part.remix = "from " + other.title.fromFirstOccurrenceOf ("(", false, false).upToFirstOccurrenceOf (")", false, false)
                   + (other.title.contains ("(take") ? "" : "take 1") + ". " + part.remix;
        const juce::ScopedLock sl (lock);
        if (dst >= 0 && dst < (int) song.parts.size())
        {
            song.parts[(size_t) dst] = part;
            status.tracks[(size_t) dst] = info (part, stem, song);
        }
        else if ((int) song.parts.size() < StudioPlayer::maxTracks)
        {
            song.parts.push_back (part);
            status.tracks.push_back (info (part, stem, song));
        }
        current = song;
        status.song = song;
        status.message = juce::String (part.name) + " is now from another take";
        ++status.version;
        saveSession();
    }

    // vocals to chop: vocal loops and vocal one-shots in your library (the song's own packs first)
    juce::StringArray vocalsToChop (const lp::song::Song& song, juce::uint32 seed)
    {
        refreshUsable();
        juce::StringArray packsInSong;
        for (auto& p : song.parts) if (const auto* e = library.find (p.samplePath)) packsInSong.addIfNotAlreadyThere (e->pack);
        std::vector<std::pair<float, juce::String>> pool;
        juce::Random rng ((juce::int64) seed);
        // only sung vocals: the file's own name (or its folder's) says vocal, and nothing in its name says
        // it's an instrument ("vocal chop synth", "vox pluck" and the like are synths)
        static const juce::StringArray vocalWords { "vocal", "vocals", "vox", "voice", "voices", "acapella", "acappella", "adlib", "adlibs",
                                                    "sing", "singer", "sung", "choir", "humming", "chant", "lyric", "lyrics" };
        static const juce::StringArray notVocal { "synth", "synths", "pluck", "plucks", "lead", "leads", "keys", "key", "piano", "guitar", "gtr", "bass",
                                                  "808", "arp", "arps", "bell", "bells", "pad", "pads", "string", "strings", "flute", "brass", "horn",
                                                  "drum", "drums", "perc", "kick", "snare", "hat", "hats", "fx", "sfx", "riser", "impact", "sweep",
                                                  "chord", "chords", "organ", "rhodes", "marimba", "mallet", "kalimba", "harp", "vocoder", "talkbox", "texture" };
        auto words = [] (const juce::String& txt)
        {
            return juce::StringArray::fromTokens (txt.toLowerCase().replaceCharacters ("-.()[]&,", "        ").replace ("_", " "), " ", "");
        };
        for (auto& e : usableLib.all())
        {
            if (e.kind == lp::song::SampleKind::Riser || e.kind == lp::song::SampleKind::Impact || e.loop == lp::song::LoopKind::Drums) continue;
            const juce::File f (e.path);
            const auto name = words (f.getFileNameWithoutExtension());
            const auto folder = words (f.getParentDirectory().getFileName() + " " + f.getParentDirectory().getParentDirectory().getFileName());
            bool instrument = false, saysVocal = false, folderVocal = false;
            for (auto& w : name) { instrument = instrument || notVocal.contains (w); saysVocal = saysVocal || vocalWords.contains (w) || w.startsWith ("vocal") || w.startsWith ("vox"); }
            for (auto& w : folder) folderVocal = folderVocal || vocalWords.contains (w) || w.startsWith ("vocal") || w.startsWith ("vox");
            for (auto& w : folder) if (notVocal.contains (w)) folderVocal = false;
            const bool vocal = ! instrument && (saysVocal || folderVocal || (e.loop == lp::song::LoopKind::Vocal && name.size() > 0));
            if (! vocal) continue;
            pool.push_back ({ (packsInSong.contains (e.pack) ? 2.0f : 0.0f) + rng.nextFloat() * 1.5f, e.path });
        }
        std::sort (pool.begin(), pool.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        juce::StringArray out;
        for (size_t i = 0; i < pool.size() && i < 12; ++i) out.add (pool[i].second);
        return out;
    }

    // a vocal's chops (its pads), found once and kept with the part
    static std::vector<lp::song::ChopSlice> findChopsIn (const juce::String& path)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (path)));
        if (rd == nullptr || rd->sampleRate <= 0 || rd->lengthInSamples <= 0) return {};
        const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 120.0));
        juce::AudioBuffer<float> b (2, len);
        b.clear();
        rd->read (&b, 0, len, 0, true, rd->numChannels > 1);
        if (rd->numChannels == 1) b.copyFrom (1, 0, b, 0, 0, len);
        return lp::song::chops::find (b, rd->sampleRate);
    }

    // sounds from your library for written parts: melodic one-shots (plucks, keys, bells, leads...) for a hook,
    // 808s for a bass line. The song's own packs first; only sounds with a clear note (or a note in their name).
    juce::StringArray oneShotsFor (const lp::song::Song& song, bool bass, juce::uint32 seed)
    {
        refreshUsable();
        juce::StringArray packsInSong;
        for (auto& p : song.parts) if (const auto* e = library.find (p.samplePath)) packsInSong.addIfNotAlreadyThere (e->pack);
        for (auto& [nn, f] : song.drumSamples) if (const auto* e = library.find (f)) packsInSong.addIfNotAlreadyThere (e->pack);
        std::vector<std::pair<float, juce::String>> pool;
        juce::Random rng ((juce::int64) seed);
        const juce::StringArray melodicWords { "pluck", "bell", "keys", "key", "piano", "lead", "synth", "flute", "guitar", "marimba", "mallet", "stab", "chord", "rhodes", "organ", "string", "brass", "kalimba", "harp" };
        const juce::StringArray notWords { "vocal", "vox", "fx", "foley", "asmr", "riser", "impact", "noise", "kick", "snare", "hat", "perc", "crash", "sweep", "drum" };
        for (auto& e : usableLib.all())
        {
            const auto lower = juce::File (e.path).getFileNameWithoutExtension().toLowerCase();
            bool skip = false;
            for (auto& w : notWords) skip = skip || lower.contains (w);
            if (skip) continue;
            float score = rng.nextFloat();
            if (bass)
            {
                if (! (e.kind == lp::song::SampleKind::Bass808 || (e.kind == lp::song::SampleKind::OneShot && (lower.contains ("808") || lower.contains ("bass"))))) continue;
            }
            else
            {
                if (e.kind != lp::song::SampleKind::OneShot) continue;
                for (auto& w : melodicWords) if (lower.contains (w)) { score += 1.5f; break; }
            }
            if (packsInSong.contains (e.pack)) score += 2.0f;
            pool.push_back ({ score, e.path });
        }
        std::sort (pool.begin(), pool.end(), [] (auto& x, auto& y) { return x.first > y.first; });
        juce::StringArray out;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        for (size_t i = 0; i < pool.size() && out.size() < 8 && i < 60; ++i)
        {
            // it has to play one clear note: a phrase, a chord or a sound that slides around can't be put on the
            // song's notes. Its note comes from its name if it has one, else from listening.
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (pool[i].second)));
            if (rd == nullptr || rd->lengthInSamples > (juce::int64) (rd->sampleRate * (bass ? 10.0 : 6.0))) continue;
            const auto words = juce::StringArray::fromTokens (juce::File (pool[i].second).getFileNameWithoutExtension().toLowerCase()
                                                                  .replaceCharacters ("-. ()[]", "_______"), "_", "");
            if (! bass && (words.contains ("chord") || words.contains ("chords") || words.contains ("minor") || words.contains ("major")
                           || words.contains ("min") || words.contains ("maj") || words.contains ("phrase") || words.contains ("melody"))) continue;
            const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 1.5));
            juce::AudioBuffer<float> b (2, len);
            rd->read (&b, 0, len, 0, true, true);
            const auto heard = lp::song::onenote::read (b, rd->sampleRate);
            int oct = 0;
            const bool named = lp::song::onenote::noteInName (pool[i].second, oct) >= 0;
            const bool oneNote = heard.voiced > 0.3f && heard.steady > 0.75f && heard.body > 0.2f;
            const bool moves = heard.voiced > 0.3f && heard.steady < 0.55f; // clearly more than one note
            if (bass ? (moves || (! named && ! oneNote)) : ! oneNote) continue;
            out.add (pool[i].second);
        }
        return out;
    }

    // the notes the song's bass tracks play, one per eighth note (a pitch class, -1 where none is clear):
    // heard from their files, so an 808 can play exactly what the bass loop plays
    static std::vector<int> bassNotes (const lp::song::Song& song, const std::vector<TrackInfo>& tracks)
    {
        const double sr = StudioPlayer::fileRate;
        const double eighth = 0.5 * 60.0 / song.bpm * sr;
        const int slots = song.totalBars() * 8;
        const int len = (int) (slots * eighth);
        juce::AudioBuffer<float> bass (2, len);
        bass.clear();
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        bool any = false;
        for (size_t i = 0; i < tracks.size() && i < song.parts.size(); ++i)
        {
            const auto& p = song.parts[i];
            const juce::String n (p.name);
            if (n == "808" || p.kind == lp::song::PartKind::Drums) continue;               // not itself, not the kick
            if (! (p.kind == lp::song::PartKind::Bass || n.containsIgnoreCase ("bass"))) continue;
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (tracks[i].stem));
            if (rd == nullptr) continue;
            juce::AudioBuffer<float> b (2, len);
            b.clear();
            rd->read (&b, 0, (int) std::min<juce::int64> (len, rd->lengthInSamples), 0, true, true);
            for (int ch = 0; ch < 2; ++ch) bass.addFrom (ch, 0, b, ch, 0, len);
            any = true;
        }
        if (! any) return {};
        // low-pass (the bass's fundamental, not its buzz), then a pitch per eighth note
        {
            const float a = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * 350.0f / (float) sr);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* d = bass.getWritePointer (ch);
                float z1 = 0, z2 = 0;
                for (int i = 0; i < len; ++i) { z1 += (d[i] - z1) * a; z2 += (z1 - z2) * a; d[i] = z2; }
            }
        }
        double rate = 0;
        const auto x = lp::song::onenote::prepare (bass, sr, len, rate);
        float peak = 0; for (float v : x) peak = std::max (peak, std::abs (v));
        std::vector<int> out ((size_t) slots, -1);
        if (peak <= 0) return out;
        const double eighthX = eighth * rate / sr;
        const int win = (int) (0.05 * rate);
        for (int k = 0; k < slots; ++k)
        {
            // listen a little after the eighth starts (past the pluck), and on its second half too
            std::array<int, 12> votes {};
            int heard = 0;
            for (double at : { 0.3, 0.6 })
            {
                const int s0 = (int) ((k + at) * eighthX) - win / 2;
                if (s0 < 0 || s0 + win >= (int) x.size()) continue;
                float m = 0; for (int i = 0; i < win; ++i) m = std::max (m, std::abs (x[(size_t) (s0 + i)]));
                if (m < peak * 0.08f) continue;
                if (const double p = lp::song::onenote::yinAt (x, s0, win, rate, 28.0); p > 0.0)
                {
                    ++votes[(size_t) (((int) std::round (p) % 12) + 12) % 12];
                    ++heard;
                }
            }
            if (heard == 0) continue;
            out[(size_t) k] = (int) (std::max_element (votes.begin(), votes.end()) - votes.begin());
        }
        // a lone odd reading between two that agree is a slip of the ear
        for (size_t k = 1; k + 1 < out.size(); ++k)
            if (out[k - 1] >= 0 && out[k - 1] == out[k + 1] && out[k] != out[k - 1]) out[k] = out[k - 1];
        return out;
    }

    // an 808 line that follows the chords: it plays with the kick, on each chord's bass note, sliding when
    // the chord moves on quickly (and the odd octave slide at the end of a phrase, like a trap 808)
    static std::vector<lp::song::Note> write808 (const lp::song::Song& song, const std::vector<lp::song::chords::Chord>& chordList, juce::uint32 seed,
                                                 const std::vector<int>& bassPcs = {})
    {
        std::vector<double> kicks;
        for (auto& p : song.parts)
            if (p.kind == lp::song::PartKind::Drums)
                for (auto& n : p.notes) if (n.pitch == 36) kicks.push_back (n.beat);
        std::sort (kicks.begin(), kicks.end());
        kicks.erase (std::unique (kicks.begin(), kicks.end(), [] (double a, double b) { return std::abs (a - b) < 0.05; }), kicks.end());
        if (kicks.empty()) // no drawn kick: the downbeats and the "and" of 3, where the music plays
            for (auto& sec : song.sections)
                if (sec.energy >= 0.35f)
                    for (int b = sec.startBar; b < sec.startBar + sec.bars; ++b) { kicks.push_back (b * 4.0); kicks.push_back (b * 4.0 + 2.5); }
        auto chordAt = [&] (double beat) -> const lp::song::chords::Chord*
        {
            for (auto& c : chordList) if (c.valid && beat >= c.beat - 1e-6 && beat < c.beat + c.length) return &c;
            return nullptr;
        };
        juce::Random rng ((juce::int64) seed);
        std::vector<lp::song::Note> out;
        int prevPitch = -1;
        for (size_t i = 0; i < kicks.size(); ++i)
        {
            const double t = kicks[i];
            const auto* c = chordAt (t + 0.01);
            int pc = c != nullptr ? c->bass : song.key;
            // a bass loop playing here: the 808 plays its notes (the note under the kick, or the next one it plays)
            if (! bassPcs.empty())
            {
                const int slot = (int) std::floor (t * 2.0 + 0.01);
                for (int k = slot; k < (int) bassPcs.size() && k <= slot + 1; ++k)
                    if (k >= 0 && bassPcs[(size_t) k] >= 0)
                    {
                        // (a reading outside the key is a slip of the ear, unless the chord has it)
                        const int b = bassPcs[(size_t) k], deg = ((b - song.key) % 12 + 12) % 12;
                        static const int majS[7] = { 0, 2, 4, 5, 7, 9, 11 }, minS[7] = { 0, 2, 3, 5, 7, 8, 10 };
                        bool ok = false;
                        for (int d : (song.minor ? minS : majS)) ok = ok || d == deg;
                        if (c != nullptr) for (int tn : lp::song::chords::tones (*c)) ok = ok || tn == b;
                        if (ok) pc = b;
                        break;
                    }
            }
            int pitch = 24 + pc;                 // C1..B1 ...
            if (pitch < 28) pitch += 12;         // ...kept between E1 and D#2, where 808s sit
            const double next = i + 1 < kicks.size() ? kicks[i + 1] : t + 2.0;
            const double len = std::min (next - t, 2.0);
            const bool glide = prevPitch >= 0 && pitch != prevPitch && ! out.empty() && out.back().beat + out.back().length >= t - 0.05 && rng.nextFloat() < 0.6f;
            out.push_back ({ t, std::max (0.25, len), pitch, 0.9f, glide });
            // the end of every 4 bars: a slide up an octave on the last eighth (if there's room)
            const double barEnd = std::floor (t / 16.0) * 16.0 + 16.0;
            if (next >= barEnd && t < barEnd - 0.5 && rng.nextFloat() < 0.5f)
            {
                out.back().length = std::max (0.25, barEnd - 0.5 - t);
                out.push_back ({ barEnd - 0.5, 0.45, pitch + 12, 0.85f, true });
            }
            prevPitch = pitch;
        }
        return out;
    }

    // the instrument a written hook is played on, by style (Swap changes the melody, not the sound)
    static lp::SoundId hookSound (lp::song::Style st)
    {
        using S = lp::song::Style;
        switch (st)
        {
            case S::Trap: case S::Electronic: return lp::SoundId::Vapor;
            case S::Dusty: case S::BoomBap:   return lp::SoundId::Rhodes;
            case S::House:                    return lp::SoundId::Glass;
            default:                          return lp::SoundId::Celesta;
        }
    }

    // a hook, written over the song's chords, added as a new track: a melody, or chopped vocals
    void addHook (bool chops)
    {
        lp::song::Song song;
        std::vector<TrackInfo> tracks;
        {
            const juce::ScopedLock sl (lock);
            if (current.parts.empty() || (int) current.parts.size() >= StudioPlayer::maxTracks) return;
            song = current; tracks = status.tracks;
        }
        setStage (Stage::Done, 1.0f, chops ? "writing vocal chops over your chords..." : "writing a hook over your chords...");
        const auto chordList = songChords (song, tracks);
        lp::song::Part part;
        part.kind = lp::song::PartKind::Melody;
        part.name = chops ? "vocal chops" : "hook";
        part.variant = 1;
        const auto seed = currentSeed * 31u + (juce::uint32) song.parts.size() * 7919u;
        juce::String where;
        if (! chops) part.notes = lp::song::hook::write (song, chordList, seed + (juce::uint32) part.variant, chops, where);
        if (chops)
        {
            // your own vocal (dropped or picked), or vocals from your sample folders
            juce::File own;
            { const juce::ScopedLock sl (lock); own = pendingOwnVocal; pendingOwnVocal = juce::File(); }
            part.candidates = own.existsAsFile() ? juce::StringArray (own.getFullPathName()) : vocalsToChop (song, seed);
            // the first that has sung syllables to chop (your own vocal is always used)
            for (int i = 0; i < part.candidates.size(); ++i)
            {
                auto found = findChopsIn (part.candidates[i]);
                if (lp::song::chops::sung (found) >= 3 || (own.existsAsFile() && ! found.empty()))
                {
                    part.candidate = i;
                    part.samplePath = part.candidates[i];
                    part.chops = std::move (found);
                    break;
                }
            }
            if (part.samplePath.isEmpty())
            {
                const juce::ScopedLock sl (lock);
                status.message = own.existsAsFile() ? juce::String ("couldn't hear syllables to chop in that vocal")
                                                    : juce::String ("no sung vocals in your sample folders to chop: try the melody hook, or chop your own vocal");
                return;
            }
            part.notes = lp::song::hook::writeChops (song, chordList, part.chops, seed + (juce::uint32) part.variant, where);
            part.source = (own.existsAsFile() ? juce::String ("your vocal: ") : sourceLabel (part.samplePath)) + juce::File (part.samplePath).getFileNameWithoutExtension();
        }
        else
        {
            // played by a sound from your library (so it sounds like the rest of the record), or a built-in one
            part.candidates = oneShotsFor (song, false, seed);
            if (! part.candidates.isEmpty())
            {
                part.samplePath = part.candidates[0];
                part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
            }
            else
            {
                part.sound = hookSound (song.style);
                part.source = juce::String ("loopwright: written hook, ") + lp::profileFor (part.sound).name;
            }
        }
        part.remix = "an original hook over your chords, in the " + where + (part.samplePath.isNotEmpty() && ! chops ? ". swap: another sound, then another hook" : ". swap: another hook");
        song.parts.push_back (part);
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        const int tr = (int) song.parts.size() - 1;
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (added " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks.push_back (info (part, stem, song));
        status.message = juce::String (chops ? "vocal chops" : "a hook") + " written over your chords, in the " + where;
        ++status.version;
        saveSession();
    }

    void applyEdit (int tr, EditOp op)
    {
        if (op == EditOp::Add) { addInstrument ((lp::song::LoopKind) tr); return; }
        if (op == EditOp::Flip)
        {
            std::array<int, 3> f;
            { const juce::ScopedLock sl (lock); f = pendingFlip; }
            addInstrument ((lp::song::LoopKind) tr, f[0], f[1], f[2]);
            return;
        }
        if (op == EditOp::Resound) { applyResound (tr); return; }
        if (op == EditOp::AddMidi)
        {
            std::pair<int, juce::String> req;
            lp::song::Song song;
            juce::File sound;
            juce::String grainsJson;
            { const juce::ScopedLock sl (lock); req = pendingMidi; song = current; sound = pendingMidiSound; grainsJson = pendingMidiGrains; pendingMidiGrains.clear(); }
            lp::song::Part part;
            part.kind = lp::song::PartKind::Melody;
            part.midi = true;
            const juce::String prefix = req.first == -2 ? "Grains " : "MIDI ";
            int n = 1;
            for (auto& p : song.parts) if (juce::String (p.name).startsWith (prefix)) ++n;
            part.name = (prefix + juce::String (n)).toStdString();
            if (req.first == -2 && sound.existsAsFile() && grainsJson.isNotEmpty())
            {
                // your Grains sound and settings: its notes play the grain engine, just like the Grains page
                part.grains = grainsJson;
                part.samplePath = sound.getFullPathName();
                part.source = "grains: " + req.second;
            }
            else if (req.first == -2 && sound.existsAsFile())
            {
                // (older: your Grains sound recorded on C4, played at each note's pitch)
                part.resound = true;
                part.samplePath = sound.getFullPathName();
                part.source = "grains: " + req.second;
            }
            else if (req.first >= 0) { part.sound = (lp::SoundId) juce::jlimit (0, lp::kNumBuiltIns - 1, req.first); part.source = juce::String ("loopwright: ") + lp::profileFor (part.sound).name; }
            else
            {
                const auto shot = oneShotFor (req.second);
                if (shot.isNotEmpty()) { part.resound = true; part.samplePath = shot; part.source = sourceLabel (shot) + juce::File (shot).getFileNameWithoutExtension(); }
                else { part.sound = lp::SoundId::Glass; part.source = "loopwright: " + juce::String (lp::profileFor (part.sound).name) + " (nothing in your library fit \"" + req.second + "\")"; }
            }
            part.remix = "a MIDI track: write its notes below";
            juce::AudioBuffer<float> buf;
            if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
            const int at = (int) song.parts.size();
            const auto stem = currentFolder.getChildFile ("stems").getChildFile (
                juce::String (at + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (midi " + juce::String (++editCounter) + ").wav");
            if (! writeStem (stem, buf, currentRs.sampleRate)) return;
            song.parts.push_back (part);
            const juce::ScopedLock sl (lock);
            current = song;
            status.song = song;
            status.tracks.push_back (info (part, stem, song));
            ++status.version;
            saveSession();
            return;
        }
        if (op == EditOp::Duplicate)
        {
            lp::song::Song song;
            juce::File stem;
            {
                const juce::ScopedLock sl (lock);
                if (tr < 0 || tr >= (int) current.parts.size() || tr >= (int) status.tracks.size()) return;
                song = current; stem = status.tracks[(size_t) tr].stem;
            }
            auto part = song.parts[(size_t) tr];
            part.name = (juce::String (part.name) + " copy").toStdString();
            part.locked = false;
            const int at = (int) song.parts.size();
            const auto copy = currentFolder.getChildFile ("stems").getChildFile (
                juce::String (at + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (copy " + juce::String (++editCounter) + ").wav");
            if (! stem.copyFileTo (copy)) return;
            song.parts.push_back (part);
            const juce::ScopedLock sl (lock);
            current = song;
            status.song = song;
            status.tracks.push_back (info (part, copy, song));
            ++status.version;
            saveSession();
            return;
        }
        if (op == EditOp::Create)
        {
            std::array<int, 3> f;
            juce::String words;
            { const juce::ScopedLock sl (lock); f = pendingFlip; words = pendingWords; }
            addInstrument ((lp::song::LoopKind) tr, f[0], f[1], 0, words.isEmpty() ? juce::String ("layer") : words);
            return;
        }
        if (op == EditOp::AddHook || op == EditOp::AddChops) { addHook (op == EditOp::AddChops); return; }
        if (op == EditOp::FromTake) { applyFromTake (tr); return; }
        if (op == EditOp::Add808) { add808(); return; }
        if (op == EditOp::SliceDrums) { sliceDrums (tr); return; }
        if (op == EditOp::AddTuned) { addTuned(); return; }
        if (op == EditOp::AddSung) { addSung(); return; }
        if (op == EditOp::Remove) { removeTrack (tr); return; }
        if (op == EditOp::Rewrite)
        {
            std::vector<int> todo;
            {
                const juce::ScopedLock sl (lock);
                for (int i = 0; i < (int) current.parts.size(); ++i)
                    if (! current.parts[(size_t) i].locked && i < (int) status.tracks.size() && status.tracks[(size_t) i].canSwap) todo.push_back (i);
            }
            for (size_t k = 0; k < todo.size() && ! threadShouldExit(); ++k)
            {
                {
                    const juce::ScopedLock sl (lock);
                    status.message = "writing the rest again (" + juce::String ((int) k + 1) + " of " + juce::String ((int) todo.size()) + ")...";
                }
                applyEdit (todo[k], EditOp::Swap);
            }
            const juce::ScopedLock sl (lock);
            status.message = todo.empty() ? juce::String ("every track is locked: unlock one to write it again")
                                          : juce::String ((int) todo.size()) + " tracks written again; your locked ones stayed";
            return;
        }
        if (op == EditOp::Arrange) { applyArrange(); return; }
        if (op == EditOp::Tempo) { retempoSong(); return; }
        if (op == EditOp::Section) { applyVary(); return; }
        if (op == EditOp::Like || op == EditOp::Dislike) { applyRating (tr, op == EditOp::Like ? 1 : -1); return; }
        if (op == EditOp::Key) { retuneSong (tr % 12, tr >= 12); return; }
        lp::song::Song song;
        {
            const juce::ScopedLock sl (lock);
            if (tr < 0 || tr >= (int) current.parts.size()) return;
            song = current;
        }
        auto& part = song.parts[(size_t) tr];
        using PK = lp::song::PartKind;
        if (op == EditOp::Reverse) part.reversed = ! part.reversed;
        if (op == EditOp::Grains)
        {
            const juce::ScopedLock sl (lock);
            const auto gs = pendingGrains[tr];
            part.grainAmount = gs.amount; part.grainSizeMs = gs.sizeMs; part.grainChaos = gs.chaos;
            part.grainPosition = gs.position; part.grainRate = gs.rate;
        }
        if (op == EditOp::SwapDrum && ! song.drumSamples.empty() && part.kit.empty())
        {
            std::pair<int, int> req;
            { const juce::ScopedLock sl (lock); req = pendingDrumSwap[tr]; }
            const int note = req.first;
            using SK = lp::song::SampleKind;
            const SK want = note == 36 ? SK::Kick : note == 38 ? SK::Snare : note == 39 ? SK::Clap : note == 42 ? SK::Hat
                          : note == 46 ? SK::OpenHat : note == 49 ? SK::Crash : SK::Perc;
            refreshUsable();
            // every sound of that kind: the kit's own pack first, then the rest of your library (in a set order,
            // so next / back step through them), leaving out anything you said "not this" to
            auto cur = song.drumSamples.count (note) ? song.drumSamples[note] : juce::String();
            if (auto c = cutFrom.find (cur); c != cutFrom.end()) cur = c->second; // a hit cut from a loop: step on from that loop
            const auto* curEntry = library.find (cur);
            const juce::String pack = curEntry != nullptr ? curEntry->pack : juce::String();
            std::vector<const lp::song::LibraryEntry*> same, other;
            for (auto& e : usableLib.all())
            {
                if (e.kind != want) continue;
                {
                    const juce::ScopedLock tl (tasteLock);
                    auto t = sampleTaste.find (e.path);
                    if (t != sampleTaste.end() && t->second < 0) continue;
                }
                (e.pack == pack ? same : other).push_back (&e);
            }
            auto byName = [] (const lp::song::LibraryEntry* a, const lp::song::LibraryEntry* b) { return a->path < b->path; };
            std::sort (same.begin(), same.end(), byName);
            std::sort (other.begin(), other.end(), byName);
            juce::Random shuffle ((juce::int64) currentSeed * 31 + note);
            for (int i = (int) other.size() - 1; i > 0; --i) std::swap (other[(size_t) i], other[(size_t) shuffle.nextInt (i + 1)]);
            std::vector<const lp::song::LibraryEntry*> all (same);
            all.insert (all.end(), other.begin(), other.end());
            if (! all.empty())
            {
                int at = -1;
                for (int i = 0; i < (int) all.size(); ++i) if (all[(size_t) i]->path == cur) at = i;
                const int nextIndex = at < 0 ? 0 : ((at + (req.second < 0 ? -1 : 1)) % (int) all.size() + (int) all.size()) % (int) all.size();
                song.drumSamples[note] = all[(size_t) nextIndex]->path;
                if (const auto& k = kitLoopOf (all[(size_t) nextIndex]->path); k.loop)
                    if (const int c = cutKindFor (k, note, false); c >= 0) song.drumSamples[note] = k.sounds.at (c); // a loop: just its hit
                {
                    const juce::ScopedLock sl (lock);
                    drumSwapName = juce::File (all[(size_t) nextIndex]->path).getFileNameWithoutExtension();
                    ++drumSwapCount;
                }
                part.source = sourceLabel (all[(size_t) nextIndex]->path) + "your own kit (mixed)";
            }
        }
        if (op == EditOp::VocalAnalyze)
        {
            // the vocal as it is (its track has no chain recorded in), listened to; the chain is set up, nothing re-recorded
            juce::AudioBuffer<float> raw;
            if (! lp::song::renderPart (song, part, currentRs, raw, [this] { return threadShouldExit(); })) return;
            auto chain = lp::song::vocal::analyze (raw, currentRs.sampleRate, part.vocal);
            const juce::ScopedLock sl (lock);
            if (tr < (int) current.parts.size())
            {
                current.parts[(size_t) tr].vocal = chain;
                status.song.parts = current.parts;
                ++status.vocalSerial;
                saveSession();
            }
            status.message = "vocal analysed: its chain is set up";
            return;
        }
        if (op == EditOp::VoiceFx)
        {
            const juce::ScopedLock sl (lock);
            for (auto& [note, f] : pendingVoiceFx[tr])
            {
                if (f.isDefault()) part.voiceFx.erase (note);
                else part.voiceFx[note] = f;
            }
            pendingVoiceFx.erase (tr);
        }
        if (op == EditOp::Feel)
        {
            const juce::ScopedLock sl (lock);
            song.groove.amount = pendingFeel;
            if (! song.groove.valid) { song.groove = lp::song::styleGroove (song.style); song.groove.amount = pendingFeel; }
        }
        if (op == EditOp::Tune)
        {
            lp::song::VocalTune t;
            { const juce::ScopedLock sl (lock); t = pendingTune[tr]; }
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (t.source)));
            if (rd != nullptr && rd->sampleRate > 0)
            {
                {
                    const juce::ScopedLock sl (lock);
                    status.message = "tuning " + juce::String (part.name) + "...";
                }
                const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 600.0));
                juce::AudioBuffer<float> in (2, len);
                rd->read (&in, 0, len, 0, true, rd->numChannels > 1);
                if (rd->numChannels == 1) in.copyFrom (1, 0, in, 0, 0, len);
                double avg = 0.0;
                auto out = lp::song::tune::apply (in, rd->sampleRate, tuneSettings (t), &avg);
                const auto dir = currentFolder.getChildFile ("vocals");
                dir.createDirectory();
                const auto tuned = dir.getChildFile (juce::File (t.source).getFileNameWithoutExtension() + " (tuned " + juce::String (++editCounter) + ").wav");
                if (writeStem (tuned, out, rd->sampleRate))
                {
                    part.samplePath = tuned.getFullPathName();
                    part.tune = t;
                    part.remix = juce::String ("auto-tuned to ") + lp::noteName (t.key) + " " + juce::String (lp::song::tune::scaleName (t.scale)).toLowerCase()
                               + ", retune " + juce::String (juce::roundToInt ((1.0f - t.speed) * 100.0f)) + "% fast, humanize " + juce::String (juce::roundToInt (t.humanize * 100.0f))
                               + "%: it was off by " + juce::String (juce::roundToInt (avg * 100.0)) + " cents on average";
                }
            }
        }
        if (op == EditOp::Chops)
        {
            const juce::ScopedLock sl (lock);
            auto [chops, remap] = pendingChops[tr];
            // a chop whose pad was removed: its notes go back to being picked by their note
            for (auto& nt : part.notes)
                if (nt.slice >= 0)
                {
                    if (part.chops.empty()) break;
                    nt.slice = nt.slice < (int) remap.size() ? remap[(size_t) nt.slice] : -1;
                }
            part.chops = std::move (chops);
            for (auto& nt : part.notes) if (nt.slice >= (int) part.chops.size()) nt.slice = -1;
        }
        if (op == EditOp::Notes)
        {
            const juce::ScopedLock sl (lock);
            auto notes = pendingNotes[tr];
            std::sort (notes.begin(), notes.end(), [] (const lp::song::Note& a, const lp::song::Note& b) { return a.beat < b.beat; });
            part.notes = std::move (notes);
            part.remix = "your own pattern";
        }
        if (op == EditOp::CopyBars)
        {
            const juce::ScopedLock sl (lock);
            for (auto it = pendingCopies.begin(); it != pendingCopies.end(); ++it)
                if (it->first == tr)
                {
                    const auto [s0, sn, d0, dn, mv] = it->second;
                    pendingCopies.erase (it);
                    auto orig = [&part] (int b) { auto f = part.barFrom.find (b); return f != part.barFrom.end() ? f->second : b; };
                    const int T = lp::song::kTicksPerBar;
                    std::map<int, int> add;
                    const auto was = part.silent;
                    for (int k = 0; k < dn; ++k)
                    {
                        const int sb = s0 + k % sn, db = d0 + k;
                        add[db] = orig (sb); // (a copy of a copy plays the first one's sound)
                    }
                    for (auto [db, from] : add)
                    {
                        if (db == from) part.barFrom.erase (db); else part.barFrom[db] = from;
                        // the source bar's silences (trims inside it) go with it
                        const int sb = s0 + ((db - d0) % sn);
                        part.silent.remove (db * T, (db + 1) * T);
                        for (auto [a, b] : was.m)
                            if (a < (sb + 1) * T && b > sb * T) part.silent.add (std::max (a, sb * T) + (db - sb) * T, std::min (b, (sb + 1) * T) + (db - sb) * T);
                    }
                    if (mv != 0)
                        for (int k = 0; k < sn; ++k)
                            if (add.count (s0 + k) == 0) part.silent.add ((s0 + k) * T, (s0 + k + 1) * T);
                    break;
                }
        }
        if (op == EditOp::MoveClip)
        {
            const juce::ScopedLock sl (lock);
            for (auto it = pendingMoves.begin(); it != pendingMoves.end(); ++it)
                if (it->first == tr)
                {
                    const auto [s0, s1, dst, cp] = it->second;
                    pendingMoves.erase (it);
                    const double delta = dst - s0;
                    // the clip as it sounds now, piece by piece: from a clip moved before (its sound comes along), or the track's own
                    std::vector<double> cuts { s0, s1 };
                    for (auto& c : part.moved) for (double x : { c.dst0, c.dst1 }) if (x > s0 && x < s1) cuts.push_back (x);
                    std::sort (cuts.begin(), cuts.end());
                    cuts.erase (std::unique (cuts.begin(), cuts.end()), cuts.end());
                    std::vector<lp::song::Part::MovedClip> add;
                    for (size_t k = 0; k + 1 < cuts.size(); ++k)
                    {
                        const double a = cuts[k], b = cuts[k + 1], mid = 0.5 * (a + b);
                        const lp::song::Part::MovedClip* over = nullptr;
                        for (auto& c : part.moved) if (mid >= c.dst0 && mid < c.dst1) over = &c; // (the last one wins)
                        lp::song::Part::MovedClip m;
                        m.dst0 = a + delta; m.dst1 = b + delta;
                        if (over != nullptr) { m.src0 = over->src0 + (a - over->dst0); m.mask = over->mask; }
                        else
                        {
                            m.src0 = a;
                            for (auto [x, y] : part.silent.m) if (x < b && y > a) m.mask.push_back ({ (double) std::max ((double) x, a), (double) std::min ((double) y, b) });
                        }
                        add.push_back (m);
                    }
                    if (cp < 0.5)
                    {
                        // a move: the old place goes silent (the moved clips there are cut too)
                        part.silent.add ((int) s0, (int) s1);
                        cutMoved (part, s0, s1);
                    }
                    // (the new place: whatever was moved there before is covered; it's cut, so the list stays short)
                    cutMoved (part, s0 + delta, s1 + delta);
                    for (auto& m : add) part.moved.push_back (m);
                    // (cuts that were where it lands belonged to what was there: the moved clip shows whole)
                    for (auto it = part.splitTicks.begin(); it != part.splitTicks.end();)
                        it = (*it > (int) std::round (s0 + delta) && *it < (int) std::round (s1 + delta)) ? part.splitTicks.erase (it) : std::next (it);
                    part.splitTicks.insert ((int) std::round (s0 + delta));
                    part.splitTicks.insert ((int) std::round (s1 + delta));
                    break;
                }
        }
        if (op == EditOp::Silence)
        {
            const juce::ScopedLock sl (lock);
            for (auto it = pendingSilence.begin(); it != pendingSilence.end(); ++it)
                if (it->first == tr)
                {
                    for (auto [a, b] : it->second.first)
                    {
                        if (it->second.second) part.silent.add (a, b); else part.silent.remove (a, b);
                        if (it->second.second) cutMoved (part, a, b); // (a moved clip deleted or trimmed there too)
                    }
                    pendingSilence.erase (it);
                    break;
                }
        }
        if (op == EditOp::Region)
        {
            const juce::ScopedLock sl (lock);
            const auto r = pendingRegion[tr];
            part.regionStart = r.first;
            part.regionBars = r.second >= part.loopBars ? 0 : r.second;
        }
        if (op == EditOp::Swap && part.resound && part.candidates.size() > 1)
        {
            // another sound for the same notes
            part.candidate = (part.candidate + 1) % part.candidates.size();
            part.samplePath = part.candidates[part.candidate];
            part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
        }
        if (op == EditOp::Swap && part.flipSeed != 0) part.flipSeed = (part.flipSeed * 1664525u + 1013904223u) | 1u; // (a flip: chopped a new way too)
        if (op == EditOp::PitchUp) part.pitchSemis = std::min (12, part.pitchSemis + 1);
        if (op == EditOp::PitchDown) part.pitchSemis = std::max (-12, part.pitchSemis - 1);
        if (op == EditOp::Swap && part.resound) {} // (done above: the same notes on another sound)
        else if (op == EditOp::Swap && ((part.kind == PK::Melody && part.name == "hook" && part.candidates.size() > 1 && part.variant % 2 == 1)
                                   || (part.kind == PK::Bass && part.name == "808" && part.candidates.size() > 1)))
        {
            // another sound playing the same notes
            ++part.variant;
            part.candidate = (part.candidate + 1) % std::max (1, part.candidates.size());
            part.samplePath = part.candidates[part.candidate];
            part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
        }
        else if (op == EditOp::Swap && part.kind == PK::Melody && (part.name == "hook" || part.name == "vocal chops"))
        {
            // another hook: a new melody over the same chords (chops: every other time, another vocal too)
            std::vector<TrackInfo> tracks;
            { const juce::ScopedLock sl (lock); tracks = status.tracks; }
            const bool chops = part.name == "vocal chops";
            ++part.variant;
            juce::String where;
            const auto chordList = songChords (song, tracks);
            const auto hookSeed = currentSeed * 31u + (juce::uint32) tr * 7919u + (juce::uint32) part.variant;
            if (! chops)
                part.notes = lp::song::hook::write (song, chordList, hookSeed, chops, where);
            else
            {
                // every other time, another vocal too (one with sung syllables)
                if (part.candidates.size() > 1 && part.variant % 2 == 0)
                    for (int tries = 0; tries < part.candidates.size() - 1; ++tries)
                    {
                        const int c = (part.candidate + 1 + tries) % part.candidates.size();
                        auto found = findChopsIn (part.candidates[c]);
                        if (lp::song::chops::sung (found) < 3) continue;
                        part.candidate = c;
                        part.samplePath = part.candidates[c];
                        part.chops = std::move (found);
                        part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
                        break;
                    }
                if (part.chops.empty()) part.chops = findChopsIn (part.samplePath);
                part.notes = lp::song::hook::writeChops (song, chordList, part.chops, hookSeed, where);
            }
            part.remix = "an original hook over your chords (take " + juce::String (part.variant) + "), in the " + where + ". swap: another hook";
        }
        else if (op == EditOp::Swap)
        {
            if (part.kind == PK::Loop && part.candidates.size() > 1)
            {
                // the next one, skipping any you said "not this" to
                for (int tries = 0; tries < part.candidates.size(); ++tries)
                {
                    part.candidate = (part.candidate + 1) % part.candidates.size();
                    const juce::ScopedLock tl (tasteLock);
                    auto t = sampleTaste.find (part.candidates[part.candidate]);
                    if (t == sampleTaste.end() || t->second > 0) break;
                }
                part.samplePath = part.candidates[part.candidate];
                part.regionStart = 0; part.regionBars = 0;
                part.autoTune = part.candidate < part.candidateTunes.size() ? part.candidateTunes[part.candidate] : 0;
                const auto* entry = library.find (part.samplePath);
                const int bars = songBars (part.samplePath, entry != nullptr ? entry->bpm : song.bpm, song.bpm);
                if (bars > 0 && ! part.barSrc.empty())
                {
                    part.loopBars = bars;
                    recut (part, song);
                }
                else if (bars > 0)
                {
                    // keep the same placements, re-cut to the new loop's length
                    std::vector<int> starts;
                    for (auto& sec : song.sections)
                        for (int b : part.loopStartBars)
                            if (b == sec.startBar)
                                for (int x = sec.startBar; x + bars <= sec.startBar + sec.bars; x += bars) starts.push_back (x);
                    part.loopBars = bars;
                    if (! starts.empty()) part.loopStartBars = starts;
                }
                part.source = sourceLabel (part.samplePath) + juce::File (part.samplePath).getFileNameWithoutExtension();
                part.remix = remixText (part, 0.0, song) + arrangementText (part);
            }
            else if (part.kind == PK::Fx)
            {
                juce::StringArray packs;
                for (auto& other : song.parts)
                    if (const auto* e = library.find (other.samplePath)) packs.addIfNotAlreadyThere (e->pack);
                const int next = part.candidate + 1;
                part = makeTransitions (song, currentSeed + 1000u * (juce::uint32) next, packs, currentTarget.genreWords);
                part.candidate = next;
            }
            else if (part.kind == PK::Drums && ! song.drumSamples.empty() && part.candidates.size() > 1)
            {
                part.candidate = (part.candidate + 1) % part.candidates.size();
                refreshUsable();
                auto picks = lp::song::pickFromLibrary (usableLib, currentTarget, currentSeed, {}, part.candidates[part.candidate]);
                song.drumSamples = picks.drums;
                part.source = kitLabel (picks) + picks.drumPack + " kit";
                if (cutKitLoops (song)) part.remix = "drum loops cut into their hits: each row plays its own sound, in the loop's own pattern";
            }
            else if (part.kind == PK::Drums)
            {
                part.variant = (part.variant + 1) % lp::song::kNumStyles; // another coded kit
                part.source = juce::String ("loopwright: ") + lp::song::styleName ((lp::song::Style) part.variant) + " kit";
            }
            else if (part.kind == PK::Loop)
            {
                // nothing else like it in your library: it stays as it is
                const juce::ScopedLock sl (lock);
                status.message = "no other " + juce::String (part.name) + " loop in your library fits this song: add more samples, or try add instrument";
                return;
            }
            else if (part.kind != PK::Bass)
            {
                part.sound = (lp::SoundId) (((int) part.sound + 1) % lp::kNumBuiltIns); // another instrument
                part.source = juce::String ("loopwright: ") + lp::profileFor (part.sound).name;
            }
        }
        juce::AudioBuffer<float> buf;
        if (! lp::song::renderPart (song, part, currentRs, buf, [this] { return threadShouldExit(); })) return;
        // a new file each time, so the one playing right now is never overwritten
        const auto stem = currentFolder.getChildFile ("stems").getChildFile (
            juce::String (tr + 1).paddedLeft ('0', 2) + " " + juce::String (part.name) + " (edit " + juce::String (++editCounter) + ").wav");
        if (! writeStem (stem, buf, currentRs.sampleRate)) return;
        const juce::ScopedLock sl (lock);
        current = song;
        status.song = song;
        status.tracks[(size_t) tr] = info (part, stem, song);
        if (op == EditOp::Notes && status.files.midiFile != juce::File())
            lp::song::writeMidi (song, status.files.midiFile); // "drag midi" gets your pattern too
        ++status.version;
        saveSession();
    }

    // everything needed to open this song again and keep editing it (called with `lock` held)
    // the song as the Ableton helper reads it (tempo, sections for locators, every track's file and notes):
    // rewritten after every change, so the locators and tracks it makes are always the song you have now
    void writePlan()
    {
        if (! currentFolder.isDirectory() || current.parts.empty()) return;
        auto* plan = new juce::DynamicObject();
        plan->setProperty ("title", current.title);
        plan->setProperty ("bpm", current.bpm);
        plan->setProperty ("key", juce::String (lp::noteName (current.key)) + (current.minor ? " minor" : " major"));
        juce::Array<juce::var> secs;
        for (auto& sec : current.sections)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", juce::String (sec.name));
            o->setProperty ("beat", sec.startBar * 4);
            o->setProperty ("bars", sec.bars);
            secs.add (o);
        }
        plan->setProperty ("sections", secs);
        juce::Array<juce::var> stems, tracks;
        for (size_t i = 0; i < status.tracks.size(); ++i)
        {
            stems.add (status.tracks[i].stem.getFullPathName());
            auto* t = new juce::DynamicObject();
            t->setProperty ("name", status.tracks[i].name);
            t->setProperty ("file", status.tracks[i].stem.getFullPathName());
            if (i < current.parts.size() && current.parts[i].kind != lp::song::PartKind::Loop && ! current.parts[i].notes.empty())
            {
                juce::Array<juce::var> notes;
                for (auto& n : current.parts[i].notes) notes.add (juce::Array<juce::var> { n.beat, n.length, n.pitch, n.velocity });
                t->setProperty ("notes", notes);
            }
            tracks.add (t);
        }
        plan->setProperty ("stems", stems);
        plan->setProperty ("tracks", tracks);
        plan->setProperty ("mix", status.files.mixFile.getFullPathName());
        const auto text = juce::JSON::toString (juce::var (plan));
        currentFolder.getChildFile ("plan.json").replaceWithText (text);
        latestPointer().getParentDirectory().createDirectory();
        latestPointer().replaceWithText (text);
    }

    void saveSession()
    {
        writePlan();
        if (! currentFolder.isDirectory()) return;
        namespace F = lp::song::file;
        auto* o = new juce::DynamicObject();
        o->setProperty ("version", 1);
        o->setProperty ("song", F::songToVar (current));
        auto* r = new juce::DynamicObject();
        r->setProperty ("sampleRate", currentRs.sampleRate); r->setProperty ("nostalgia", currentRs.nostalgia);
        r->setProperty ("space", currentRs.space); r->setProperty ("warmth", currentRs.warmth); r->setProperty ("echo", currentRs.echo);
        o->setProperty ("render", r);
        auto* tg = new juce::DynamicObject();
        tg->setProperty ("bpm", currentTarget.bpm); tg->setProperty ("key", currentTarget.key); tg->setProperty ("minor", currentTarget.minor);
        tg->setProperty ("style", (int) currentTarget.style); tg->setProperty ("genreWords", F::strings (currentTarget.genreWords));
        const auto& w = currentTarget.wish;
        tg->setProperty ("wish", F::ints (std::vector<int> { w.dark, w.plucky, w.punchy, w.lofi, w.warm, w.airy }));
        o->setProperty ("target", tg);
        o->setProperty ("seed", (juce::int64) currentSeed);
        o->setProperty ("editCounter", editCounter);
        o->setProperty ("drumPacks", F::strings (currentPicksDrumPacks));
        auto* rf = new juce::DynamicObject();
        rf->setProperty ("valid", currentRef.valid); rf->setProperty ("hasStems", currentRef.hasStems);
        juce::Array<juce::var> bands;
        for (auto& b : currentRef.stemBands) bands.add (F::floats (b.data(), b.size()));
        rf->setProperty ("stemBands", bands);
        o->setProperty ("ref", rf);
        juce::StringArray stems;
        for (auto& t : status.tracks) stems.add (t.stem.getFullPathName());
        o->setProperty ("stems", F::strings (stems));
        o->setProperty ("midi", status.files.midiFile.getFullPathName());
        o->setProperty ("mix", status.files.mixFile.getFullPathName());
        o->setProperty ("plan", status.files.planFile.getFullPathName());
        o->setProperty ("ableton", status.abletonSet.getFullPathName());
        o->setProperty ("used", status.usedSamples);
        {
            juce::StringArray tk;
            for (auto& t : status.takes) tk.add (t.getFullPathName());
            o->setProperty ("takes", F::strings (tk));
        }
        currentFolder.getChildFile ("song.json").replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    // job thread: the open song gets a new name. Its folder and the files named after it are renamed,
    // and every saved path (song.json, the Ableton helper's plan, the other takes) points at the new place.
    void renameOpenSong()
    {
        juce::String title, oldTitle;
        juce::File oldFolder;
        juce::Array<juce::File> takes;
        {
            const juce::ScopedLock sl (lock);
            if (! status.haveSong) return;
            title = pendingTitle.trim().replaceCharacters ("/\\:", "---").substring (0, 60).trim();
            oldTitle = current.title;
            oldFolder = currentFolder;
            takes = status.takes;
        }
        if (title.isEmpty() || title == oldTitle || ! oldFolder.isDirectory()) return;
        const auto base = juce::File::createLegalFileName (title);
        auto newFolder = oldFolder.getSiblingFile (base);
        for (int n = 2; newFolder.exists() && newFolder != oldFolder; ++n)
            newFolder = oldFolder.getSiblingFile (base + " " + juce::String (n));
        if (newFolder != oldFolder && ! oldFolder.moveFileTo (newFolder))
        {
            const juce::ScopedLock sl (lock);
            status.message = "couldn't rename it: is one of its files open in another app?";
            return;
        }
        // the files named after the song ("old name - full mix.wav", "old name.mid", ...)
        const auto oldFileStart = juce::File::createLegalFileName (oldTitle);
        for (const auto& f : newFolder.findChildFiles (juce::File::findFiles, false))
            if (f.getFileName().startsWith (oldFileStart))
                f.moveFileTo (newFolder.getChildFile (juce::File::createLegalFileName (title) + f.getFileName().substring (oldFileStart.length())));
        auto moved = [&] (const juce::File& f) -> juce::File
        {
            if (! f.isAChildOf (oldFolder)) return f;
            auto g = newFolder.getChildFile (f.getRelativePathFrom (oldFolder));
            if (g.getParentDirectory() == newFolder && f.getFileName().startsWith (oldFileStart))
                g = newFolder.getChildFile (juce::File::createLegalFileName (title) + f.getFileName().substring (oldFileStart.length()));
            return g;
        };
        lp::song::Song song;
        lp::song::Rendered files;
        bool hadSet = false;
        {
            const juce::ScopedLock sl (lock);
            current.title = title;
            status.song.title = title;
            currentFolder = newFolder;
            for (auto& t : status.tracks) t.stem = moved (t.stem);
            status.files.folder = newFolder;
            for (auto& st : status.files.stems) st = moved (st);
            status.files.midiFile = moved (status.files.midiFile);
            status.files.mixFile = moved (status.files.mixFile);
            status.files.planFile = moved (status.files.planFile);
            status.abletonSet = moved (status.abletonSet);
            hadSet = status.abletonSet.existsAsFile();
            for (auto& t : status.takes) if (t == oldFolder) t = newFolder;
            status.renamedFrom = oldFolder;
            status.renamedTo = newFolder;
            {
                const auto mapFile = lp::appFolder().getChildFile ("renamed-songs.json");
                auto map = juce::JSON::parse (mapFile);
                if (! map.isObject()) map = juce::var (new juce::DynamicObject());
                map.getDynamicObject()->setProperty (juce::Identifier (oldFolder.getFullPathName().toLowerCase()), newFolder.getFullPathName());
                mapFile.replaceWithText (juce::JSON::toString (map));
            }
            saveSession();
            song = current; files = status.files;
            status.message = "renamed to \"" + title + "\"";
        }
        // the other takes of this song know it by its new folder
        for (auto& f : takes)
        {
            if (f == oldFolder) continue;
            auto v = juce::JSON::parse (f.getChildFile ("song.json"));
            if (auto* obj = v.getDynamicObject())
            {
                juce::StringArray paths;
                for (auto& t : lp::song::file::readStrings (v["takes"])) paths.add (t == oldFolder.getFullPathName() ? newFolder.getFullPathName() : t);
                obj->setProperty ("takes", lp::song::file::strings (paths));
                f.getChildFile ("song.json").replaceWithText (juce::JSON::toString (v));
            }
        }
        // the Ableton set points at the tracks' files: write it again with their new place
        if (hadSet && writeAbletonSet)
            if (const auto als = writeAbletonSet (song, files); als.existsAsFile())
            {
                const juce::ScopedLock sl (lock);
                status.abletonSet = als;
                saveSession();
            }
        const juce::ScopedLock sl (lock);
        ++status.version; // (the locators, markers and MIDI files are made again under the new name)
    }

    // job thread: bring a saved song back (no re-recording: its tracks are already on disk)
    void openSaved (const juce::File& folder)
    {
        namespace F = lp::song::file;
        const auto v = juce::JSON::parse (folder.getChildFile ("song.json"));
        lp::song::Song song;
        if (! F::songFromVar (v["song"], song)) return;
        const auto stems = F::readStrings (v["stems"]);
        if (stems.size() != (int) song.parts.size()) return;
        for (auto& p : stems) if (! juce::File (p).existsAsFile()) return; // moved or deleted: leave it
        // carry on numbering new files after the ones already made (so a new file never replaces an old one)
        editCounter = std::max ((int) v.getProperty ("editCounter", 0), (int) folder.getChildFile ("stems").getNumberOfChildFiles (juce::File::findFiles)) + 1;
        lp::song::RenderSettings rs;
        rs.sampleRate = v["render"].getProperty ("sampleRate", 48000.0); rs.nostalgia = v["render"]["nostalgia"];
        rs.space = v["render"]["space"]; rs.warmth = v["render"]["warmth"]; rs.echo = v["render"]["echo"];
        lp::song::Target tg {};
        tg.bpm = v["target"]["bpm"]; tg.key = v["target"]["key"]; tg.minor = v["target"]["minor"];
        tg.style = (lp::song::Style) (int) v["target"]["style"]; tg.genreWords = F::readStrings (v["target"]["genreWords"]);
        const auto w = F::readInts (v["target"]["wish"]);
        if (w.size() == 6) tg.wish = { w[0], w[1], w[2], w[3], w[4], w[5] };
        lp::song::Profile ref;
        ref.valid = v["ref"]["valid"]; ref.hasStems = v["ref"]["hasStems"];
        if (auto* a = v["ref"]["stemBands"].getArray())
            for (size_t i = 0; i < ref.stemBands.size() && i < (size_t) a->size(); ++i) F::readFloats ((*a)[(int) i], ref.stemBands[i].data(), 10);
        lp::song::Rendered files;
        files.folder = folder;
        for (auto& p : stems) files.stems.add (juce::File (p));
        files.midiFile = juce::File (v["midi"].toString()); files.mixFile = juce::File (v["mix"].toString());
        files.planFile = juce::File (v["plan"].toString());
        files.matchEqDb = song.matchEqDb; files.matchGainDb = song.matchGainDb; files.playbackMakeupDb = song.playbackMakeupDb;
        refreshUsable();
        const juce::ScopedLock sl (lock);
        current = song;
        currentRs = rs;
        currentFolder = folder;
        currentPicksDrumPacks = F::readStrings (v["drumPacks"]);
        currentTarget = tg;
        currentRef = ref;
        currentSeed = (juce::uint32) (juce::int64) v["seed"];
        status.tracks.clear();
        for (int i = 0; i < (int) song.parts.size(); ++i)
            status.tracks.push_back (info (song.parts[(size_t) i], files.stems[i], song));
        ++status.version;
        status.song = song;
        status.usedSamples = v["used"].toString();
        status.takes.clear();
        for (auto& t : F::readStrings (v["takes"])) if (juce::File (t).isDirectory()) status.takes.add (juce::File (t));
        status.take = status.takes.indexOf (folder);
        status.files = files;
        status.abletonSet = juce::File (v["ableton"].toString());
        status.kindCounts.assign (lp::song::kNumLoopKinds, 0);
        for (int k = 1; k < lp::song::kNumLoopKinds; ++k)
            status.kindCounts[(size_t) k] = (int) usableLib.loopsOfKind ((lp::song::LoopKind) k, song.bpm).size();
        status.haveSong = true;
        history.clear();
        status.undoWhat = {};
        status.stage = Stage::Done;
        status.progress = 1.0f;
        status.message = "\"" + song.title + "\" is back, as you left it";
    }

    static bool writeStem (const juce::File& file, const juce::AudioBuffer<float>& buf, double sr)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (file.createOutputStream().release());
        if (os == nullptr) return false;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, 2, 24, {}, 0));
        if (w == nullptr) return false;
        os.release();
        return w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    }

    int editCounter = 0;
    int allMidiVersion = -1;
    int markersVersion = -1, locatorsVersion = -1, flpVersion = -1;
    double markersRate = 0.0;

    // ---------- the producer: which loop plays where, and what happens to it
    enum class Role { Main, Second, Third, Fourth, Bass, DrumLoop, Perc, Pad, Vocal, Fx };

    static std::string baseName (const std::string& n) { const auto sp = n.find (' '); return sp == std::string::npos ? n : n.substr (0, sp); }
    static int sectionNumber (const std::string& n) { const auto sp = n.find (' '); return sp == std::string::npos ? 1 : std::atoi (n.c_str() + sp + 1); }

    static bool plays (Role r, const std::string& base, int n, bool lastChorus, bool kit)
    {
        switch (r)
        {
            case Role::Main:     return base == "intro" || base == "verse" || base == "pre-chorus" || base == "chorus" || base == "outro";
            case Role::Second:   return base == "chorus" || base == "bridge" || (base == "verse" && n >= 2);
            case Role::Third:    return (base == "chorus" && n >= 2) || (base == "pre-chorus" && n >= 2);
            case Role::Fourth:   return base == "verse" || base == "bridge";
            case Role::Bass:     return base == "verse" || base == "pre-chorus" || base == "chorus";
            case Role::DrumLoop: return kit ? (base == "chorus" || (base == "verse" && n >= 2)) : (base == "verse" || base == "pre-chorus" || base == "chorus");
            case Role::Perc:     return base == "pre-chorus" || base == "chorus";
            case Role::Pad:      return base == "intro" || base == "pre-chorus" || base == "bridge" || base == "outro" || lastChorus;
            case Role::Vocal:    return base == "chorus" || base == "bridge";
            case Role::Fx:       return false; // placed to land on each chorus instead
        }
        return false;
    }

    // the matching section of the reference (same kind, same turn), and which of its parts play there
    static std::array<bool, 4> refPresence (const lp::song::Profile& ref, const std::string& sectionName)
    {
        std::array<bool, 4> all { true, true, true, true };
        if (! ref.valid || ! ref.hasStems) return all;
        const auto base = baseName (sectionName);
        std::vector<const lp::song::RefSection*> same;
        for (auto& r : ref.sections) if (r.label == base) same.push_back (&r);
        if (same.empty()) return all;
        auto pr = same[(size_t) ((sectionNumber (sectionName) - 1) % (int) same.size())]->present;
        if (! pr[lp::song::StemMusic] && ! pr[lp::song::StemVocals] && ! pr[lp::song::StemDrums]) return all; // never silence a whole section
        return pr;
    }

    // how the reference balances its parts vs. a typical mix (bass ~3 dB over the drums, music ~2, the lead level with them)
    static std::array<float, 4> balanceFromRef (const lp::song::Profile& ref)
    {
        std::array<float, 4> a { 0, 0, 0, 0 };
        if (! ref.valid || ! ref.hasStems) return a;
        const float d = ref.stemDb[lp::song::StemDrums];
        a[lp::song::StemBass]  = juce::jlimit (-5.0f, 5.0f, (ref.stemDb[lp::song::StemBass] - d) - 3.0f);
        a[lp::song::StemMusic] = juce::jlimit (-5.0f, 5.0f, (ref.stemDb[lp::song::StemMusic] - d) - 2.0f);
        if (ref.vocalsHeard) a[lp::song::StemVocals] = juce::jlimit (-5.0f, 5.0f, ref.stemDb[lp::song::StemVocals] - d);
        return a;
    }

    static int stemFor (Role r)
    {
        switch (r)
        {
            case Role::Bass:     return lp::song::StemBass;
            case Role::DrumLoop: case Role::Perc: return lp::song::StemDrums;
            case Role::Vocal:    return lp::song::StemVocals;
            case Role::Fx:       return -1;
            default:             return lp::song::StemMusic;
        }
    }

    static void arrange (lp::song::Part& p, const lp::song::Song& song, Role role, bool kit, const lp::song::Profile& ref = {}, bool alone = false)
    {
        const int total = song.totalBars();
        p.barSrc.assign ((size_t) total, -1);
        p.barFilter.clear(); p.chopBars.clear(); p.stutterBars.clear(); p.gapBars.clear(); p.swellBars.clear();
        const int L = std::max (1, p.loopBars);
        int lastChorusIdx = -1;
        for (size_t i = 0; i < song.sections.size(); ++i) if (baseName (song.sections[i].name) == "chorus") lastChorusIdx = (int) i;
        for (size_t si = 0; si < song.sections.size(); ++si)
        {
            const auto& sec = song.sections[si];
            const auto base = baseName (sec.name);
            const int n = sectionNumber (sec.name);
            const bool lastChorus = (int) si == lastChorusIdx;
            const bool nextIsChorus = si + 1 < song.sections.size() && baseName (song.sections[si + 1].name) == "chorus";
            const bool nextIsPre = si + 1 < song.sections.size() && baseName (song.sections[si + 1].name) == "pre-chorus";
            const int s0 = sec.startBar, s1 = sec.startBar + sec.bars;
            if (role == Role::Fx)
            {
                // a riser that ends right on the chorus
                if (nextIsChorus)
                    for (int k = 0; k < L; ++k)
                        if (s1 - L + k >= 0 && s1 - L + k < total) p.barSrc[(size_t) (s1 - L + k)] = k;
                continue;
            }
            const auto present = refPresence (ref, sec.name);
            const int stem = stemFor (role);
            // the reference leaves this part out here: so do we (the lead stays if there's anything up front)
            const bool refSaysNo = stem >= 0 && ! present[(size_t) stem]
                                   && ! (role == Role::Main && (present[lp::song::StemMusic] || present[lp::song::StemVocals]));
            // its chords don't agree with the main loop's: it only plays where the main loop is silent
            const bool mainHere = plays (Role::Main, base, n, lastChorus, kit);
            if (plays (role, base, n, lastChorus, kit) && ! refSaysNo && ! (alone && mainHere))
            {
                for (int b = s0; b < s1 && b < total; ++b) p.barSrc[(size_t) b] = (b - s0) % L;
                // the build: the last beat before a chorus drops out
                if (nextIsChorus) p.gapBars.insert (s1 - 1);
                if (role == Role::Main)
                {
                    if (base == "intro")  // a muffled intro that opens up
                        for (int b = s0; b <= s1; ++b) p.barFilter[b] = b == s1 ? 1.0f : 0.12f + 0.88f * (float) (b - s0) / (float) sec.bars;
                    if (base == "outro")  // and closes down at the end
                        for (int b = s0; b <= s1; ++b) p.barFilter[b] = 1.0f - 0.85f * (float) (b - s0) / (float) sec.bars;
                    if (base == "verse" && nextIsPre) p.stutterBars.insert (s1 - 1);
                    if (base == "verse" && n >= 2 && sec.bars >= 8)  // verse 2: one chopped variation near its end
                        p.chopBars.insert (s1 - 2);
                    if (lastChorus && sec.bars >= 16)               // the last chorus: a variation half way
                        p.chopBars.insert (s0 + 7);
                }
                if (role == Role::Pad && base == "outro")
                    for (int b = s0; b <= s1; ++b) p.barFilter[b] = 1.0f - 0.8f * (float) (b - s0) / (float) sec.bars;
                if (role == Role::Second && base == "bridge") // the bridge: the second sound, muffled and far away
                    for (int b = s0; b <= s1; ++b) p.barFilter[b] = b == s1 ? 1.0f : 0.4f;
            }
            else if (nextIsChorus && (role == Role::Second || (role == Role::Pad)) && s1 - 1 >= 0)
                p.swellBars.insert (s1 - 1); // a reversed swell rising into the chorus
        }
        // gaps and swells only where the part has something to do
        for (auto it = p.gapBars.begin(); it != p.gapBars.end();)
            it = (*it >= 0 && *it < total && p.barSrc[(size_t) *it] >= 0) ? std::next (it) : p.gapBars.erase (it);
    }

    // ---------- which packs songs may use. WAVS packs start switched off (their licenses differ:
    // switch on the royalty-free ones); everything else starts on
public:
    struct PackRow { juce::String name; int source = 0; int count = 0; bool on = true; juce::StringArray samples; }; // samples: its file names (for search)

    std::vector<PackRow> packRows()
    {
        const juce::ScopedLock sl (lock);
        loadSources();
        std::map<std::pair<int, juce::String>, int> counts;
        std::map<std::pair<int, juce::String>, juce::StringArray> names;
        for (auto& e : library.all())
        {
            const std::pair<int, juce::String> k { (int) lp::song::Library::sourceOf (e.path), e.pack };
            ++counts[k];
            names[k].add (juce::File (e.path).getFileNameWithoutExtension());
        }
        std::vector<PackRow> rows;
        for (auto& [k, n] : counts) rows.push_back ({ k.second, k.first, n, packOn (k.first, k.second), std::move (names[k]) });
        return rows;
    }

    void setPackOn (int source, const juce::String& pack, bool on)
    {
        const juce::ScopedLock sl (lock);
        loadSources();
        const auto id = juce::String (source) + "|" + pack;
        packsOn.removeString (id); packsOff.removeString (id);
        (on ? packsOn : packsOff).add (id);
        auto obj = std::make_unique<juce::DynamicObject>();
        juce::Array<juce::var> a, b;
        for (auto& x : packsOn) a.add (x);
        for (auto& x : packsOff) b.add (x);
        obj->setProperty ("on", a);
        obj->setProperty ("off", b);
        sourcesFile().replaceWithText (juce::JSON::toString (juce::var (obj.release()), true));
    }

private:
    static juce::File sourcesFile() { return lp::appFolder().getChildFile ("sources.json"); }
    juce::StringArray packsOn, packsOff;
    bool sourcesLoaded = false;
    lp::song::Library usableLib;

    void loadSources()
    {
        if (sourcesLoaded) return;
        sourcesLoaded = true;
        const auto v = juce::JSON::parse (sourcesFile());
        if (auto* a = v["on"].getArray()) for (auto& x : *a) packsOn.add (x.toString());
        if (auto* a = v["off"].getArray()) for (auto& x : *a) packsOff.add (x.toString());
    }

    bool packOn (int source, const juce::String& pack) const
    {
        const auto id = juce::String (source) + "|" + pack;
        if (packsOff.contains (id)) return false;
        if (packsOn.contains (id)) return true;
        return source != (int) lp::song::Library::Source::Wavs;
    }

    void refreshUsable()
    {
        const juce::ScopedLock sl (lock);
        loadSources();
        usableLib = library.onlyWhere ([this] (const lp::song::LibraryEntry& e) { return packOn ((int) lp::song::Library::sourceOf (e.path), e.pack); });
    }

    // ---------- transitions: FX from your library at the right spots
    lp::song::Part makeTransitions (const lp::song::Song& song, juce::uint32 seed, const juce::StringArray& preferPacks,
                                    const juce::StringArray& genreWords)
    {
        using SK = lp::song::SampleKind;
        lp::song::Part p;
        p.name = "transitions";
        p.kind = lp::song::PartKind::Fx;
        juce::Random rng ((juce::int64) seed * 97 + 11);
        // a couple of choices per kind, best fits first (same packs as the song, its genre), so it varies
        auto choose = [&] (SK k, int howMany)
        {
            std::vector<std::pair<float, const lp::song::LibraryEntry*>> pool;
            for (auto* e : usableLib.fxOfKind (k))
            {
                float sc = rng.nextFloat() * 2.0f + (preferPacks.contains (e->pack) ? 3.0f : 0.0f);
                for (auto& w : genreWords) if (e->path.containsIgnoreCase (w)) { sc += 2.0f; break; }
                pool.push_back ({ sc, e });
            }
            std::sort (pool.begin(), pool.end(), [] (auto& a, auto& b) { return a.first > b.first; });
            juce::StringArray out;
            for (size_t i = 0; i < pool.size() && out.size() < howMany; ++i) out.add (pool[i].second->path);
            return out;
        };
        const auto risers = choose (SK::Riser, 2), reverses = choose (SK::ReverseFx, 2), impacts = choose (SK::Impact, 2),
                   crashes = choose (SK::Crash, 1), downs = choose (SK::Downlifter, 2), subs = choose (SK::SubDrop, 1);
        auto pick = [] (const juce::StringArray& a, int i) { return a.isEmpty() ? juce::String() : a[i % a.size()]; };
        auto add = [&] (const juce::String& path, double beat, bool peak, float db)
        {
            if (path.isNotEmpty() && beat >= 0) p.fxHits.push_back ({ path, beat, peak, db });
        };
        int chorusNo = 0, chorusCount = 0;
        for (auto& sec : song.sections) chorusCount += baseName (sec.name) == "chorus";
        for (size_t si = 0; si < song.sections.size(); ++si)
        {
            const auto& sec = song.sections[si];
            const auto base = baseName (sec.name);
            const double at = sec.startBar * 4.0;
            if (base == "chorus")
            {
                const bool last = ++chorusNo == chorusCount;
                // into it: a riser (or a reverse swell, taking turns); the last chorus gets both
                const bool useReverse = ! reverses.isEmpty() && (chorusNo % 2 == 0 || risers.isEmpty());
                // (levels: how loud each one's loudest moment is, under the music)
                if (useReverse) add (pick (reverses, chorusNo), at, true, -30.0f);
                else            add (pick (risers, chorusNo), at, true, -29.0f);
                if (last && ! useReverse) add (pick (reverses, chorusNo + 1), at, true, -33.0f);
                // on the "one": impact, crash, sub drop
                add (pick (impacts, chorusNo), at, false, -27.0f);
                add (pick (crashes, 0), at, false, -32.0f);
                if (last || chorusNo == 1) add (pick (subs, 0), at, false, -28.0f);
            }
            else if (base == "bridge" || base == "outro" || (base == "verse" && sectionNumber (sec.name) >= 2))
                add (pick (downs, (int) si), at, false, -33.0f); // the energy drops: a downlifter
            else if (base == "verse" && si > 0)
                add (! reverses.isEmpty() ? pick (reverses, 0) : pick (crashes, 0), at, ! reverses.isEmpty(), -34.0f); // a small lift out of the intro
        }
        int n = (int) p.fxHits.size();
        p.source = n > 0 ? "library: " + juce::String (n) + " transition fx" : juce::String();
        juce::StringArray kinds;
        if (! risers.isEmpty()) kinds.add ("risers landing on each chorus");
        if (! reverses.isEmpty()) kinds.add ("reverse swells");
        if (! impacts.isEmpty() || ! crashes.isEmpty()) kinds.add ("impacts / crashes on the downbeat");
        if (! subs.isEmpty()) kinds.add ("sub drops");
        if (! downs.isEmpty()) kinds.add ("downlifters where the energy drops");
        p.remix = "placed by Loopwright: " + kinds.joinIntoString (", ") + ". swap for a different set";
        p.candidate = 0;
        return p;
    }

    // after a swap: the same plan, re-cut to the new loop's length
    static void recut (lp::song::Part& p, const lp::song::Song& song)
    {
        const int L = std::max (1, p.loopBars);
        for (auto& sec : song.sections)
            for (int b = sec.startBar; b < sec.startBar + sec.bars && b < (int) p.barSrc.size(); ++b)
                if (p.barSrc[(size_t) b] >= 0) p.barSrc[(size_t) b] = (b - sec.startBar) % L;
    }

    static juce::String arrangementText (const lp::song::Part& p)
    {
        juce::StringArray t;
        if (! p.barFilter.empty())   t.add ("filter sweeps");
        if (! p.chopBars.empty())    t.add ("chopped variations");
        if (! p.stutterBars.empty()) t.add ("stutters");
        if (! p.swellBars.empty())   t.add ("reversed swells into the chorus");
        if (! p.gapBars.empty())     t.add ("drop-outs before the chorus");
        return t.isEmpty() ? juce::String() : ". produced: " + t.joinIntoString (", ");
    }

    // a loop's length in the SONG's bars: whole bars at its own tempo, at the nearest of half / normal / double speed
    static int songBars (const juce::String& path, double fileBpm, double songBpm)
    {
        const int fileBars = loopBars (path, fileBpm);
        if (fileBars <= 0 || fileBpm <= 0) return 0;
        double m = 1.0;
        for (double mm : { 0.5, 1.0, 2.0 }) if (std::abs (fileBpm * mm - songBpm) < std::abs (fileBpm * m - songBpm)) m = mm;
        const double bars = fileBars * m;
        return bars >= 1.0 && std::abs (bars - std::round (bars)) < 1e-6 ? (int) bars : 0;
    }

    // how many whole bars a loop lasts at a tempo (0 if it isn't whole bars, within 1.5%)
    static int loopBars (const juce::String& path, double bpm)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (path)));
        if (rd == nullptr || rd->sampleRate <= 0) return 0;
        const double bars = (double) rd->lengthInSamples / rd->sampleRate * bpm / 240.0;
        for (int b : { 1, 2, 4, 8, 16 })
            if (std::abs (bars - b) / b < 0.015) return b;
        return 0;
    }

public:
    // the newest finished song, for playing along with the DAW (taken once by the processor)
    std::shared_ptr<juce::AudioBuffer<float>> takeFinishedMix (double& bpm)
    {
        const juce::ScopedLock sl (lock);
        bpm = finishedBpm;
        return std::move (finishedMix);
    }

private:
    std::shared_ptr<juce::AudioBuffer<float>> finishedMix;
    double finishedBpm = 90.0;
    juce::CriticalSection lock;
    Status status;
    lp::song::Library library;
    juce::Array<juce::File> scanFolders;
    bool pendingScan = false, useSamples = true, samplesOnly = false;
    lp::song::Song current;
    lp::song::RenderSettings currentRs;
    juce::File currentFolder;
    juce::StringArray currentPicksDrumPacks;
    lp::song::Target currentTarget {};
    lp::song::Profile currentRef;
    juce::uint32 currentSeed = 1;
    std::vector<std::pair<int, EditOp>> edits;
    std::map<int, std::pair<int, int>> pendingRegion;
    std::vector<std::pair<int, std::pair<std::vector<std::pair<int, int>>, bool>>> pendingSilence;
    std::vector<std::pair<int, std::array<double, 4>>> pendingMoves; // track -> src0, src1, dst, copy
    std::vector<std::pair<int, std::array<int, 5>>> pendingCopies; // track -> src start, src bars, dst start, dst bars, move // track -> bars, deleted (or back)
    std::map<int, GrainSettings> pendingGrains;
    std::map<int, std::vector<lp::song::Note>> pendingNotes;
    std::map<int, std::pair<std::vector<lp::song::ChopSlice>, std::vector<int>>> pendingChops;
    std::map<int, lp::song::VocalTune> pendingTune;
    double pendingBpm = 0.0;
    std::tuple<juce::File, juce::String, juce::String> pendingSung;
    bool pendingSungIsVocal = true, pendingSungReplace = false;
    juce::String pendingSungSource;
    mutable std::map<int, float> kitGain; // (drumHits) each drum track's kit loudness
    std::map<int, std::pair<int, int>> pendingDrumSwap;
    std::map<int, std::map<int, lp::song::VoiceFx>> pendingVoiceFx; // track -> note -> settings, waiting to be recorded
    int chordsVersion = -1;
    std::pair<int, int> pendingFromTake { -1, -1 };
    std::vector<lp::song::arrange::Item> pendingPlan;
    float pendingFeel = 1.0f;
    juce::File pendingOwnVocal;
    bool pendingTuneHard = false;
    juce::String chordsSummary;
    juce::String drumSwapName; // the drum sound just swapped in (for the editor to show)
    int drumSwapCount = 0;
    Task task = Task::None;
    juce::File pendingReference;
    juce::String pendingTitle;
    lp::song::Options options;
    lp::song::RenderSettings settings;
    lp::Weather weather;
};
