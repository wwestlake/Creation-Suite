#pragma once
#include "PronunciationRules.h"
#include "VoiceProvider.h"
#include <map>
#include <mutex>

namespace creation::voice
{
// The suite's one entry point to voice synthesis. Apps create (or share) a registry, register the providers they
// ship with, and discover everything through it. Station can use this class unchanged.
class VoiceRegistry
{
public:
    void add(std::shared_ptr<VoiceProvider>);
    std::vector<std::shared_ptr<VoiceProvider>> providers() const;
    std::shared_ptr<VoiceProvider> find(const std::string& providerId) const;

    // Which provider holds a model id (model ids are unique across the suite catalog).
    std::shared_ptr<VoiceProvider> findByModel(const std::string& modelId) const;

    // Runs pronunciation rules, then the provider. `entries` are the caller's overrides (project or preset).
    SynthesisResult synthesize(const std::string& providerId, SynthesisRequest, const std::vector<PronunciationEntry>& entries,
                               const PronunciationOptions&, const ProgressFn&);

    // The text the model will actually receive (after rules); useful for previews and diagnostics.
    std::string spokenText(const std::string& providerId, const SynthesisRequest&, const std::vector<PronunciationEntry>&,
                           const PronunciationOptions&) const;

private:
    mutable std::mutex mutex;
    std::vector<std::shared_ptr<VoiceProvider>> list;
};
}
