#pragma once
// Your DAW's automation: the Grains page, and every track's (and the master's) volume, pan and effects, as the
// plugin's parameters. It goes both ways: turn a knob in Loopwright and the DAW can record it; play the DAW's
// automation back and the knobs move. Grains and the tracks' volume, pan and own effects follow it on the audio
// thread (so a bounce has them too); the chain effects (EQ, compressor ... limiter) follow it a few dozen times a second.
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <vector>

class LivePlanetProcessor;

namespace lp::automation
{
void addParams (juce::AudioProcessorValueTreeState::ParameterLayout&);

class Sync : private juce::Timer
{
public:
    explicit Sync (LivePlanetProcessor&);
    ~Sync() override { stopTimer(); }
    void audioBlock();  // (audio thread, at the start of a block) the DAW's values into what's playing
    void resync();      // (a saved state was just loaded) Loopwright's own values win until things settle
    std::atomic<juce::uint32> serial { 0 }; // goes up when the DAW moved something (the pages catch up)

private:
    void timerCallback() override;
    enum class Kind { Grain, Vol, Pan, MixFx, Chain };
    struct Slot
    {
        juce::RangedAudioParameter* p = nullptr;
        Kind kind = Kind::Grain;
        int track = 0, a = 0, b = 0; // track: 0..15, 16 the master; a: the field / effect; b: the effect's knob
        float msgNorm = 0.0f, msgModel = 0.0f;
        bool msgKnown = false;
        float audioNorm = -1.0f;     // (audio thread only)
    };
    float read (const Slot&);
    void write (Slot&, float plain);
    void applyAudio (Slot&, float plain);
    LivePlanetProcessor& proc;
    std::vector<Slot> slots;
    std::vector<int> audioSlots;
    std::atomic<bool> settling { true };
    std::array<double, 17> keepAt {};  // (a chain the DAW moved: kept with the song once it's still for a moment)
    bool grainsMoved = false;
};
} // namespace lp::automation
