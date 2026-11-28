// Makes a stack (double, harmonies, a choir) from a vocal wav, the way the Vocals page does (for listening
// to the choir while working on it; not shipped). ChoirTest <in.wav> <out.wav> <kind 0-5> [key 0-11]
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Source/song/Stack.h"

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
