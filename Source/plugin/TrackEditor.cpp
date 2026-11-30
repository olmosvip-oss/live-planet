#include "PluginEditor.h"

using namespace juce;
using lp::ui::font;

// EDIT: one track at a time, like a sampler. Its sample on a dark screen (drag to choose which bars play),
// a row of dials for its own mix and effects, and the remix tools.

TrackEditor::TrackEditor (LivePlanetProcessor& p, const lp::ui::Theme*& theme)
    : proc (p), th (theme), drumGrid (p, theme), noteGrid (p, theme),
      dragMidi ("drag midi", [this] { auto st = proc.songJob.getStatus(); return st.haveSong ? StringArray (st.files.folder.getFullPathName()) : StringArray(); }),
      dragTrack ("drag track", [this] { auto st = proc.songJob.getStatus();
                                        return st.haveSong && track < (int) st.tracks.size() ? StringArray (st.tracks[(size_t) track].stem.getFullPathName()) : StringArray(); })
{
    // drags the dry track, or with Print FX on, the track with its own effects recorded into it
    dragTrack.filesToDrag = [this] { const auto f = proc.fileToDrag (track); return f.existsAsFile() ? StringArray (f.getFullPathName()) : StringArray(); };
    printFx.setClickingTogglesState (false);
    printFx.setTooltip ("On: dragging this track gives it to you as you hear it, with its reverb, echo, warmth, nostalgia, chorus, tone, volume and pan recorded in (on by itself when you use any effect). Off: the dry track.");
    printFx.onClick = [this]
    {
        auto& m = proc.studio.mix[(size_t) track];
        const bool on = m.printsFx();
        m.dragDry = on;          // on -> you want it dry
        m.printFx = ! on;        // off -> print it, even with no effects (volume and pan)
        repaint();
    };
    bypassFx.setTooltip ("Switch this track's effects off for now (reverb, echo, warmth, nostalgia, chorus, tone), to hear it with and without them. Your settings stay; click again to bring them back.");
    bypassFx.onClick = [this]
    {
        auto& m = proc.studio.mix[(size_t) jlimit (0, StudioPlayer::maxTracks - 1, track)];
        m.fxBypass = ! m.fxBypass.load();
        repaint();
    };
    addAndMakeVisible (bypassFx);
    addAndMakeVisible (hFx);
    addAndMakeVisible (hGrains);
    dragMidi.filesToDrag = [this] { const auto f = proc.songJob.partMidi (track); return f.existsAsFile() ? StringArray (f.getFullPathName()) : StringArray(); };
    dragMidi.setTooltip ("This part's notes as MIDI: drop it on a MIDI track to play it with your own instrument");
    addChildComponent (dragMidi);
    addAndMakeVisible (dragTrack);
    addChildComponent (drumGrid);
    addChildComponent (noteGrid);
    noteGrid.onToggleBig = [this] { noteBig = ! noteBig; noteGrid.setBig (noteBig); resized(); repaint(); };
    noteGrid.setBig (noteBig);
    sliceBtn.setTooltip ("Turn this drum loop into hits you can edit on the drum grid: kick, snare, hats, each with its own sound from the loop");
    sliceBtn.onClick = [this] { proc.songJob.editTrack (track, SongJob::EditOp::SliceDrums); };
    sliceBtn.setWantsKeyboardFocus (false);
    addChildComponent (sliceBtn);
    vocalBtn.setTooltip ("This vocal's chain: EQ, compress, saturate, de-ess, air & width, delay and reverb. Analyze sets it up for you.");
    vocalBtn.getProperties().set ("primary", true);
    vocalBtn.setWantsKeyboardFocus (false);
    vocalBtn.onClick = [this]
    {
        auto* top = lp::ui::overlayHost (this);
        if (top == nullptr) return;
        SafePointer<TrackEditor> self (this);
        vocalPanel = std::make_unique<VocalPanel> (proc, track, [self]
        {
            MessageManager::callAsync ([self] { if (self != nullptr) self->vocalPanel.reset(); });
        });
        top->addAndMakeVisible (*vocalPanel);
        vocalPanel->setBounds (top->getLocalBounds());
        vocalPanel->toFront (true);
    };
    addChildComponent (vocalBtn);
    chopBtn.setTooltip ("This vocal's chops as 16 pads: play them with your mouse, computer keys or a MIDI controller, record what you play, and move the chops on the waveform");
    chopBtn.getProperties().set ("primary", true);
    chopBtn.setWantsKeyboardFocus (false);
    chopBtn.onClick = [this]
    {
        auto* top = lp::ui::overlayHost (this);
        if (top == nullptr) return;
        SafePointer<TrackEditor> self (this);
        chopPanel = std::make_unique<ChopPanel> (proc, track, [self]
        {
            MessageManager::callAsync ([self] { if (self != nullptr) self->chopPanel.reset(); });
        });
        top->addAndMakeVisible (*chopPanel);
        chopPanel->setBounds (top->getLocalBounds());
        chopPanel->toFront (true);
        chopPanel->grabKeyboardFocus();
    };
    addChildComponent (chopBtn);
    tuneBtn.setTooltip ("Your tuned vocal's Auto-tune: key and scale, retune speed, humanize, the notes it tunes to, and its pitch line");
    tuneBtn.getProperties().set ("primary", true);
    tuneBtn.setWantsKeyboardFocus (false);
    tuneBtn.onClick = [this]
    {
        auto* top = lp::ui::overlayHost (this);
        if (top == nullptr) return;
        SafePointer<TrackEditor> self (this);
        tunePanel = std::make_unique<TunePanel> (proc, track, [self]
        {
            MessageManager::callAsync ([self] { if (self != nullptr) self->tunePanel.reset(); });
        });
        top->addAndMakeVisible (*tunePanel);
        tunePanel->setBounds (top->getLocalBounds());
        tunePanel->toFront (true);
        tunePanel->grabKeyboardFocus();
    };
    addChildComponent (tuneBtn);
    drumPadsBtn.setTooltip ("Your kit on pads: play the drums with your mouse, computer keys or a MIDI controller, and record what you play into the drums");
    drumPadsBtn.getProperties().set ("primary", true);
    drumPadsBtn.setWantsKeyboardFocus (false);
    drumPadsBtn.onClick = [this]
    {
        auto* top = lp::ui::overlayHost (this);
        if (top == nullptr) return;
        SafePointer<TrackEditor> self (this);
        drumPadPanel = std::make_unique<DrumPadPanel> (proc, track, [self]
        {
            MessageManager::callAsync ([self] { if (self != nullptr) self->drumPadPanel.reset(); });
        });
        top->addAndMakeVisible (*drumPadPanel);
        drumPadPanel->setBounds (top->getLocalBounds());
        drumPadPanel->toFront (true);
        drumPadPanel->grabKeyboardFocus();
    };
    addChildComponent (drumPadsBtn);
    drumGrid.onToggleBig = [this] { drumBig = ! drumBig; drumGrid.setBig (drumBig); resized(); repaint(); };
    drumGrid.setBig (drumBig);
    auto mixOf = [this] (int t) -> StudioPlayer::Mix& { return proc.studio.mix[(size_t) jlimit (0, StudioPlayer::maxTracks - 1, t)]; };
    // (with a drum picked in the drum editor, they're that drum's own settings instead)
    addDial ("volume", -30.0, 6.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[0] : mixOf (t).gainDb; }, 72);
    addDial ("pan", -1.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[1] : mixOf (t).pan; }, 64);
    addDial ("tone", -1.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[2] : mixOf (t).tone; }, 64);
    addDial ("space", 0.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[3] : mixOf (t).space; }, 64);
    addDial ("echo", 0.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[4] : mixOf (t).echo; }, 64);
    addDial ("warmth", 0.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[5] : mixOf (t).warmth; }, 64);
    addDial ("nostalgia", 0.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[6] : mixOf (t).nostalgia; }, 64);
    addDial ("chorus", 0.0, 1.0, [this, mixOf] (int t) -> std::atomic<float>& { return voice >= 0 ? voiceVals[7] : mixOf (t).chorus; }, 64);
    drumGrid.onPickVoice = [this] (int note) { pickVoice (note); };
    voiceChip.getProperties().set ("primary", true);
    voiceChip.setWantsKeyboardFocus (false);
    voiceChip.onClick = [this] { pickVoice (-1); };
    addChildComponent (voiceChip);
    // the grains row: re-records the track when you let go of a dial
    addGrainDial ("grains", 0.0, 1.0, &grains.amount, 76);
    addGrainDial ("size", 10.0, 500.0, &grains.sizeMs, 64);
    addGrainDial ("rate", 0.0, 3.0, &grainRateF, 64).s.setRange (0.0, 3.0, 1.0);
    addGrainDial ("chaos", 0.0, 1.0, &grains.chaos, 64);
    addGrainDial ("position", 0.0, 1.0, &grains.position, 64);

    auto count = [this] { return (int) proc.songJob.getStatus().tracks.size(); };
    prev.onClick = [this, count] { if (count() > 0) select ((track + count() - 1) % count()); };
    next.onClick = [this, count] { if (count() > 0) select ((track + 1) % count()); };
    swap.onClick = [this] { proc.songJob.editTrack (track, SongJob::EditOp::Swap); };
    rev.onClick = [this] { proc.songJob.editTrack (track, SongJob::EditOp::Reverse); };
    pitchDown.onClick = [this] { proc.songJob.editTrack (track, SongJob::EditOp::PitchDown); };
    pitchUp.onClick = [this] { proc.songJob.editTrack (track, SongJob::EditOp::PitchUp); };
    mute.onClick = [this] { auto& m = proc.studio.mix[(size_t) track]; m.mute = ! m.mute.load(); repaint(); };
    solo.onClick = [this] { auto& m = proc.studio.mix[(size_t) track]; m.solo = ! m.solo.load(); repaint(); };
    swap.getProperties().set ("primary", true);
    love.setTooltip ("Love this sound: later songs lean toward it, its pack, and sounds like it");
    mute.getProperties().set ("warn", true);
    notThis.getProperties().set ("warn", true);
    notThis.setTooltip ("Not this: swaps it now, and it won't be picked again");
    love.onClick = [this] { proc.songJob.rateTrack (track, 1); };
    notThis.onClick = [this] { proc.songJob.rateTrack (track, -1); };
    for (auto* b : { &prev, &next, &swap, &rev, &pitchDown, &pitchUp, &mute, &solo, &printFx, &bypassFx, &love, &notThis, &moreTrack })
    {
        b->setWantsKeyboardFocus (false);
        b->setMouseClickGrabsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    // Love it, Not this and Reverse: in one menu
    for (auto* b : { &love, &notThis, &rev }) b->setVisible (false);
    moreTrack.setTooltip ("Love it, Not this (swap it, never again) or Reverse");
    moreTrack.onClick = [this]
    {
        PopupMenu m;
        m.addItem (1, "Love it (more like this in every later song)");
        m.addItem (2, "Not this (swap it now, never picked again)");
        m.addSeparator();
        m.addItem (3, "Reverse it");
        SafePointer<TrackEditor> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&moreTrack), [this, self] (int r)
        {
            if (self == nullptr) return;
            if (r == 1) love.onClick(); else if (r == 2) notThis.onClick(); else if (r == 3) rev.onClick();
        });
    };
}

