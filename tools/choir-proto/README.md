# Choir from AI-sung voices (prototype, 2026-11-28)

The approved sound. Steps, for a vocal `ch.wav` (48 kHz) in C minor:

1. `ChoirTest ch.wav vc3/guide.wav guides 0 8`: 8 guides, each the vocal with its own small timing (up to ~15 ms)
   and vibrato (`stack::sing` with `tone = false`).
2. Each guide sung by one recorded voice with the helper's `convert_voice.py <guide> <voice.wav> <out> --tune 0
   --tune-amount 0.5 --shift S`: S = 0 for Normal, Nasal, Tunnel, Falsetto, Head; 12 for High Chipmunk; -12 for
   Low, Low Tunnel. About 1 minute per voice per 15 s of audio (MPS).
3. `stack3.py`: each take's long-term tone pulled back toward its own recording (±12 dB), placed in the stereo
   (PLACE table: Normal centre, the rest spread out), written to dry.npy.
4. `shape.py out.wav ref.wav 0.45`: a 1.1 s stereo room at 0.45, then the whole choir's tone matched to the
   reference (±8 dB, 1/3-octave), the reference's loudness, soft-knee peaks. The reference was an I AM CHOIR
   export of the same chorus (kept out of the repo); in the plugin this becomes a fixed EQ curve.

Voices: ~/Music/Loopwright/My Voices (the Low ones and Full need re-recording).
