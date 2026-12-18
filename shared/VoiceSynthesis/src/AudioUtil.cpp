#include "creation/voice/AudioUtil.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>

namespace creation::voice
{
namespace
{
void put32(std::ofstream& f, uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); }
void put16(std::ofstream& f, uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); }
}

bool writeWav16(const std::string& path, const std::vector<float>& samples, int sampleRate, std::string& error)
{
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) { error = "Cannot create " + path; return false; }
    const uint32_t bytes = (uint32_t)samples.size() * 2;
    f.write("RIFF", 4); put32(f, 36 + bytes); f.write("WAVEfmt ", 8);
    put32(f, 16); put16(f, 1); put16(f, 1); put32(f, (uint32_t)sampleRate); put32(f, (uint32_t)sampleRate * 2); put16(f, 2); put16(f, 16);
    f.write("data", 4); put32(f, bytes);
    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i)
        pcm[i] = (int16_t)std::lround(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f);
    f.write(reinterpret_cast<const char*>(pcm.data()), (std::streamsize)bytes);
    f.flush();
    if (!f) { error = "Write failed: " + path; return false; }
    return true;
}

std::vector<float> waveformPeaks(const std::vector<float>& s, int buckets)
{
    std::vector<float> out;
    if (buckets < 1 || s.empty()) return out;
    out.reserve((size_t)buckets * 2);
    for (int b = 0; b < buckets; ++b)
    {
        const size_t a = s.size() * (size_t)b / (size_t)buckets, z = std::max(a + 1, s.size() * (size_t)(b + 1) / (size_t)buckets);
        float lo = 0, hi = 0;
        for (size_t i = a; i < std::min(z, s.size()); ++i) { lo = std::min(lo, s[i]); hi = std::max(hi, s[i]); }
        out.push_back(lo); out.push_back(hi);
    }
    return out;
}

std::vector<Sentence> splitSentences(const std::string& text)
{
    static const std::set<std::string> abbreviations{ "e.g", "i.e", "vs", "etc", "dr", "mr", "mrs", "ms", "no", "approx", "fig", "inc", "st" };
    std::vector<Sentence> out;
    std::string cur; bool paragraph = false; bool pendingParagraph = false;
    auto flush = [&]
    {
        size_t a = cur.find_first_not_of(" \t\r\n"), z = cur.find_last_not_of(" \t\r\n");
        if (a != std::string::npos)
        {
            std::string t = cur.substr(a, z - a + 1);
            bool alnum = false; for (unsigned char c : t) if (std::isalnum(c) || c >= 0x80) alnum = true;
            if (alnum) { out.push_back({ t, pendingParagraph }); pendingParagraph = false; }
        }
        cur.clear();
    };
    int newlines = 0;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (c == '\n')
        {
            ++newlines;
            if (newlines >= 2) { flush(); pendingParagraph = true; }
            else { flush(); }   // a single line break also ends the sentence: narration scripts are one idea per line
            continue;
        }
        if (c != '\r') newlines = 0;
        cur += c;
        const bool terminal = c == '.' || c == '!' || c == '?';
        if (terminal)
        {
            // Keep "..." together, then split only when followed by whitespace/end and not an abbreviation.
            size_t j = i + 1; while (j < text.size() && (text[j] == '.' || text[j] == '!' || text[j] == '?' || text[j] == '"' || text[j] == '\'' || text[j] == ')')) { cur += text[j]; ++j; }
            i = j - 1;
            const bool boundary = j >= text.size() || text[j] == ' ' || text[j] == '\n' || text[j] == '\r' || text[j] == '\t';
            if (boundary)
            {
                // abbreviation check on the word before the first terminal
                size_t e = cur.find_last_of(".!?"); std::string word;
                if (e != std::string::npos) { size_t s0 = cur.find_last_of(" \t(\"", e == 0 ? 0 : e - 1); word = cur.substr(s0 == std::string::npos ? 0 : s0 + 1, e - (s0 == std::string::npos ? 0 : s0 + 1)); }
                std::string lw; for (char ch : word) lw += (char)std::tolower((unsigned char)ch);
                const bool single = lw.size() == 1;
                if (c == '.' && (abbreviations.count(lw) || single)) continue;
                flush();
            }
        }
        else if ((unsigned char)c == 0xE3 && i + 2 < text.size())   // CJK full stops 。！？
        {
            const unsigned char b1 = (unsigned char)text[i + 1], b2 = (unsigned char)text[i + 2];
            if (b1 == 0x80 && b2 == 0x82) { cur += text[i + 1]; cur += text[i + 2]; i += 2; flush(); }
        }
        else if ((unsigned char)c == 0xEF && i + 2 < text.size())
        {
            const unsigned char b1 = (unsigned char)text[i + 1], b2 = (unsigned char)text[i + 2];
            if (b1 == 0xBC && (b2 == 0x81 || b2 == 0x9F)) { cur += text[i + 1]; cur += text[i + 2]; i += 2; flush(); }
        }
    }
    flush();
    (void)paragraph;
    return out;
}
}
