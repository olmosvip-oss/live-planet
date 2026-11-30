// Loads the built VST3 the way a DAW does and checks its automation both ways (not shipped):
//   HostTest <plugin.vst3>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>
#include <map>
using namespace juce;

struct Counter : AudioProcessorListener
{
    std::atomic<int> changes { 0 }, gestures { 0 };
    void audioProcessorParameterChanged (AudioProcessor* a, int i, float v) override { ++changes; if (changes < 4) std::printf ("     (changed: %s -> %.3f)\n", a->getParameters()[i]->getName (64).toRawUTF8(), v); }
    void audioProcessorChanged (AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (AudioProcessor*, int) override { ++gestures; }
};

static void pump (AudioPluginInstance& p, int ms)
{
    AudioBuffer<float> b (2, 512);
    MidiBuffer m;
    const auto end = Time::getMillisecondCounter() + (uint32) ms;
    while (Time::getMillisecondCounter() < end)
    {
        b.clear();
        p.processBlock (b, m);
        MessageManager::getInstance()->runDispatchLoopUntil (10);
    }
}

// (a VST3 host sees numbered IDs, so parameters are found by their names)
static AudioProcessorParameter* byId (AudioPluginInstance& p, const String& id)
{
    static const std::map<String, String> names {
        { "g_position", "Grains Position" }, { "g_rate", "Grains Rate" }, { "g_mode", "Grains Mode" }, { "g_length", "Grains Length" },
        { "t1_vol", "Track 1 Volume" }, { "t16_reverb_0", "Track 16 Reverb Mix" }, { "m_limit_0", "Master Limiter Gain" },
        { "t3_filter", "Track 3 Filter" }, { "m_vol", "Master Volume" }, { "t1_reverb_0", "Track 1 Reverb Mix" } };
    const auto it = names.find (id);
    for (auto* q : p.getParameters())
        if (it != names.end() && q->getName (64) == it->second) return q;
    std::printf ("FAIL no parameter %s\n", id.toRawUTF8());
    std::exit (1);
}

// Loopwright's own saved XML, out of the VST3 state (the host keeps it base64 inside its own XML)
static std::unique_ptr<XmlElement> pluginXml (AudioPluginInstance& p, MemoryBlock* raw = nullptr)
{
    MemoryBlock mb;
    p.getStateInformation (mb);
    if (raw != nullptr) *raw = mb;
    auto outer = AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    if (outer == nullptr || ! outer->hasTagName ("VST3PluginState")) return outer;
    MemoryBlock comp;
    if (auto* c = outer->getChildByName ("IComponent")) comp.fromBase64Encoding (c->getAllSubText());
    const auto* d = static_cast<const char*> (comp.getData());
    for (size_t i = 0; i + 4 < comp.getSize(); ++i)
        if (std::memcmp (d + i, "VC2!", 4) == 0) return AudioProcessor::getXmlFromBinary (d + i, (int) (comp.getSize() - i));
    return nullptr;
}

static var grainsOf (AudioPluginInstance& p)
{
    auto xml = pluginXml (p);
    return xml == nullptr ? var() : JSON::parse (xml->getStringAttribute ("grainSettings"));
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc < 2) { std::printf ("HostTest <plugin.vst3>\n"); return 2; }
    AudioPluginFormatManager fm;
    fm.addDefaultFormats();
    OwnedArray<PluginDescription> found;
    VST3PluginFormat vst3;
    vst3.findAllTypesForFile (found, argv[1]);
    if (found.isEmpty()) { std::printf ("FAIL no plugin in %s\n", argv[1]); return 1; }
    String err;
    auto p = fm.createPluginInstance (*found[0], 48000.0, 512, err);
    if (p == nullptr) { std::printf ("FAIL load: %s\n", err.toRawUTF8()); return 1; }
    p->enableAllBuses();
    p->prepareToPlay (48000.0, 512);
    int fails = 0;
    auto check = [&] (bool ok, const String& what) { std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++fails; };

    const auto& params = p->getParameters();
    check (params.size() > 500, "parameters: " + String (params.size()));
    int named = 0;
    for (auto* q : params) if (q->getName (64).startsWith ("Grains ") || q->getName (64).startsWith ("Track ") || q->getName (64).startsWith ("Master ")) ++named;
    std::printf ("     (%d of them Grains / Track / Master)\n", named);
    for (auto id : { "g_position", "g_rate", "g_mode", "t1_vol", "t16_reverb_0", "m_limit_0", "t3_filter" })
        if (auto* q = byId (*p, id)) std::printf ("     %-14s %-28s now %s\n", id, q->getName (64).toRawUTF8(), q->getCurrentValueAsText().toRawUTF8());
        else check (false, String ("missing ") + id);