TrackEditor::Dial& TrackEditor::addGrainDial (const char* name, double lo, double hi, float* local, int size)
{
    auto& d = addDial (name, lo, hi, {}, size, 1);
    d.local = local;
    const String n (name);
    d.s.textFromValueFunction = [n] (double v)
    {
        if (n == "size") return String (roundToInt (v)) + " ms";
        if (n == "rate") { static const char* r[] = { "1/4", "1/8", "1/16", "1/32" }; return String (r[jlimit (0, 3, roundToInt (v))]); }
        return String (roundToInt (v * 100.0)) + " %";
    };
    auto* raw = &d;
    d.s.onValueChange = [raw] { *raw->local = (float) raw->s.getValue(); };
    d.s.onDragEnd = [this]
    {
        grains.rate = jlimit (0, 3, roundToInt (grainRateF));
        proc.songJob.setGrains (track, grains);
    };
    return d;
}

TrackEditor::Dial& TrackEditor::addDial (const char* name, double lo, double hi, std::function<std::atomic<float>& (int)> value, int size, int row)
{
    auto d = std::make_unique<Dial>();
    d->value = std::move (value);
    d->row = row;
    auto& s = d->s;
    s.setName (name);
    s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    s.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
    s.setRange (lo, hi, 0.0);
    s.getProperties().set ("size", size);
    s.setMouseDragSensitivity (220);
    s.setDoubleClickReturnValue (true, lo < 0.0 && hi > 0.0 ? 0.0 : lo);
    const bool db = String (name) == "volume", bipolar = lo < 0.0 && hi > 0.0 && ! db;
    s.textFromValueFunction = [db, bipolar] (double v)
    {
        if (db) return (v > 0.05 ? "+" : "") + String (v, 1) + " dB";
        if (bipolar) return (v > 0.005 ? "+" : "") + String (roundToInt (v * 100.0)) + " %";
        return String (roundToInt (v * 100.0)) + " %";
    };
    auto* raw = d.get();
    s.onValueChange = [this, raw]
    {
        if (! raw->value) return;
        raw->value (track).store ((float) raw->s.getValue());
        if (voice >= 0) { voiceDirty = true; voiceLiveDirty = true; voiceChangedAt = Time::getMillisecondCounter(); } // a drum's own: heard live at once, recorded once you stop turning
    };
    s.setWantsKeyboardFocus (false);
    addAndMakeVisible (s);
    dials.push_back (std::move (d));
    return *dials.back();
}

