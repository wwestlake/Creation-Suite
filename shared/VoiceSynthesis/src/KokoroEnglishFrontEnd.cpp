#include "KokoroEnglishFrontEnd.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>

namespace creation::voice
{
namespace
{
std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }

std::vector<int32_t> decode(const std::string& s)
{
    std::vector<int32_t> o;
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = (unsigned char)s[i];
        const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        int32_t v = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k < n && i + (size_t)k < s.size(); ++k) v = (v << 6) | (s[i + (size_t)k] & 0x3F);
        o.push_back(v); i += (size_t)n;
    }
    return o;
}
std::string encode(int32_t v)
{
    std::string r;
    if (v < 0x80) r += (char)v;
    else if (v < 0x800) { r += (char)(0xC0 | (v >> 6)); r += (char)(0x80 | (v & 0x3F)); }
    else if (v < 0x10000) { r += (char)(0xE0 | (v >> 12)); r += (char)(0x80 | ((v >> 6) & 0x3F)); r += (char)(0x80 | (v & 0x3F)); }
    else { r += (char)(0xF0 | (v >> 18)); r += (char)(0x80 | ((v >> 12) & 0x3F)); r += (char)(0x80 | ((v >> 6) & 0x3F)); r += (char)(0x80 | (v & 0x3F)); }
    return r;
}

// Technical terms and unit words the lexicon lacks. Phonemes use the model's own token alphabet.
const std::map<std::string, std::string>& termDictionary()
{
    static const std::map<std::string, std::string> d{
        { "djehuti", "ʤɛhˈuti" }, { "nurbs", "nˈɜɹbz" }, { "bambu", "bæmbˈu" },
        { "millimeter", "mˈɪləmˌitɚ" }, { "millimeters", "mˈɪləmˌitɚz" }, { "millimetre", "mˈɪləmˌitɚ" }, { "millimetres", "mˈɪləmˌitɚz" },
        { "milliseconds", "mˈɪləsˌɛkəndz" }, { "millisecond", "mˈɪləsˌɛkənd" }, { "decibels", "dˈɛsəbˌɛlz" }, { "decibel", "dˈɛsəbˌɛl" },
        { "terabytes", "tˈɛɹəbˌIts" }, { "kilobytes", "kˈɪləbˌIts" }, { "kilometers", "kɪlˈɑmətɚz" }, { "kilometres", "kɪlˈɑmətɚz" },
        { "slicer", "slˈIsɚ" }, { "slicers", "slˈIsɚz" }, { "ffmpeg", "ˈɛfˈɛfɛmpˈɛg" }, { "gcode", "ʤˈikˌOd" }, { "lagdaemon", "lˈæɡdˈimən" },
    };
    return d;
}

// Letter names for spelled acronyms.
const std::map<char, std::string>& letterNames()
{
    static const std::map<char, std::string> m{
        { 'a', "ˈA" }, { 'b', "bˈi" }, { 'c', "sˈi" }, { 'd', "dˈi" }, { 'e', "ˈi" }, { 'f', "ˈɛf" }, { 'g', "ʤˈi" }, { 'h', "ˈAʧ" },
        { 'i', "ˈI" }, { 'j', "ʤˈA" }, { 'k', "kˈA" }, { 'l', "ˈɛl" }, { 'm', "ˈɛm" }, { 'n', "ˈɛn" }, { 'o', "ˈO" }, { 'p', "pˈi" },
        { 'q', "kjˈu" }, { 'r', "ˈɑɹ" }, { 's', "ˈɛs" }, { 't', "tˈi" }, { 'u', "jˈu" }, { 'v', "vˈi" }, { 'w', "dˈʌbəlju" },
        { 'x', "ˈɛks" }, { 'y', "wˈI" }, { 'z', "zˈi" } };
    return m;
}
}

