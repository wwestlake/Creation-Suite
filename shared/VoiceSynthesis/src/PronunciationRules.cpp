#include "creation/voice/PronunciationRules.h"
#include <algorithm>
#include <cctype>
#include <map>

namespace creation::voice
{
namespace
{
std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
bool wordChar(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

const char* ones[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve",
                       "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen" };
const char* tens[] = { "", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety" };

std::string below1000(int n)
{
    std::string r;
    if (n >= 100) { r += std::string(ones[n / 100]) + " hundred"; n %= 100; if (n) r += " "; }
    if (n >= 20) { r += tens[n / 10]; if (n % 10) r += std::string(" ") + ones[n % 10]; }
    else if (n > 0 || r.empty()) { if (n > 0 || r.empty()) r += ones[n]; }
    return r;
}

std::string integerToWords(std::string digits)
{
    digits.erase(0, std::min(digits.find_first_not_of('0'), digits.size() == 0 ? 0 : digits.size() - 1));
    if (digits.size() > 15) { std::string r; for (char c : digits) { if (!r.empty()) r += " "; r += ones[c - '0']; } return r; }   // read very long numbers digit by digit
    long long n = std::stoll(digits.empty() ? "0" : digits);
    if (n == 0) return "zero";
    static const char* scale[] = { "", " thousand", " million", " billion", " trillion" };
    std::string r; int idx = 0;
    while (n > 0) { const int part = (int)(n % 1000); if (part) r = below1000(part) + scale[idx] + (r.empty() ? "" : " ") + r; n /= 1000; ++idx; }
    return r;
}

const std::map<std::string, std::string>& unitWords()
{
    static const std::map<std::string, std::string> m{
        { "mm", "millimeters" }, { "cm", "centimeters" }, { "m", "meters" }, { "km", "kilometers" }, { "kg", "kilograms" },
        { "g", "grams" }, { "mg", "milligrams" }, { "s", "seconds" }, { "ms", "milliseconds" }, { "min", "minutes" },
        { "hz", "hertz" }, { "khz", "kilohertz" }, { "mhz", "megahertz" }, { "ghz", "gigahertz" }, { "gb", "gigabytes" },
        { "mb", "megabytes" }, { "kb", "kilobytes" }, { "tb", "terabytes" }, { "fps", "frames per second" }, { "mph", "miles per hour" },
        { "db", "decibels" }, { "px", "pixels" }, { "rpm", "R P M" }, { "w", "watts" }, { "v", "volts" }, { "a", "amps" }, { "mm/s", "millimetres per second" } };
    return m;
}
}

std::string numberToWords(const std::string& raw)
{
    std::string s; for (char c : raw) if (c != ',') s += c;
    std::string out;
    if (!s.empty() && s[0] == '-') { out = "minus "; s.erase(0, 1); }
    const auto dot = s.find('.');
    out += integerToWords(dot == std::string::npos ? s : s.substr(0, dot));
    if (dot != std::string::npos && dot + 1 < s.size())
    {
        out += " point";
        for (size_t i = dot + 1; i < s.size(); ++i) if (std::isdigit((unsigned char)s[i])) out += std::string(" ") + ones[s[i] - '0'];
    }
    return out;
}

std::vector<PronunciationEntry> builtInPronunciations()
{
    // "spoken" values are plain English respellings. Terms that need exact phonemes (Djehuti, NURBS, Bambu, FFmpeg,
    // G-code) are handled by the provider's own term dictionary, so the glossary leaves them untouched.
    return {
        { "DjehutiCAD", "Djehuti cad" }, { "DCAD", "D cad" }, { "LagDaemon", "lag demon" },
        { "P2S", "P two S" }, { "OCCT", "O C C T" }, { "OpenCASCADE", "open cascade" },
        { "3MF", "three M F" }, { "STL", "S T L" }, { "FDM", "F D M" },
        { "PLA", "P L A" }, { "PETG", "pet G" }, { "ABS", "A B S" }, { "TPU", "T P U" }, { "3D", "three D" }, { "2D", "two D" },
        { "CAD", "cad" }, { "API", "A P I" }, { "VFS", "V F S" }, { "LLM", "L L M" }, { "LLMs", "L L Ms" }, { "UI", "U I" },
        { "GPU", "G P U" }, { "CPU", "C P U" }, { "mp4", "M P four" }, { "MP4", "M P four" }, { "AI", "A I" }, { "JSON", "jason" },
        { "ONNX", "onyx" }, { "TTS", "T T S" }, { "VST", "V S T" }, { "DAW", "dah" }, { "STEP", "step" },
    };
}

namespace
{
bool matchAt(const std::string& text, size_t pos, const std::string& word, bool caseSensitive)
{
    if (pos + word.size() > text.size()) return false;
    for (size_t i = 0; i < word.size(); ++i)
    {
        char a = text[pos + i], b = word[i];
        if (!caseSensitive) { a = (char)std::tolower((unsigned char)a); b = (char)std::tolower((unsigned char)b); }
        if (a != b) return false;
    }
    if (pos > 0 && wordChar((unsigned char)word.front()) && wordChar((unsigned char)text[pos - 1])) return false;
    const size_t end = pos + word.size();
    if (end < text.size() && wordChar((unsigned char)word.back()) && wordChar((unsigned char)text[end])) return false;
    return true;
}

std::string applyEntries(const std::string& text, std::vector<PronunciationEntry> entries)
{
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.word.size() > b.word.size(); });
    std::string out; out.reserve(text.size() + 32);
    for (size_t i = 0; i < text.size();)
    {
        bool hit = false;
        for (const auto& e : entries)
            if (!e.word.empty() && matchAt(text, i, e.word, e.caseSensitive)) { out += e.spoken; i += e.word.size(); hit = true; break; }
        if (!hit) out += text[i++];
    }
    return out;
}

std::string expandNumbersAndUnits(const std::string& text, bool numbers, bool units)
{
    std::string out; bool afterBy = false;
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char c = (unsigned char)text[i];
        const bool startsNumber = std::isdigit(c) && (afterBy || i == 0 || !wordChar((unsigned char)text[i - 1]));
        afterBy = false;
        if (!startsNumber || !numbers) { out += text[i++]; continue; }
        size_t j = i; std::string num;
        while (j < text.size() && (std::isdigit((unsigned char)text[j]) || (text[j] == ',' && j > i && j + 3 < text.size() && std::isdigit((unsigned char)text[j + 1]) && std::isdigit((unsigned char)text[j + 2]) && std::isdigit((unsigned char)text[j + 3]))))
            num += text[j++];
        if (j + 1 < text.size() && text[j] == '.' && std::isdigit((unsigned char)text[j + 1]))
        {
            num += text[j++];
            while (j < text.size() && std::isdigit((unsigned char)text[j])) num += text[j++];
        }
        // Identifiers like "2D", "3MF", "P2S" or "4K" (digits glued to letters) are left to the glossary.
        if (j < text.size() && std::isalpha((unsigned char)text[j]) && !(units && (text[j] == 'x' || text[j] == 'X')))
        {
            // maybe "256mm": digits + unit with no space
            size_t k = j; std::string u; while (k < text.size() && std::isalpha((unsigned char)text[k])) u += text[k++];
            const auto it = unitWords().find(lower(u));
            if (units && it != unitWords().end() && (k >= text.size() || !wordChar((unsigned char)text[k]))) { out += numberToWords(num) + " " + it->second; i = k; continue; }
            out += text.substr(i, k - i); i = k; continue;
        }
        if (j + 1 < text.size() && (text[j] == 'x' || text[j] == 'X') && std::isdigit((unsigned char)text[j + 1]))
        {
            out += numberToWords(num) + " by "; i = j + 1; afterBy = true; continue;
        }
        out += numberToWords(num);
        if (j < text.size() && text[j] == '%') { out += " percent"; ++j; }
        else if (units && j + 1 < text.size() && text[j] == ' ')
        {
            size_t k = j + 1; std::string u; while (k < text.size() && (std::isalpha((unsigned char)text[k]) || text[k] == '/')) u += text[k++];
            const auto it = unitWords().find(lower(u));
            if (it != unitWords().end() && (k >= text.size() || !wordChar((unsigned char)text[k])))
            {
                // single letters (m, g, s, a, v, w) only count as units after a number with a space AND lower case
                if (u.size() > 1 || std::islower((unsigned char)u[0])) { out += " " + it->second; j = k; }
            }
        }
        i = j;
    }
    return out;
}
}

std::string applyPronunciation(const std::string& text, const std::vector<PronunciationEntry>& userEntries,
                               const PronunciationOptions& o, const std::string& language)
{
    std::vector<PronunciationEntry> entries = userEntries;   // the caller's overrides win over the glossary
    if (language == "en" && o.useBuiltIn)
        for (const auto& b : builtInPronunciations())
            if (std::none_of(entries.begin(), entries.end(), [&](const auto& e) { return lower(e.word) == lower(b.word); })) entries.push_back(b);
    std::string out = applyEntries(text, entries);
    if (language == "en") out = expandNumbersAndUnits(out, o.expandNumbers, o.expandUnits);
    return out;
}
}