// pick one drum of the kit (-1: back to the whole track): the mix dials show its own effects
void TrackEditor::pickVoice (int note)
{
    sendVoice(); // the drum you were shaping keeps what you set
    voice = note;
    drumGrid.setPickedVoice (note);
    if (note >= 0)
    {
        const auto f = proc.songJob.voiceFxOf (track, note);
        const float v[] = { f.gainDb, f.pan, f.tone, f.space, f.echo, f.warmth, f.nostalgia, f.chorus };
        for (size_t i = 0; i < voiceVals.size(); ++i) voiceVals[i] = v[i];
        static const std::map<int, const char*> names = { { 49, "CRASH" }, { 46, "OPEN HAT" }, { 42, "HAT" }, { 39, "CLAP" }, { 38, "SNARE" },
                                                          { 45, "TOM" }, { 70, "PERC" }, { 37, "RIM" }, { 36, "KICK" } };
        auto it = names.find (note);
        voiceChip.setButtonText (String (it != names.end() ? it->second : "DRUM") + "  x");
        voiceChip.setTooltip ("These knobs shape only this drum. Click to go back to the whole drum track.");
    }
    voiceChip.setVisible (note >= 0);
    bypassFx.setVisible (note < 0);
    for (auto& d : dials)
        if (d->value && d->local == nullptr) d->s.setValue ((double) d->value (track).load(), dontSendNotification);
    repaint();
}