    pump (*p, 400); // (settles)
    Counter c;
    p->addListener (&c);
    pump (*p, 600);
    check (c.changes.load() == 0, "quiet when nothing moves (" + String (c.changes.load()) + " changes)");

    // the DAW moves Grains Position: Loopwright's Grains page follows
    auto* pos = byId (*p, "g_position");
    pos->setValueNotifyingHost (0.8f);
    pump (*p, 300);
    const auto g = grainsOf (*p);
    const float knobPos = g["knob"].isArray() ? (float) g["knob"][2] : -1.0f;
    check (std::abs (knobPos - 0.8f) < 0.01f, "DAW -> Loopwright: Grains position is " + String (knobPos, 3));

    // the DAW moves Grains Length (ms) and Mode
    byId (*p, "g_length")->setValueNotifyingHost (byId (*p, "g_length")->getValueForText ("400"));
    byId (*p, "g_mode")->setValueNotifyingHost (0.0f); // hold
    pump (*p, 300);
    const auto g2 = grainsOf (*p);
    check (std::abs ((float) g2["knob"][1] - 400.0f) < 5.0f, "DAW -> Loopwright: Grains length is " + String ((float) g2["knob"][1], 1) + " ms");
    check ((int) g2["mode"] == 0, "DAW -> Loopwright: Grains mode is " + String ((int) g2["mode"]));

    // Loopwright changes (its Grains page loaded with Position at 0.25, as a saved song would): the DAW's parameter follows
    {
        MemoryBlock raw;
        auto xml = pluginXml (*p, &raw);
        check (xml != nullptr, "read Loopwright's saved state");
        if (xml != nullptr)
        {
            auto gs = JSON::parse (xml->getStringAttribute ("grainSettings"));
            if (auto* a = gs["knob"].getArray()) a->set (2, 0.25f);
            xml->setAttribute ("grainSettings", JSON::toString (gs, true));
            MemoryBlock vc2;
            AudioProcessor::copyXmlToBinary (*xml, vc2);
            auto outer = AudioProcessor::getXmlFromBinary (raw.getData(), (int) raw.getSize());
            MemoryBlock comp;
            auto* c = outer->getChildByName ("IComponent");
            comp.fromBase64Encoding (c->getAllSubText());
            const auto* d = static_cast<const char*> (comp.getData());
            size_t at = 0;
            for (size_t i = 0; i + 4 < comp.getSize(); ++i) if (std::memcmp (d + i, "VC2!", 4) == 0) { at = i; break; }
            MemoryBlock newComp (d, at);
            newComp.append (vc2.getData(), vc2.getSize());
            c->deleteAllTextElements();
            c->addTextElement (newComp.toBase64Encoding());
            MemoryBlock back;
            AudioProcessor::copyXmlToBinary (*outer, back);
            p->setStateInformation (back.getData(), (int) back.getSize());
            pump (*p, 500);
            // (the saved parameter said 0.8 and the saved Grains page 0.25: Loopwright's page wins)
            check (std::abs (pos->getValue() - 0.25f) < 0.01f, "Loopwright -> DAW: Grains Position parameter is " + String (pos->getValue(), 3));
        }
    }
    // the master's volume (audio thread) and a track's reverb mix (a chain knob) take values without trouble
    byId (*p, "m_vol")->setValueNotifyingHost (byId (*p, "m_vol")->getValueForText ("-6"));
    byId (*p, "t1_reverb_0")->setValueNotifyingHost (0.7f);
    pump (*p, 300);
    check (byId (*p, "m_vol")->getCurrentValueAsText().contains ("-6"), "Master Volume holds " + byId (*p, "m_vol")->getCurrentValueAsText());
    c.changes = 0;
    pump (*p, 500);
    check (c.changes.load() == 0, "still quiet after (" + String (c.changes.load()) + " changes)");

    p->removeListener (&c);
    p->releaseResources();
    p.reset();
    std::printf (fails == 0 ? "ALL OK\n" : "%d FAILED\n", fails);
    return fails == 0 ? 0 : 1;
}
