#pragma once
// Shared voice synthesis: the data types every provider and every app (Movie now, Station later) uses.
// Pure data, no UI, no app knowledge. See docs/VOICE_SYNTHESIS.md.
#include <map>
#include <string>
#include <vector>

namespace creation::voice
{
// One selectable voice of one installed model.
struct VoiceInfo
{
    std::string id;          // stable identifier within the model, e.g. "af_heart"
    std::string name;        // display name, e.g. "Heart"
    std::string gender;      // "female" | "male" | "neutral"
    std::string language;    // BCP-47 language, e.g. "en", "zh"
    std::string accent;      // e.g. "American", "British"; may be empty
    std::string locale;      // e.g. "en-US", "en-GB", "zh-CN"
    bool available = true;   // false: listed but cannot be synthesised by this runtime (see reason)
    std::string reason;      // why it is unavailable
};

// A tunable synthesis parameter the provider really honours. Applications build their controls from these and show
// nothing else: an unsupported control must never be presented as functional.
struct ParamSpec
{
    std::string id;          // "rate", "sentencePause", ...
    std::string label;
    std::string unit;        // "x" | "s" | ""
    double minimum = 0, maximum = 1, defaultValue = 0, step = 0.01;
    std::string description;
};

struct ProviderCapabilities
{
    std::vector<ParamSpec> params;       // exactly the supported tunables
    bool pitch = false;                  // pitch control
    bool expression = false;             // emotion / style control
    bool wordTimings = false;            // per-word timestamps
    bool sentenceTimings = false;        // per-sentence timestamps
    bool pronunciationRules = true;      // text-level pronunciation overrides (done by the shared layer)
    bool cancellable = true;
    bool offline = true;                 // runs without network once the model is installed
    std::vector<std::string> devices;    // "cpu" (baseline), later "cuda", ...
};

// An installed (or installable, or broken) model package.
struct ModelInfo
{
    std::string providerId;
    std::string modelId;
    std::string displayName;
    std::string version;
    std::string license;
    std::string upstream;
    std::string status;          // "installed" | "incomplete" | "invalid" | "not-installed"
    std::string statusDetail;    // plain-language problem or confirmation
    std::string path;            // folder of the installed package (empty if not installed)
    std::vector<std::string> languages;
    int voiceCount = 0;
    long long sizeBytes = 0;
};

struct SynthesisRequest
{
    std::string text;
    std::string modelId;
    std::string voiceId;
    std::map<std::string, double> params;   // keys from ProviderCapabilities::params; missing = default
};

struct SegmentTiming
{
    double startSeconds = 0, endSeconds = 0;
    std::string text;                        // the sentence spoken in this span
};

struct SynthesisResult
{
    std::vector<float> samples;              // mono
    int sampleRate = 0;
    double durationSeconds = 0;
    std::vector<SegmentTiming> timings;      // sentence level
    std::vector<std::string> warnings;       // e.g. words the model cannot pronounce
    std::vector<std::string> unknownWords;   // words skipped by the model (add a pronunciation override)
    bool cancelled = false;
    double elapsedSeconds = 0;               // wall time spent synthesising
    bool ok = false;
    std::string error;
};

struct PronunciationEntry
{
    std::string word;          // matched as a whole word, case-insensitive unless caseSensitive
    std::string spoken;        // what is actually passed to the model, in plain respelling ("jeh-hoo-tee")
    bool caseSensitive = false;
};
}