void TrackEditor::sendVoice()
{
    if (! voiceDirty || voice < 0) return;
    voiceDirty = false;
    lp::song::VoiceFx f;
    f.gainDb = voiceVals[0]; f.pan = voiceVals[1]; f.tone = voiceVals[2]; f.space = voiceVals[3];
    f.echo = voiceVals[4]; f.warmth = voiceVals[5]; f.nostalgia = voiceVals[6]; f.chorus = voiceVals[7];
    proc.songJob.setVoiceFx (track, voice, f);
}

void TrackEditor::select (int t)
{
    if (t != track) { drumGrid.stopLoop(); noteGrid.stopLoop(); drumGrid.forgetKit(); noteGrid.forgetSound(); } // another track: the loop stops, its sounds load again
    if (t != track && voice >= 0) pickVoice (-1); // (before the track changes: what you set goes to the old one)
    const int n = (int) proc.songJob.getStatus().tracks.size();
    track = n > 0 ? jlimit (0, n - 1, t) : 0;
    const auto st = proc.songJob.getStatus();
    if (track < (int) st.tracks.size()) { grains = st.tracks[(size_t) track].grains; grainRateF = (float) grains.rate; }
    for (auto& d : dials)
        d->s.setValue (d->local != nullptr ? (double) *d->local : (double) d->value (track).load(), dontSendNotification);
    dragFrom = dragTo = -1;
    {
        const auto pv = proc.songJob.partView (track);
        using PK = lp::song::PartKind;
        notesTrack = pv.valid && (pv.midi || ((pv.kind == PK::Bass || pv.kind == PK::Melody) && ! pv.notes.empty() && ! pv.name.startsWith ("vocal (") && ! pv.name.startsWith ("layer (")));
    }
    // (the two editors share the live player: only the one showing loads its sounds)
    if (showingDrums()) drumGrid.load (track);
    if (notesTrack) noteGrid.load (track);
    resized(); // a drum or note track lays out around its editor
    repaint();
}

// a drum track made from hits (not an audio loop): its pattern can be drawn
bool TrackEditor::showingDrums() const
{
    return proc.songJob.kindOf (track) == lp::song::PartKind::Drums;
}

void TrackEditor::refresh()
{
    // a drum's own effects as you turn them: its hit made again in the background and swapped into the live
    // kit, so the drum loop plays it straight away
    if (voiceLiveDirty && voice >= 0 && ! voiceRendering->load())
    {
        voiceLiveDirty = false;
        lp::song::VoiceFx f;
        f.gainDb = voiceVals[0]; f.pan = voiceVals[1]; f.tone = voiceVals[2]; f.space = voiceVals[3];
        f.echo = voiceVals[4]; f.warmth = voiceVals[5]; f.nostalgia = voiceVals[6]; f.chorus = voiceVals[7];
        *voiceRendering = true;
        ++proc.printsRunning; // (the plugin waits for this before closing)
        Thread::launch ([&pr = proc, busy = voiceRendering, t = track, note = voice, f]
        {
            if (auto b = pr.songJob.drumHitWith (t, note, f)) pr.liveDrums.setHit (note, std::move (b));
            *busy = false;
            --pr.printsRunning;
        });
    }
    // a drum's own effects: re-recorded a moment after you stop turning
    if (voiceDirty && Time::getMillisecondCounter() - voiceChangedAt > 300
        && std::none_of (dials.begin(), dials.end(), [] (const std::unique_ptr<Dial>& d) { return d->s.isMouseButtonDown(); }))
        sendVoice();
    if (voice >= 0 && ! showingDrums()) pickVoice (-1);
    const auto st = proc.songJob.getStatus();
    if (st.version != version) { version = st.version; select (track); }
    if (showingDrums()) drumGrid.refresh();
    if (notesTrack) noteGrid.refresh();
    {
        const auto& m = proc.studio.mix[(size_t) jlimit (0, StudioPlayer::maxTracks - 1, track)];
        const int rated = proc.songJob.ratingOf (track);
        mute.setToggleState (m.mute.load(), dontSendNotification);
        solo.setToggleState (m.solo.load(), dontSendNotification);
        bypassFx.setToggleState (m.fxBypass.load(), dontSendNotification);
        if (bypassFx.getButtonText() != (m.fxBypass.load() ? "Bypassed" : "Bypass")) bypassFx.setButtonText (m.fxBypass.load() ? "Bypassed" : "Bypass");
        const bool prints = m.printsFx();
        printFx.setToggleState (prints, dontSendNotification);
        if (printFx.getButtonText() != (prints ? "FX: printed" : "FX: dry")) printFx.setButtonText (prints ? "FX: printed" : "FX: dry");
        // record it with its effects in the background a moment after you stop turning knobs, so it's ready when you drag
        String key;
        for (float v : { m.gainDb.load(), m.pan.load(), m.tone.load(), m.space.load(), m.echo.load(), m.warmth.load(), m.nostalgia.load(), m.chorus.load() })
            key << String (v, 3) << ",";
        key << track << "," << version << "," << (int) prints;
        if (key != fxKey) { fxKey = key; fxKeyAt = Time::getMillisecondCounter(); fxPrinted = false; }
        if (prints && ! fxPrinted && Time::getMillisecondCounter() - fxKeyAt > 1200 && proc.printsRunning.load() == 0)
        {
            fxPrinted = true;
            ++proc.printsRunning;
            juce::Thread::launch ([&pr = proc, t = track] { pr.fileToDrag (t); --pr.printsRunning; });
        }
        love.setToggleState (rated > 0, dontSendNotification);
        notThis.setToggleState (rated < 0, dontSendNotification);
    }
    for (auto& d : dials)
        if (d->value && ! d->s.isMouseButtonDown() && std::abs (d->s.getValue() - d->value (track).load()) > 1e-4)
            d->s.setValue (d->value (track).load(), dontSendNotification);
    repaint();
}

