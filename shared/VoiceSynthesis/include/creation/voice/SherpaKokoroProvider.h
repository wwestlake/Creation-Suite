#pragma once
#include "VoiceProvider.h"
#include <juce_core/juce_core.h>

namespace creation::voice
{
// Kokoro-82M through the Sherpa-ONNX native C API (no Python, no network after installation). The runtime DLLs
// (sherpa-onnx-c-api.dll, onnxruntime.dll) are loaded on demand from the application folder or DJEHUTI_SHERPA_DIR, so
// an app starts and reports a clear status even when they are absent.
class SherpaKokoroProvider final : public VoiceProvider
{
public:
    // modelsRoot: the suite's shared models folder (creation::suite::getModelsDirectory). Packages live in
    // <modelsRoot>/sherpa-onnx-tts/<package id>/.
    explicit SherpaKokoroProvider(juce::File modelsRoot);
    ~SherpaKokoroProvider() override;

    std::string id() const override { return "sherpa-kokoro"; }
    std::string displayName() const override { return "Kokoro (Sherpa-ONNX, local)"; }
    std::string description() const override;
    ProviderCapabilities capabilities() const override;
    std::string runtimeStatus() const override;
    std::vector<ModelInfo> models() const override;
    std::vector<VoiceInfo> voices(const std::string& modelId) const override;
    std::vector<std::string> unknownWords(const std::string& modelId, const std::string& voiceId,
                                          const std::string& text) const override;
    SynthesisResult synthesize(const SynthesisRequest&, const ProgressFn&) override;
    bool installModel(const std::string& modelId, const ProgressFn&, std::string& error) override;
    bool removeModel(const std::string& modelId, std::string& error) override;
    void unload() override;

    juce::File packageFolder(const std::string& modelId) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
