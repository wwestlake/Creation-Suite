#pragma once
// English text -> Kokoro phoneme codepoints, using the model package's own lexicon (misaki gold dictionary) plus
// morphology fallbacks (plural, past tense, -ing, -ly, compounds), spelled acronyms and a technical-term dictionary.
// Sherpa-ONNX 2.x removed its built-in phonemizer and silently skips words missing from the lexicon; this front end
// makes those words speakable and lets callers inject exact phonemes with [[...]].
#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace creation::voice
{
class KokoroEnglishFrontEnd
{
public:
    // lexiconPath: lexicon-us-en.txt / lexicon-gb-en.txt; tokensPath: tokens.txt of the same package.
    KokoroEnglishFrontEnd(const std::string& lexiconPath, const std::string& tokensPath);
    bool ok() const { return !lex.empty() && !valid.empty(); }

    // One sentence -> codepoints (words separated by the space token, punctuation kept). Words it cannot pronounce are
    // appended to `unknown` (once each) and skipped.
    std::vector<int32_t> phonemize(const std::string& sentence, std::vector<std::string>& unknown) const;
    // Words in `text` that cannot be pronounced even with fallbacks.
    std::vector<std::string> unknownWords(const std::string& text) const;

private:
    bool wordPhonemes(const std::string& word, std::string& out) const;
    std::string filter(const std::string& phonemes) const;
    std::unordered_map<std::string, std::string> lex;   // lower-case word -> phoneme string (concatenated tokens)
    std::set<int32_t> valid;
};
}
