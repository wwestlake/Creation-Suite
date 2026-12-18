#include "creation/voice/VoiceRegistry.h"
#include <algorithm>

namespace creation::voice
{
void VoiceRegistry::add(std::shared_ptr<VoiceProvider> p)
{
    std::lock_guard<std::mutex> lock(mutex);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& e) { return e->id() == p->id(); }), list.end());
    list.push_back(std::move(p));
}
std::vector<std::shared_ptr<VoiceProvider>> VoiceRegistry::providers() const { std::lock_guard<std::mutex> lock(mutex); return list; }
std::shared_ptr<VoiceProvider> VoiceRegistry::find(const std::string& id) const
{
    for (const auto& p : providers()) if (p->id() == id) return p;
    return {};
}
std::shared_ptr<VoiceProvider> VoiceRegistry::findByModel(const std::string& modelId) const
{
    for (const auto& p : providers())
        for (const auto& m : p->models()) if (m.modelId == modelId) return p;
    return {};
}

namespace
{
std::string languageOf(const std::shared_ptr<VoiceProvider>& p, const SynthesisRequest& r)
{
    for (const auto& v : p->voices(r.modelId)) if (v.id == r.voiceId) return v.language;
    return "en";
}
}

std::string VoiceRegistry::spokenText(const std::string& providerId, const SynthesisRequest& r,
                                      const std::vector<PronunciationEntry>& entries, const PronunciationOptions& o) const
{
    auto p = find(providerId);
    return applyPronunciation(r.text, entries, o, p ? languageOf(p, r) : "en");
}

SynthesisResult VoiceRegistry::synthesize(const std::string& providerId, SynthesisRequest r,
                                          const std::vector<PronunciationEntry>& entries, const PronunciationOptions& o,
                                          const ProgressFn& progress)
{
    auto p = find(providerId);
    if (!p) { SynthesisResult bad; bad.error = "Unknown voice provider: " + providerId; return bad; }
    const std::string spoken = applyPronunciation(r.text, entries, o, languageOf(p, r));
    r.text = spoken;
    return p->synthesize(r, progress);
}
}
