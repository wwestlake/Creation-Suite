// Tests for the shared voice synthesis layer. Pronunciation/segmentation tests need nothing installed. Provider tests
// run when the Kokoro model and runtime are present (they are on the development machine) and are skipped otherwise.
#include "creation/voice/AudioUtil.h"
#include "creation/voice/PronunciationRules.h"
#include "creation/voice/SherpaKokoroProvider.h"
#include "creation/voice/VoiceRegistry.h"
#include <cstdio>
#include <cstdlib>

using namespace creation::voice;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)
#define CHECK_EQ(a, b) do { auto _a = (a); auto _b = (b); if (!(_a == _b)) { std::printf("FAIL line %d: %s == %s\n   got: [%s]\n   want: [%s]\n", __LINE__, #a, #b, std::string(_a).c_str(), std::string(_b).c_str()); ++failures; } } while (0)

int main(int argc, char** argv)
{
    CHECK_EQ(numberToWords("256"), "two hundred fifty six");
    CHECK_EQ(numberToWords("1,200"), "one thousand two hundred");
    CHECK_EQ(numberToWords("3.5"), "three point five");
    CHECK_EQ(numberToWords("0"), "zero");
    CHECK_EQ(numberToWords("2026"), "two thousand twenty six");
    PronunciationOptions o;
    CHECK_EQ(applyPronunciation("Print a 256 mm bed in 20 s.", {}, o, "en"), "Print a two hundred fifty six millimeters bed in twenty seconds.");
    CHECK_EQ(applyPronunciation("Use STL files.", {}, o, "en"), "Use S T L files.");
    CHECK_EQ(applyPronunciation("Welcome to Djehuti.", { { "Djehuti", "juh hoo tee" } }, o, "en"), "Welcome to juh hoo tee.");   // user entry beats glossary
    CHECK_EQ(applyPronunciation("A 256x256 grid, 50% done", {}, o, "en"), "A two hundred fifty six by two hundred fifty six grid, fifty percent done");
    CHECK_EQ(applyPronunciation("3D parts", {}, o, "en"), "three D parts");
    CHECK_EQ(applyPronunciation("256 mm", {}, o, "zh"), "256 mm");   // numbers/units are English-only

    auto s = splitSentences("First sentence. Second one! Third?\n\nNew paragraph, e.g. this. Dr. Smith agrees.\nLine two");
    CHECK(s.size() == 6);
    if (s.size() == 6) { CHECK(s[3].paragraphBreakBefore); CHECK(!s[1].paragraphBreakBefore); CHECK_EQ(s[3].text, "New paragraph, e.g. this."); CHECK_EQ(s[4].text, "Dr. Smith agrees."); CHECK_EQ(s[5].text, "Line two"); }
    else for (auto& x : s) std::printf("  [%s]\n", x.text.c_str());
    CHECK(splitSentences("...").empty());
    CHECK(waveformPeaks({ 0.5f, -0.5f, 0.25f, -0.25f }, 2).size() == 4);

    const char* modelsRoot = std::getenv("DJEHUTI_MODELS_ROOT");
    if (!modelsRoot) { std::printf("(provider tests skipped: set DJEHUTI_MODELS_ROOT)\n"); return failures ? 1 : 0; }
    VoiceRegistry registry;
    auto provider = std::make_shared<SherpaKokoroProvider>(juce::File(modelsRoot));
    registry.add(provider);
    CHECK(registry.find("sherpa-kokoro") != nullptr);
    CHECK(provider->capabilities().pitch == false);
    CHECK(provider->capabilities().expression == false);
    int installed = 0;
    for (const auto& m : provider->models()) { std::printf("model %s status=%s voices=%d  %s\n", m.modelId.c_str(), m.status.c_str(), m.voiceCount, m.statusDetail.c_str()); if (m.status == "installed") ++installed; }
    auto v11 = provider->voices("kokoro-multi-lang-v1_1");
    CHECK(v11.size() == 103);
    auto v10 = provider->voices("kokoro-multi-lang-v1_0");
    CHECK(v10.size() == 54);
    int male = 0, en = 0; for (auto& v : v10) { if (v.available && v.language == "en") { ++en; if (v.gender == "male") ++male; } }
    std::printf("v1.0 english voices: %d (male %d)\n", en, male);
    if (installed == 0 || !provider->runtimeStatus().empty()) { std::printf("(synthesis skipped: %s)\n", provider->runtimeStatus().c_str()); return failures ? 1 : 0; }

    // The glossary's respellings must be fully known to the model so nothing is silently dropped.
    const std::string sample = "Welcome to Djehuti CAD. The robotic dune buggy uses an STL export, a NURBS chassis and a Bambu P2S printer. G-code, 3MF and PETG filament print at 256 mm. LagDaemon builds this with FFmpeg and ONNX over the API.";
    auto spoken = registry.spokenText("sherpa-kokoro", { sample, "kokoro-multi-lang-v1_0", "am_michael", {} }, {}, o);
    std::printf("spoken: %s\n", spoken.c_str());
    auto unknown = provider->unknownWords("kokoro-multi-lang-v1_0", "am_michael", spoken);
    for (auto& w : unknown) std::printf("  UNKNOWN after rules: %s\n", w.c_str());
    CHECK(unknown.empty());

    std::string err;
    SynthesisRequest r{ sample, "kokoro-multi-lang-v1_0", "am_michael", {} };
    double lastP = 0;
    auto res = registry.synthesize("sherpa-kokoro", r, {}, o, [&](double p) { lastP = p; return true; });
    CHECK(res.ok);
    std::printf("synth: %.2fs audio in %.2fs (RTF %.2f), %zu sentences, progress end %.2f\n", res.durationSeconds, res.elapsedSeconds, res.elapsedSeconds / std::max(0.01, res.durationSeconds), res.timings.size(), lastP);
    CHECK(res.sampleRate == 24000 && res.durationSeconds > 5);
    CHECK(res.timings.size() == 4);
    CHECK(writeWav16(argc > 1 ? argv[1] : "voice_test.wav", res.samples, res.sampleRate, err));

    // cancellation returns promptly and reports cancelled
    int calls = 0;
    auto cancelled = registry.synthesize("sherpa-kokoro", r, {}, o, [&](double) { return ++calls < 3; });
    CHECK(cancelled.cancelled && !cancelled.ok);

    // errors are reported, not thrown
    SynthesisRequest bad{ "hello", "kokoro-multi-lang-v1_0", "nope", {} };
    auto badRes = registry.synthesize("sherpa-kokoro", bad, {}, o, nullptr);
    CHECK(!badRes.ok && !badRes.error.empty());
    SynthesisRequest unavailable{ "hola", "kokoro-multi-lang-v1_0", "ef_dora", {} };
    CHECK(!registry.synthesize("sherpa-kokoro", unavailable, {}, o, nullptr).ok);

    std::printf(failures ? "FAILED (%d)\n" : "OK\n", failures);
    return failures ? 1 : 0;
}