Rectangle<float> TrackEditor::screen() const
{
    if (dockPage == 0) return { 0.0f, 62.0f, (float) getWidth(), jmax (60.0f, (float) getHeight() - 62.0f - 32.0f) };
    if (dockPage >= 1) return { 0.0f, 58.0f, (float) getWidth(), 0.0f };
    return { 0.0f, 70.0f, (float) getWidth(), 236.0f };
}

const std::vector<float>& TrackEditor::peaksFor (const File& f, bool wholeSong)
{
    auto key = f.getFullPathName();
    auto it = peakCache.find (key);
    if (it != peakCache.end()) return it->second;
    std::vector<float> peaks;
    AudioFormatManager fm;
    fm.registerBasicFormats();
    if (std::unique_ptr<AudioFormatReader> rd { fm.createReaderFor (f) })
    {
        constexpr int cols = 900;
        const auto len = std::min<int64> (rd->lengthInSamples, (int64) (rd->sampleRate * (wholeSong ? 600.0 : 120.0)));
        peaks.resize (cols, 0.0f);
        for (int c = 0; c < cols; ++c)
        {
            Range<float> lvl[2];
            const auto from = len * c / cols, to = len * (c + 1) / cols;
            rd->readMaxLevels (from, (int) std::max<int64> (1, to - from), lvl, (int) std::min (2u, rd->numChannels));
            peaks[(size_t) c] = std::max (std::max (std::abs (lvl[0].getStart()), std::abs (lvl[0].getEnd())),
                                          rd->numChannels > 1 ? std::max (std::abs (lvl[1].getStart()), std::abs (lvl[1].getEnd())) : 0.0f);
        }
    }
    if (peakCache.size() > 24) peakCache.clear();
    return peakCache[key] = peaks;
}

int TrackEditor::barAt (float x) const
{
    const auto st = proc.songJob.getStatus();
    if (track >= (int) st.tracks.size()) return 0;
    const int L = std::max (1, st.tracks[(size_t) track].loopBars);
    auto s = screen().reduced (24.0f, 40.0f);
    return jlimit (0, L - 1, (int) ((x - s.getX()) / s.getWidth() * (float) L));
}

void TrackEditor::mouseDown (const MouseEvent& e)
{
    const auto st = proc.songJob.getStatus();
    if (track < (int) st.tracks.size() && st.tracks[(size_t) track].isLoop && screen().contains (e.position))
        dragFrom = dragTo = barAt (e.position.x);
}

void TrackEditor::mouseDrag (const MouseEvent& e)
{
    if (dragFrom >= 0) { dragTo = barAt (e.position.x); repaint(); }
}

void TrackEditor::mouseUp (const MouseEvent&)
{
    if (dragFrom < 0) return;
    const auto st = proc.songJob.getStatus();
    const int L = st.tracks[(size_t) track].loopBars;
    int a = std::min (dragFrom, dragTo), b = std::max (dragFrom, dragTo) + 1;
    // musical lengths only (1, 2, 4, 8 bars), so it stays on the grid of the song
    int len = b - a;
    for (int ok : { 8, 4, 2, 1 }) if (len >= ok) { len = ok; break; }
    if (a + len > L) a = L - len;
    proc.songJob.setRegion (track, a, len >= L ? 0 : len);
    dragFrom = dragTo = -1;
    repaint();
}

void TrackEditor::mouseDoubleClick (const MouseEvent& e)
{
    if (screen().contains (e.position)) { proc.songJob.setRegion (track, 0, 0); dragFrom = dragTo = -1; }
}

// the window buttons (vocal chain, chop pads, auto-tune): a row under the screen, from the right
// (made bigger, the grid reaches down: they sit just above the knobs)
Rectangle<int> TrackEditor::toolSlot (int i) const
{
    const bool gridBig = (showingDrums() || notesTrack) && bigNow();
    const int y = gridBig ? getHeight() - 112 - 14 - 32 : (int) screen().getBottom() + 1;
    const int w = 112, h = 26;
    return { (int) screen().getRight() - (i + 1) * w - i * 8, y, w, h };
}

