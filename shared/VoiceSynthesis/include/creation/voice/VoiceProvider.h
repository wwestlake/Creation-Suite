#pragma once
#include "VoiceTypes.h"
#include <functional>
#include <memory>

namespace creation::voice
{
// Progress callback: fraction 0..1. Return false to cancel the synthesis.
using ProgressFn = std::function<bool(double)>;

// A speech synthesis engine. One implementation per technology (Kokoro through Sherpa-ONNX today; Qwen3-TTS or others
// later). Applications talk only to this interface and to VoiceRegistry; they never include a provider's headers.
// Implementations must be safe to call from a worker thread; callers never call synthesize() on the UI thread.
class VoiceProvider
{
public:
    virtual ~VoiceProvider() = default;

    virtual std::string id() const = 0;                       // stable, e.g. "sherpa-kokoro"
    virtual std::string displayName() const = 0;
    virtual std::string description() const = 0;
    virtual ProviderCapabilities capabilities() const = 0;    // what is really supported
    virtual std::string runtimeStatus() const = 0;            // empty when usable, otherwise the plain-language problem

    virtual std::vector<ModelInfo> models() const = 0;        // installed, incomplete and installable packages
    virtual std::vector<VoiceInfo> voices(const std::string& modelId) const = 0;

    // Words the model would skip or mis-speak for this text and voice (after pronunciation rules). Cheap; no inference.
    virtual std::vector<std::string> unknownWords(const std::string& modelId, const std::string& voiceId,
                                                  const std::string& text) const = 0;

    virtual SynthesisResult synthesize(const SynthesisRequest&, const ProgressFn&) = 0;

    // Model installation and removal (downloadable packages). Progress 0..1; false cancels.
    virtual bool installModel(const std::string& modelId, const ProgressFn&, std::string& error) = 0;
    virtual bool removeModel(const std::string& modelId, std::string& error) = 0;

    virtual void unload() {}                                  // release loaded models/memory
};
}