KokoroEnglishFrontEnd::KokoroEnglishFrontEnd(const std::string& lexiconPath, const std::string& tokensPath)
{
    {
        std::ifstream f(tokensPath);
        std::string line;
        while (std::getline(f, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto sp = line.rfind(' ');
            if (sp == std::string::npos) continue;
            const auto token = line.substr(0, sp);
            const auto cps = decode(token);
            if (cps.size() == 1) valid.insert(cps[0]);
            else if (token.empty() && sp == 0) valid.insert(' ');   // the space token has an empty-looking name
        }
        valid.insert(' ');
    }
    std::ifstream f(lexiconPath);
    std::string line;
    while (std::getline(f, line))
    {
        const auto sp = line.find(' ');
        if (sp == std::string::npos) continue;
        std::string phonemes; std::istringstream ss(line.substr(sp + 1)); std::string t;
        while (ss >> t) phonemes += t;
        lex.emplace(line.substr(0, sp), std::move(phonemes));
    }
}

std::string KokoroEnglishFrontEnd::filter(const std::string& phonemes) const
{
    std::string out;
    for (auto cp : decode(phonemes)) if (valid.count(cp)) out += encode(cp);
    return out;
}

bool KokoroEnglishFrontEnd::wordPhonemes(const std::string& rawWord, std::string& out) const
{
    const std::string w = lower(rawWord);
    if (const auto it = termDictionary().find(w); it != termDictionary().end()) { out = filter(it->second); return true; }
    if (const auto it = lex.find(w); it != lex.end()) { out = it->second; return true; }

    auto lastIs = [](const std::string& ph, std::initializer_list<const char*> set)
    {
        auto cps = decode(ph);
        if (cps.empty()) return false;
        const auto last = encode(cps.back());
        for (const char* s : set) if (last == s) return true;
        return false;
    };
    auto lookup = [&](const std::string& base, std::string& ph)
    {
        if (const auto it = termDictionary().find(base); it != termDictionary().end()) { ph = filter(it->second); return true; }
        if (const auto it = lex.find(base); it != lex.end()) { ph = it->second; return true; }
        return false;
    };
    auto withS = [&](const std::string& ph)
    {
        if (lastIs(ph, { "s", "z", "ʃ", "ʒ", "ʧ", "ʤ" })) return ph + "ᵻz";
        if (lastIs(ph, { "p", "t", "k", "f", "θ" })) return ph + "s";
        return ph + "z";
    };
    std::string base, ph;
    if (w.size() > 2 && w.compare(w.size() - 2, 2, "'s") == 0 && lookup(w.substr(0, w.size() - 2), ph)) { out = withS(ph); return true; }
    if (w.size() > 3 && w.back() == 's')
    {
        if (lookup(w.substr(0, w.size() - 1), ph)) { out = withS(ph); return true; }
        if (w.size() > 4 && w.compare(w.size() - 2, 2, "es") == 0 && lookup(w.substr(0, w.size() - 2), ph)) { out = withS(ph); return true; }
        if (w.size() > 4 && w.compare(w.size() - 3, 3, "ies") == 0 && lookup(w.substr(0, w.size() - 3) + "y", ph)) { out = ph.substr(0, ph.size() - encode(decode(ph).back()).size()) + "iz"; return true; }
    }
    if (w.size() > 4 && w.compare(w.size() - 2, 2, "ed") == 0)
    {
        for (const auto& b : { w.substr(0, w.size() - 2), w.substr(0, w.size() - 1) })
            if (lookup(b, ph)) { out = lastIs(ph, { "t", "d" }) ? ph + "ᵻd" : lastIs(ph, { "p", "k", "f", "s", "θ", "ʃ", "ʧ" }) ? ph + "t" : ph + "d"; return true; }
    }
    if (w.size() > 5 && w.compare(w.size() - 3, 3, "ing") == 0)
    {
        for (const auto& b : { w.substr(0, w.size() - 3), w.substr(0, w.size() - 3) + "e" })
            if (lookup(b, ph)) { out = ph + "ɪŋ"; return true; }
    }
    if (w.size() > 4 && w.compare(w.size() - 2, 2, "ly") == 0 && lookup(w.substr(0, w.size() - 2), ph)) { out = ph + "li"; return true; }
    // Compounds of two known words ("kilobyte", "slicer" style) keep the first part's stress and demote the second.
    for (size_t k = 3; k + 3 <= w.size(); ++k)
    {
        std::string a, b;
        if (lookup(w.substr(0, k), a) && lookup(w.substr(k), b))
        {
            std::string demoted;
            for (auto cp : decode(b)) demoted += cp == 0x2C8 ? "ˌ" : encode(cp);
            out = a + demoted; return true;
        }
    }
    return false;
}

std::vector<int32_t> KokoroEnglishFrontEnd::phonemize(const std::string& input, std::vector<std::string>& unknown) const
{
    std::string s; s.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i)   // typographic apostrophes become plain ones
    {
        if ((unsigned char)input[i] == 0xE2 && i + 2 < input.size() && (unsigned char)input[i + 1] == 0x80 && ((unsigned char)input[i + 2] == 0x99 || (unsigned char)input[i + 2] == 0x98)) { s += '\''; i += 2; }
        else s += input[i];
    }
    // Tokenise into words / punctuation / literal phoneme blocks.
    struct Tok { enum Kind { word, punct, literal } kind; std::string text; };
    std::vector<Tok> toks;
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = (unsigned char)s[i];
        if (c == '[' && i + 1 < s.size() && s[i + 1] == '[')
        {
            const auto e = s.find("]]", i + 2);
            if (e != std::string::npos) { toks.push_back({ Tok::literal, s.substr(i + 2, e - i - 2) }); i = e + 2; continue; }
        }
        if (std::isalnum(c))
        {
            size_t j = i;
            while (j < s.size() && (std::isalnum((unsigned char)s[j]) || ((s[j] == '\'' || s[j] == '-') && j + 1 < s.size() && std::isalnum((unsigned char)s[j + 1])))) ++j;
            toks.push_back({ Tok::word, s.substr(i, j - i) }); i = j; continue;
        }
        if (c >= 0x80)
        {   // multi-byte punctuation that is a valid token (— … “ ”) is kept; anything else is dropped
            const int n = c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            const auto cps = decode(s.substr(i, (size_t)n));
            if (!cps.empty() && valid.count(cps[0])) toks.push_back({ Tok::punct, s.substr(i, (size_t)n) });
            i += (size_t)n; continue;
        }
        if (std::string(";:,.!?\"()").find((char)c) != std::string::npos) toks.push_back({ Tok::punct, std::string(1, (char)c) });
        else if (c == '-') toks.push_back({ Tok::punct, "," });
        ++i;
    }
    std::vector<int32_t> out;
    bool needSpace = false;
    auto appendWord = [&](const std::string& ph)
    {
        if (ph.empty()) return;
        if (needSpace) out.push_back(' ');
        for (auto cp : decode(ph)) out.push_back(cp);
        needSpace = true;
    };
    auto isSingleCap = [&](size_t i) { return i < toks.size() && toks[i].kind == Tok::word && toks[i].text.size() == 1 && std::isupper((unsigned char)toks[i].text[0]); };
    for (size_t i = 0; i < toks.size(); ++i)
    {
        const auto& t = toks[i];
        if (t.kind == Tok::literal) { appendWord(filter(t.text)); continue; }
        if (t.kind == Tok::punct) { for (auto cp : decode(t.text)) out.push_back(cp); needSpace = true; continue; }
        const std::string& w = t.text;
        std::string ph;
        // A single capital letter is a letter name, except the article "A" and pronoun "I" standing alone.
        if (w.size() == 1 && std::isupper((unsigned char)w[0]))
        {
            const bool ambiguous = w[0] == 'A' || w[0] == 'I';
            if (!ambiguous || isSingleCap(i + 1) || (i > 0 && isSingleCap(i - 1))) { appendWord(filter(letterNames().at((char)std::tolower((unsigned char)w[0])))); continue; }
        }
        if (wordPhonemes(w, ph)) { appendWord(ph); continue; }
        // Hyphenated compound: each part separately.
        if (w.find('-') != std::string::npos)
        {
            bool all = true; std::string joined; size_t a = 0;
            while (a <= w.size())
            {
                size_t b = w.find('-', a); if (b == std::string::npos) b = w.size();
                std::string part, pp; part = w.substr(a, b - a);
                if (!part.empty()) { if (wordPhonemes(part, pp)) joined += (joined.empty() ? "" : " ") + pp; else all = false; }
                a = b + 1;
            }
            if (all && !joined.empty()) { appendWord(joined); continue; }
        }
        // All-caps (digits allowed) acronym: spell it out. Numbers/other tokens: digit by digit.
        const bool caps = w.size() >= 2 && std::all_of(w.begin(), w.end(), [](unsigned char c) { return std::isupper(c) || std::isdigit(c); });
        if (caps || std::all_of(w.begin(), w.end(), [](unsigned char c) { return std::isdigit(c); }))
        {
            static const char* digitWords[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine" };
            std::string spelled;
            for (char ch : w)
            {
                std::string part;
                if (std::isdigit((unsigned char)ch)) wordPhonemes(digitWords[ch - '0'], part); else part = filter(letterNames().at((char)std::tolower((unsigned char)ch)));
                spelled += (spelled.empty() ? "" : " ") + part;
            }
            appendWord(spelled); continue;
        }
        if (std::find(unknown.begin(), unknown.end(), w) == unknown.end()) unknown.push_back(w);
    }
    return out;
}

std::vector<std::string> KokoroEnglishFrontEnd::unknownWords(const std::string& text) const
{
    std::vector<std::string> unknown;
    phonemize(text, unknown);
    return unknown;
}
}