void TrackEditor::resized()
{
    auto top = getLocalBounds().removeFromTop (54);
    prev.setBounds (top.removeFromLeft (40).withSizeKeepingCentre (40, 40));
    next.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40));
    top.removeFromRight (12);
    solo.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40)); top.removeFromRight (6);
    mute.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40)); top.removeFromRight (16);
    swap.setBounds (top.removeFromRight (140).withSizeKeepingCentre (140, 40)); top.removeFromRight (8);
    moreTrack.setBounds (top.removeFromRight (76).withSizeKeepingCentre (76, 40)); top.removeFromRight (8);
    pitchUp.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40));
    top.removeFromRight (70);
    pitchDown.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40));
    top.removeFromRight (16);


    // the drum / note editor: in the screen, or (bigger) down to just above the track's effect knobs
    // (made bigger, the knobs stay: only the grains row gives way)
    const bool gridBig = (showingDrums() || notesTrack) && bigNow();
    const int knobRowH = 112;
    const auto bigGrid = screen().withBottom ((float) (getHeight() - knobRowH - 14)).toNearestInt();
    drumGrid.setBounds (drumBig && dockPage < 0 ? bigGrid : screen().toNearestInt()); // (docked: the screen is already as big as it gets)
    noteGrid.setBounds (noteBig && dockPage < 0 ? bigGrid : screen().toNearestInt());
    sliceBtn.setBounds ((int) screen().getRight() - 150, (int) screen().getY() + 10, 138, 28);

    // two rows of dials: the track's sound and space, then its grains
    auto rows = gridBig ? Rectangle<int> (0, getHeight() - knobRowH, getWidth(), knobRowH * 2)
                        : getLocalBounds().withTrimmedTop ((int) screen().getBottom() + (dockPage >= 1 ? 6 : 30));
    const int h = gridBig ? knobRowH : dockPage >= 1 ? rows.getHeight() : rows.getHeight() / 2;
    // left of the effects: switch them off, print them into the dragged track, and the track to drag
    const int bh = gridBig ? 28 : 36; // (four buttons fit beside the knobs: bypass, fx, drag track, drag midi)
    bypassFx.setBounds (0, rows.getY() + 4, 100, bh - 6);
    voiceChip.setBounds (bypassFx.getBounds());
    printFx.setBounds (0, rows.getY() + 4 + bh, 100, bh - 6);
    dragTrack.setBounds (0, rows.getY() + 4 + 2 * bh, 100, bh - 6);
    dragMidi.setBounds (0, rows.getY() + 4 + 3 * bh, 100, bh - 6);
    hFx.setTopLeftPosition (104, rows.getY() + 4 + (bh - 6) / 2 - 8);
    {
        // by the "Grains" title (the second row)
        const int gap = dockPage >= 1 ? 6 : 30;
        const int y = dockPage == 2 ? (int) screen().getBottom() + gap - 6 : (int) screen().getBottom() + gap + (getHeight() - (int) screen().getBottom() - gap) / 2;
        hGrains.setTopLeftPosition (64, y + 10);
    }
    for (int r = 0; r < 2; ++r)
    {
        std::vector<Dial*> inRow;
        for (auto& d : dials) if (d->row == r) inRow.push_back (d.get());
        auto area = Rectangle<int> (rows.getX() + 110, rows.getY() + (dockPage >= 1 ? 0 : r * h), rows.getWidth() - 110 - (gridBig ? 70 : 0), h); // (room for the play button)
        const int w = area.getWidth() / std::max (1, (int) inRow.size());
        for (size_t i = 0; i < inRow.size(); ++i) inRow[i]->s.setBounds (area.getX() + (int) i * w, area.getY(), w, h);
    }
}

