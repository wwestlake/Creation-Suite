#pragma once
#include "VoiceTypes.h"
#include <string>
#include <vector>

namespace creation::voice
{
// Text-level pronunciation control done once for every provider: overrides for product names and acronyms, spoken
// numbers and common units. Rules run before the text reaches a model, so they work with any engine.
struct PronunciationOptions
{
    bool expandNumbers = true;        // "256" -> "two hundred fifty six"
    bool expandUnits = true;          // "mm" -> "millimetres"
    bool useBuiltIn = true;           // the suite glossary (Djehuti, DCAD, STL, ...)
    bool spellUnknownAcronyms = true; // handled by the provider via the unknown-word list (see apply())
};

// The suite glossary: product names, CAD and 3D-printing terms. Editable by projects through their own entries.
std::vector<PronunciationEntry> builtInPronunciations();

// Applies entries (user entries first, then the glossary), then numbers and units. English-language text only: pass
// language "en"; other languages are returned with only the entries applied.
std::string applyPronunciation(const std::string& text, const std::vector<PronunciationEntry>& userEntries,
                               const PronunciationOptions&, const std::string& language);

// English number expansion, exposed for tests. "3.5" -> "three point five", "1,200" -> "one thousand two hundred".
std::string numberToWords(const std::string& digits);
}
