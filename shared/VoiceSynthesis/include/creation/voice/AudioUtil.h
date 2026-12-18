#pragma once
#include <string>
#include <vector>

namespace creation::voice
{
// Writes mono 16-bit PCM WAV. Returns false and sets error on failure. `path` is UTF-8.
bool writeWav16(const std::string& path, const std::vector<float>& samples, int sampleRate, std::string& error);
// Min/max envelope for waveform drawing: 2 floats (min, max) per bucket, in -1..1.
std::vector<float> waveformPeaks(const std::vector<float>& samples, int buckets);
// Splits narration text into sentences. paragraphBreakBefore[i] is true when a blank line precedes sentence i.
struct Sentence { std::string text; bool paragraphBreakBefore = false; };
std::vector<Sentence> splitSentences(const std::string& text);
}