void TrackEditor::paint (Graphics& g)
{
    const auto& t = *th;
    const auto st = proc.songJob.getStatus();
    if (st.tracks.empty())
    {
        g.setFont (font (16.0f, lp::ui::Medium));
        g.setColour (t.inkDim);
        g.drawText ("Write a song first: then pick any track here to shape its sample, its sound and its space.", getLocalBounds(), Justification::centred, false);
        for (auto* c : getChildren()) c->setVisible (false);
        return;
    }
    const juce::String tr0name = track < (int) st.tracks.size() ? st.tracks[(size_t) track].name : juce::String();
    // the drum editor made bigger covers the dials: they hide until it's made smaller again
    const bool big = (showingDrums() || notesTrack) && bigNow();
    const bool isChops = ! showingDrums() && tr0name == "vocal chops";
    const bool isTuned = ! showingDrums() && track < (int) st.tracks.size() && st.tracks[(size_t) track].tunable;
    if (chopBtn.getBounds() != toolSlot (0)) chopBtn.setBounds (toolSlot (0));
    if (tuneBtn.getBounds() != toolSlot (0)) tuneBtn.setBounds (toolSlot (0));
    if (drumPadsBtn.getBounds() != toolSlot (0)) drumPadsBtn.setBounds (toolSlot (0));
    for (auto* c : getChildren())
    {
        bool want = true;
        if (c == &drumGrid) want = showingDrums();
        else if (c == &noteGrid) want = notesTrack && ! showingDrums();
        else if (c == &dragMidi) want = notesTrack || showingDrums();
        else if (c == &sliceBtn)
        {
            // drum loops and percussion loops can be sliced
            const auto nm = String (tr0name).toLowerCase();
            want = ! showingDrums() && (nm.contains ("drum") || nm.contains ("perc"));
        }
        else if (c == &vocalBtn)
        {
            want = ! showingDrums() && track < (int) st.tracks.size() && st.tracks[(size_t) track].vocal;
            // under the screen on the right (left of the chop pads / auto-tune, when the track has them)
            const auto vb = toolSlot (isChops || isTuned ? 1 : 0);
            if (vocalBtn.getBounds() != vb) vocalBtn.setBounds (vb);
        }
        else if (c == &chopBtn) want = isChops;
        else if (c == &tuneBtn) want = isTuned;
        else if (c == &drumPadsBtn) want = showingDrums();
        else if (c == &hGrains) want = ! big;
        else if (c == &voiceChip) want = voice >= 0 && showingDrums();   // one drum picked: its chip instead of Bypass
        else if (c == &bypassFx) want = voice < 0;
        else if (big && std::any_of (dials.begin(), dials.end(), [c] (auto& d) { return c == &d->s && d->row == 1; }))
            want = false;
        // docked: the sample view shows the screen and its tools, the sound view the dials and drag buttons
        if (dockPage >= 0)
        {
            const bool screenSide = c == &drumGrid || c == &noteGrid || c == &sliceBtn || c == &vocalBtn || c == &chopBtn || c == &tuneBtn || c == &drumPadsBtn;
            const bool soundSide = c == &bypassFx || c == &printFx || c == &dragTrack || c == &dragMidi || c == &hFx || c == &voiceChip
                                || std::any_of (dials.begin(), dials.end(), [c] (auto& d) { return c == &d->s && d->row == 0; });
            const bool grainSide = c == &hGrains || std::any_of (dials.begin(), dials.end(), [c] (auto& d) { return c == &d->s && d->row == 1; });
            if (dockPage == 1 && grainSide) want = false;
            if (dockPage == 2 && soundSide) want = false;
            if (dockPage >= 1 ? screenSide : ! screenSide && c != &prev && c != &next && c != &swap && c != &rev && c != &pitchDown
                                                && c != &pitchUp && c != &mute && c != &solo && c != &love && c != &notThis)
                want = false;
        }
        if (c->isVisible() != want) c->setVisible (want);
    }
    if (track >= (int) st.tracks.size()) track = 0;
    const auto& tr = st.tracks[(size_t) track];

    // ---- header: which track, where its sound came from
    // (the name and where it came from stop before the buttons, at any window size)
    auto head = getLocalBounds().removeFromTop (54).toFloat().withTrimmedLeft (54.0f);
    head = head.withRight (jmin (head.getRight(), (float) love.getX() - 14.0f));
    g.setFont (font (24.0f, lp::ui::Medium, -0.01f));
    g.setColour (t.ink);
    g.drawText (String (tr.name).substring (0, 1).toUpperCase() + String (tr.name).substring (1), head.removeFromTop (30.0f), Justification::centredLeft, true);
    g.setFont (lp::ui::mono (10.0f, false, 0.1f));
    g.setColour (t.inkDim);
    g.drawText (String (track + 1) + " / " + String ((int) st.tracks.size()) + "   " + SongJob::niceSource (tr.source).toUpperCase(), head, Justification::centredLeft, true);
    // pitch, between its buttons
    g.setFont (lp::ui::mono (12.0f));
    g.setColour (t.ink);
    g.drawText ((tr.pitch > 0 ? "+" : "") + String (tr.pitch) + " st", Rectangle<float> ((float) pitchDown.getRight(), 7.0f, (float) (pitchUp.getX() - pitchDown.getRight()), 40.0f), Justification::centred, false);
    g.setFont (lp::ui::mono (9.5f, false, 0.14f));
    g.setColour (t.inkDim);
    g.drawText ("PITCH", Rectangle<float> ((float) pitchDown.getX(), 50.0f, (float) (pitchUp.getRight() - pitchDown.getX()), 12.0f), Justification::centred, false);

    // ---- the screen: the sample, its bars, the part that plays
    auto sc = screen();
    if (dockPage < 1) // (docked, showing the dials: no screen)
    {
        g.setColour (Colour (0xff0a0a0b));
        g.fillRoundedRectangle (sc, 16.0f);
        g.setColour (Colours::black);
        g.drawRoundedRectangle (sc.reduced (1.0f), 16.0f, 2.0f);
        auto wave = sc.reduced (24.0f, 40.0f);
        const bool loop = tr.isLoop && tr.samplePath.isNotEmpty();
        const auto& peaks = peaksFor (loop ? File (tr.samplePath) : tr.stem, ! loop);
        const int L = std::max (1, tr.loopBars);
        int rs = tr.regionStart, rb = tr.regionBars > 0 ? tr.regionBars : L;
        if (dragFrom >= 0) { rs = std::min (dragFrom, dragTo); rb = std::abs (dragTo - dragFrom) + 1; }
        const float x0 = wave.getX() + wave.getWidth() * (float) rs / (float) L, x1 = wave.getX() + wave.getWidth() * (float) (rs + rb) / (float) L;
        if (loop)
        {
            g.setColour (t.grass.withAlpha (0.14f));
            g.fillRoundedRectangle (Rectangle<float> (x0, wave.getY() - 14.0f, x1 - x0, wave.getHeight() + 28.0f), 8.0f);
            for (int b = 0; b <= L; ++b)
            {
                const float x = wave.getX() + wave.getWidth() * (float) b / (float) L;
                g.setColour (Colours::white.withAlpha (b == 0 || b == L ? 0.0f : 0.12f));
                g.drawVerticalLine ((int) x, wave.getY() - 14.0f, wave.getBottom() + 14.0f);
                if (b < L)
                {
                    g.setFont (lp::ui::mono (9.5f, false, 0.1f));
                    g.setColour (Colours::white.withAlpha (0.4f));
                    g.drawText ("BAR " + String (b + 1), Rectangle<float> (x + 6.0f, wave.getY() - 30.0f, 80.0f, 12.0f), Justification::centredLeft, false);
                }
            }
        }
        if (! peaks.empty())
        {
            const float mid = wave.getCentreY(), half = wave.getHeight() * 0.5f;
            float top = 0.0f;
            for (float v : peaks) top = std::max (top, v);
            const float norm = top > 0.0f ? 1.0f / top : 1.0f;
            for (size_t c = 0; c < peaks.size(); ++c)
            {
                const float x = wave.getX() + wave.getWidth() * (float) c / (float) peaks.size();
                const bool inRegion = ! loop || (x >= x0 && x <= x1);
                g.setColour (inRegion ? Colours::white.withAlpha (0.88f) : Colours::white.withAlpha (0.22f));
                const float h = std::max (1.0f, peaks[c] * norm * half);
                g.fillRect (x, mid - h, std::max (1.0f, wave.getWidth() / (float) peaks.size() - 0.5f), h * 2.0f);
            }
        }
        g.setFont (lp::ui::mono (10.0f, false, 0.12f));
        g.setColour (Colours::white.withAlpha (0.55f));
        auto foot = sc.reduced (24.0f, 12.0f).removeFromBottom (14.0f);
        if (loop)
            g.drawText (rb >= L ? "PLAYING ALL " + String (L) + " BARS  \xc2\xb7  DRAG ACROSS THE BARS TO PLAY JUST A PART"
                                : "PLAYING BARS " + String (rs + 1) + "-" + String (rs + rb) + " OF " + String (L) + "  \xc2\xb7  DOUBLE-CLICK FOR ALL OF IT",
                        foot, Justification::centredLeft, false);
        else
            g.drawText (String::fromUTF8 ("THE WHOLE TRACK  \xc2\xb7  PICKING A PART WORKS ON SAMPLE LOOPS"), foot, Justification::centredLeft, false);
        if (st.editing)
        {
            g.setColour (t.grassLight);
            g.drawText ("UPDATING...", foot, Justification::centredRight, false);
        }
    }
    // the row titles
    if (! big && (dockPage < 0 || dockPage == 2))
    {
        const float y = dockPage == 2 ? sc.getBottom() : sc.getBottom() + 30.0f + (float) ((getHeight() - (int) sc.getBottom() - 30) / 2);
        g.setFont (font (17.0f, lp::ui::Medium));
        g.setColour (t.ink);
        g.drawText ("Grains", Rectangle<float> (0.0f, y + 6.0f, 110.0f, 24.0f), Justification::centredLeft, false);
        g.setFont (lp::ui::mono (9.5f, false, 0.1f));
        g.setColour (t.inkDim);
        g.drawText ("IN TIME WITH", Rectangle<float> (0.0f, y + 34.0f, 110.0f, 12.0f), Justification::centredLeft, false);
        g.drawText ("YOUR SONG", Rectangle<float> (0.0f, y + 48.0f, 110.0f, 12.0f), Justification::centredLeft, false);
        g.setColour (t.line);
        if (dockPage < 0) g.drawHorizontalLine ((int) y, 0.0f, (float) getWidth());
    }
    // the remix note
    if (dockPage >= 1) return;
    g.setFont (font (12.5f));
    g.setColour (t.inkDim);
    {
        // (it stops before the window buttons on its right)
        float right = (float) getWidth();
        for (auto* b : { &vocalBtn, &chopBtn, &tuneBtn, &drumPadsBtn }) if (b->isVisible()) right = jmin (right, (float) b->getX() - 12.0f);
        g.drawText (tr.remix, Rectangle<float> (0.0f, sc.getBottom() + 2.0f, right, 18.0f), Justification::centredLeft, true);
    }
}
