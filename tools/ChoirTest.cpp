// Makes a stack (double, harmonies, a choir) from a vocal wav, the way the Vocals page does (for listening
// to the choir while working on it; not shipped). ChoirTest <in.wav> <out.wav> <kind 0-5> [key 0-11]
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Source/song/Stack.h"
#include "../Source/song/Vocal.h"
#include "../Source/song/Watermark.h"

int main (int argc, char** argv)
{
    if (argc < 4) { std::puts ("ChoirTest <in.wav> <out.wav> <kind 0-5> [minor key 0-11]"); return 1; }
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (juce::File (argv[1])) };
    if (rd == nullptr) return 2;
    juce::AudioBuffer<float> buf ((int) rd->numChannels, (int) rd->lengthInSamples);
    rd->read (&buf, 0, buf.getNumSamples(), 0, true, true);
    lp::song::tune::Settings s;
    s.key = argc > 4 ? std::atoi (argv[4]) : 9;
    s.scale = 1;
    if (juce::String (argv[3]) == "tag") // ChoirTest <in> <out> tag <tag.wav>: the spoken tag on every phrase
    {
        std::unique_ptr<juce::AudioFormatReader> tr { fm.createReaderFor (juce::File (argv[4])) };
        if (tr == nullptr) return 4;
        juce::AudioBuffer<float> tag (1, (int) tr->lengthInSamples);
        tr->read (&tag, 0, tag.getNumSamples(), 0, true, false);
        lp::watermark::addTagToPhrases (buf, rd->sampleRate, tag, tr->sampleRate);
        juce::File (argv[2]).deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w { wav.createWriterFor (new juce::FileOutputStream (juce::File (argv[2])), rd->sampleRate, (unsigned) buf.getNumChannels(), 24, {}, 0) };
        return w != nullptr && w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples()) ? 0 : 3;
    }
    if (juce::String (argv[3]) == "limit") // ChoirTest <in> <out> limit <gain dB> [ceiling dB]: the master limiter over a mix
    {
        lp::song::VocalChain c = lp::song::masterDefault();
        c.limitGainDb = (float) juce::String (argv[4]).getDoubleValue();
        if (argc > 5) c.limitCeilingDb = (float) juce::String (argv[5]).getDoubleValue();
        const auto prm = lp::song::vocal::Params::of (c);
        lp::song::vocal::Processor pr;
        pr.prepare (rd->sampleRate);
        juce::AudioBuffer<float> b (2, buf.getNumSamples());
        for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, buf, std::min (ch, buf.getNumChannels() - 1), 0, buf.getNumSamples());
        float worst = 0.0f;
        for (int pos = 0; pos < b.getNumSamples(); pos += 512)
        {
            const int n = std::min (512, b.getNumSamples() - pos);
            pr.process (b.getWritePointer (0, pos), b.getWritePointer (1, pos), n, prm, 120.0);
            worst = std::min (worst, pr.limitGrDb.load());
        }
        std::printf ("most gain reduction %.1f dB\n", worst);
        juce::File (argv[2]).deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w { wav.createWriterFor (new juce::FileOutputStream (juce::File (argv[2])), rd->sampleRate, 2, 32, {}, 0) };
        return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples()) ? 0 : 3;
    }
    if (juce::String (argv[3]) == "guides") // ChoirTest <vocal> <out> guides <key> <count>: the vocal sung N ways (its own timing and
    {                                        // vibrato each), for AI voices to sing from
        const int count = argc > 5 ? std::atoi (argv[5]) : 6;
        for (int i = 0; i < count; ++i)
        {
            lp::song::stack::Voice v { 0, (float) ((i * 7) % 11) - 5.0f, 1.0f, 4.0f + (float) ((i * 5) % 9), 0.0f, 0.0f, 0.0f, 6.0f, 0.8f };
            v.tone = false;
            if (argc > 6) v.semis = (float) std::atof (argv[6]);   // (optional: the whole guide moved, e.g. 12 for a child's voice)
            if (argc > 7) v.formant = (float) std::atof (argv[7]); // (optional: its formants, e.g. 1.3 a child's)
            const auto one = lp::song::stack::sing (buf, rd->sampleRate, s, v);
            const juce::File f (juce::String (argv[2]).upToLastOccurrenceOf (".", false, false) + " " + juce::String (i + 1) + ".wav");
            f.deleteFile();
            juce::WavAudioFormat wv;
            if (std::unique_ptr<juce::AudioFormatWriter> w { wv.createWriterFor (new juce::FileOutputStream (f), rd->sampleRate, 1, 24, {}, 0) })
            {
                juce::AudioBuffer<float> m (1, one.getNumSamples());
                m.copyFrom (0, 0, one, 0, 0, one.getNumSamples());
                m.addFrom (0, 0, one, 1, 0, one.getNumSamples());
                m.applyGain (0.5f);
                w->writeFromAudioSampleBuffer (m, 0, m.getNumSamples());
            }
        }
        return 0;
    }
    if (juce::String (argv[3]) == "takes") // ChoirTest <vocal> <out> takes <key> <take.wav>... (a choir of AI-sung voices)
    {
        std::vector<juce::AudioBuffer<float>> takes;
        for (int i = 5; i < argc; ++i)
        {
            std::unique_ptr<juce::AudioFormatReader> tr { fm.createReaderFor (juce::File (argv[i])) };
            if (tr == nullptr) continue;
            juce::AudioBuffer<float> raw ((int) tr->numChannels, (int) tr->lengthInSamples);
            tr->read (&raw, 0, raw.getNumSamples(), 0, true, true);
            const double ratio = tr->sampleRate / rd->sampleRate;
            juce::AudioBuffer<float> t (1, buf.getNumSamples());
            t.clear();
            juce::LagrangeInterpolator li;
            std::vector<float> mono ((size_t) raw.getNumSamples() + 8, 0.0f);
            for (int j = 0; j < raw.getNumSamples(); ++j) { float m = 0; for (int ch = 0; ch < raw.getNumChannels(); ++ch) m += raw.getSample (ch, j); mono[(size_t) j] = m / raw.getNumChannels(); }
            const int outN = std::min (buf.getNumSamples(), (int) (raw.getNumSamples() / ratio) - 4);
            if (outN > 0) li.process (ratio, mono.data(), t.getWritePointer (0), outN);
            std::printf ("take %s: %.1f s at %.0f Hz\n", argv[i], raw.getNumSamples() / tr->sampleRate, tr->sampleRate);
            takes.push_back (std::move (t));
        }
        const auto out = lp::song::stack::fromTakes (buf, takes, rd->sampleRate, s);
        juce::File (argv[2]).deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w { wav.createWriterFor (new juce::FileOutputStream (juce::File (argv[2])), rd->sampleRate, 2, 24, {}, 0) };
        return w != nullptr && w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples()) ? 0 : 3;
    }
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const auto out = lp::song::stack::make (buf, rd->sampleRate, s, (lp::song::stack::Kind) juce::jlimit (0, 5, std::atoi (argv[3])));
    std::printf ("%.1f s of audio in %.1f s\n", buf.getNumSamples() / rd->sampleRate, (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
    if (argc > 5) // ("voices": each singer on its own too, <out> 1.wav, 2.wav...)
    {
        int i = 0;
        for (auto& v : lp::song::stack::voicesFor ((lp::song::stack::Kind) juce::jlimit (0, 5, std::atoi (argv[3]))))
        {
            const auto one = lp::song::stack::sing (buf, rd->sampleRate, s, v);
            const juce::File f (juce::String (argv[2]).upToLastOccurrenceOf (".", false, false) + " " + juce::String (++i) + ".wav");
            f.deleteFile();
            juce::WavAudioFormat wv;
            if (std::unique_ptr<juce::AudioFormatWriter> w { wv.createWriterFor (new juce::FileOutputStream (f), rd->sampleRate, 2, 24, {}, 0) })
                w->writeFromAudioSampleBuffer (one, 0, one.getNumSamples());
        }
    }
    juce::File (argv[2]).deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w { wav.createWriterFor (new juce::FileOutputStream (juce::File (argv[2])), rd->sampleRate, 2, 24, {}, 0) };
    return w != nullptr && w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples()) ? 0 : 3;
}
