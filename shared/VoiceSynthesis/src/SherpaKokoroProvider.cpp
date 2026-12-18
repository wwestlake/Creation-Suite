#include "creation/voice/SherpaKokoroProvider.h"
#include "creation/voice/AudioUtil.h"
#include "KokoroEnglishFrontEnd.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <map>
#include <set>
#include <thread>
#include <unordered_set>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "sherpa-onnx/c-api.h"

namespace creation::voice
{
namespace
{
constexpr const char* kProviderId = "sherpa-kokoro";
constexpr const char* kFolder = "sherpa-onnx-tts";

// ---- Model packages --------------------------------------------------------------------------------------------------
struct Package
{
    const char* id; const char* name; const char* version; const char* url; long long bytes; const char* sha256;
    std::vector<std::string> speakers;   // index = speaker id
};

std::vector<std::string> v10Speakers()
{
    return { "af_alloy", "af_aoede", "af_bella", "af_heart", "af_jessica", "af_kore", "af_nicole", "af_nova", "af_river", "af_sarah", "af_sky",
             "am_adam", "am_echo", "am_eric", "am_fenrir", "am_liam", "am_michael", "am_onyx", "am_puck", "am_santa",
             "bf_alice", "bf_emma", "bf_isabella", "bf_lily", "bm_daniel", "bm_fable", "bm_george", "bm_lewis",
             "ef_dora", "em_alex", "ff_siwis", "hf_alpha", "hf_beta", "hm_omega", "hm_psi", "if_sara", "im_nicola",
             "jf_alpha", "jf_gongitsune", "jf_nezumi", "jf_tebukuro", "jm_kumo", "pf_dora", "pm_alex", "pm_santa",
             "zf_xiaobei", "zf_xiaoni", "zf_xiaoxiao", "zf_xiaoyi", "zm_yunjian", "zm_yunxi", "zm_yunxia", "zm_yunyang", "em_santa" };
}
std::vector<std::string> v11Speakers()
{
    std::vector<std::string> v{ "af_maple", "af_sol", "bf_vale" };
    for (int i : { 1, 2, 3, 4, 5, 6, 7, 8, 17, 18, 19, 21, 22, 23, 24, 26, 27, 28, 32, 36, 38, 39, 40, 42, 43, 44, 46, 47, 48, 49, 51, 59, 60, 67, 70, 71,
                   72, 73, 74, 75, 76, 77, 78, 79, 83, 84, 85, 86, 87, 88, 90, 92, 93, 94, 99 })
    { char b[16]; snprintf(b, sizeof b, "zf_%03d", i); v.push_back(b); }
    for (int i : { 9, 10, 11, 12, 13, 14, 15, 16, 20, 25, 29, 30, 31, 33, 34, 35, 37, 41, 45, 50, 52, 53, 54, 55, 56, 57, 58, 61, 62, 63, 64, 65, 66, 68, 69,
                   80, 81, 82, 89, 91, 95, 96, 97, 98, 100 })
    { char b[16]; snprintf(b, sizeof b, "zm_%03d", i); v.push_back(b); }
    return v;
}

const std::vector<Package>& packages()
{
    static const std::vector<Package> p{
        { "kokoro-multi-lang-v1_1", "Kokoro 1.1 (multi-language, 103 voices)", "1.1",
          "https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/kokoro-multi-lang-v1_1.tar.bz2", 364855331LL,
          "b78e1ac42b852e839cceaafbe88f66806bf5860992d1d7b9a3f2ad1198427aed", v11Speakers() },
        { "kokoro-multi-lang-v1_0", "Kokoro 1.0 (multi-language, 54 voices)", "1.0",
          "https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/kokoro-multi-lang-v1_0.tar.bz2", 349886476LL,
          "60703707bc05ccd48d60e1eb723f38b07d6e474795a0b6a588d7220400e0f7a4", v10Speakers() } };
    return p;
}
const Package* findPackage(const std::string& id) { for (const auto& p : packages()) if (id == p.id) return &p; return nullptr; }

VoiceInfo describeVoice(const std::string& id)
{
    VoiceInfo v; v.id = id;
    const char lang = id.size() > 0 ? id[0] : '?', g = id.size() > 1 ? id[1] : '?';
    v.gender = g == 'f' ? "female" : g == 'm' ? "male" : "neutral";
    struct L { char c; const char* lang; const char* accent; const char* locale; };
    static const L table[] = { { 'a', "en", "American", "en-US" }, { 'b', "en", "British", "en-GB" }, { 'e', "es", "Spanish", "es-ES" },
        { 'f', "fr", "French", "fr-FR" }, { 'h', "hi", "Hindi", "hi-IN" }, { 'i', "it", "Italian", "it-IT" }, { 'j', "ja", "Japanese", "ja-JP" },
        { 'p', "pt", "Brazilian", "pt-BR" }, { 'z', "zh", "Mandarin", "zh-CN" } };
    for (const auto& t : table) if (t.c == lang) { v.language = t.lang; v.accent = t.accent; v.locale = t.locale; }
    std::string tail = id.size() > 3 ? id.substr(3) : id;
    const bool numeric = !tail.empty() && std::all_of(tail.begin(), tail.end(), [](unsigned char c) { return std::isdigit(c); });
    if (numeric) v.name = v.accent + std::string(v.gender == "female" ? " female " : " male ") + tail;
    else { v.name = tail; if (!v.name.empty()) v.name[0] = (char)std::toupper((unsigned char)v.name[0]); }
    if (v.language != "en" && v.language != "zh")
    {
        v.available = false;
        v.reason = "Needs an external phonemizer for " + v.accent + "; Sherpa-ONNX 2.x only ships English and Mandarin front-ends for Kokoro.";
    }
    return v;
}

// ---- Sherpa runtime (loaded on demand) ---------------------------------------------------------------------------------
struct Runtime
{
    juce::DynamicLibrary lib;
    decltype(&SherpaOnnxCreateOfflineTts) create = nullptr;
    decltype(&SherpaOnnxDestroyOfflineTts) destroy = nullptr;
    decltype(&SherpaOnnxOfflineTtsSampleRate) sampleRate = nullptr;
    decltype(&SherpaOnnxOfflineTtsNumSpeakers) numSpeakers = nullptr;
    decltype(&SherpaOnnxOfflineTtsGenerateWithConfig) generate = nullptr;
    decltype(&SherpaOnnxDestroyOfflineTtsGeneratedAudio) destroyAudio = nullptr;
    std::string error;
    bool ok = false;
};

juce::File runtimeFolder()
{
    if (auto env = juce::SystemStats::getEnvironmentVariable("DJEHUTI_SHERPA_DIR", {}); env.isNotEmpty()) return juce::File(env);
    return juce::File::getSpecialLocation(juce::File::currentApplicationFile).getParentDirectory();
}

Runtime& runtime()
{
    static Runtime rt;
    static std::once_flag once;
    std::call_once(once, [&]
    {
        const auto folder = runtimeFolder();
        const auto dll = folder.getChildFile("sherpa-onnx-c-api.dll");
        if (!dll.existsAsFile()) { rt.error = "Sherpa-ONNX runtime not found: sherpa-onnx-c-api.dll is missing from " + folder.getFullPathName().toStdString() + " (set DJEHUTI_SHERPA_DIR or reinstall)."; return; }
        // onnxruntime.dll sits beside it; make the folder searchable for dependent DLLs.
        SetDllDirectoryW(folder.getFullPathName().toWideCharPointer());
        if (!rt.lib.open(dll.getFullPathName())) { rt.error = "Could not load " + dll.getFullPathName().toStdString() + " (a dependency such as onnxruntime.dll may be missing)."; return; }
#define LOADFN(member, sym) rt.member = reinterpret_cast<decltype(rt.member)>(rt.lib.getFunction(sym)); if (!rt.member) { rt.error = std::string("Sherpa-ONNX runtime lacks ") + sym; return; }
        LOADFN(create, "SherpaOnnxCreateOfflineTts") LOADFN(destroy, "SherpaOnnxDestroyOfflineTts") LOADFN(sampleRate, "SherpaOnnxOfflineTtsSampleRate")
        LOADFN(numSpeakers, "SherpaOnnxOfflineTtsNumSpeakers") LOADFN(generate, "SherpaOnnxOfflineTtsGenerateWithConfig")
        LOADFN(destroyAudio, "SherpaOnnxDestroyOfflineTtsGeneratedAudio")
#undef LOADFN
        rt.ok = true;
    });
    return rt;
}

std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }

// One English front end per (package, accent), shared by every provider instance.
const KokoroEnglishFrontEnd& frontEnd(const juce::File& package, bool british)
{
    static std::mutex m; static std::map<std::string, std::unique_ptr<KokoroEnglishFrontEnd>> cache;
    std::lock_guard<std::mutex> lock(m);
    const auto lexFile = package.getChildFile(british ? "lexicon-gb-en.txt" : "lexicon-us-en.txt");
    const auto key = lexFile.getFullPathName().toStdString();
    auto& slot = cache[key];
    if (!slot) slot = std::make_unique<KokoroEnglishFrontEnd>(key, package.getChildFile("tokens.txt").getFullPathName().toStdString());
    return *slot;
}
}

// ---- Provider implementation ---------------------------------------------------------------------------------------------
struct SherpaKokoroProvider::Impl
{
    juce::File root;
    std::mutex engineMutex;
    const SherpaOnnxOfflineTts* tts = nullptr;
    std::string loadedKey;
    int sampleRate = 24000;

    juce::File folder(const std::string& id) const { return root.getChildFile(kFolder).getChildFile(juce::String(id)); }

    std::string validate(const Package& p, std::string& status) const
    {
        const auto dir = folder(p.id);
        if (!dir.isDirectory()) { status = "not-installed"; return "Not installed. Use the model manager to download it (about " + std::to_string(p.bytes / 1000000) + " MB)."; }
        std::string missing;
        for (const char* f : { "model.onnx", "voices.bin", "tokens.txt", "lexicon-us-en.txt", "lexicon-gb-en.txt", "lexicon-zh.txt" })
            if (!dir.getChildFile(f).existsAsFile()) missing += (missing.empty() ? "" : ", ") + std::string(f);
        if (!missing.empty()) { status = "incomplete"; return "Missing files: " + missing + ". Reinstall the package."; }
        const auto expected = (juce::int64)p.speakers.size() * 510 * 256 * 4;
        if (dir.getChildFile("voices.bin").getSize() != expected)
        { status = "invalid"; return "voices.bin has an unexpected size (expected " + std::to_string(p.speakers.size()) + " voices). Reinstall the package."; }
        status = "installed";
        return "Installed and validated: " + std::to_string(p.speakers.size()) + " voices.";
    }


    // Loads (or reuses) the engine for a model and accent variant. Caller holds engineMutex.
    const SherpaOnnxOfflineTts* engine(const std::string& modelId, bool british, std::string& error)
    {
        const std::string key = modelId + (british ? "|gb" : "|us");
        if (tts && key == loadedKey) return tts;
        auto& rt = runtime();
        if (tts) { rt.destroy(tts); tts = nullptr; loadedKey.clear(); }
        const auto dir = folder(modelId);
        const std::string model = dir.getChildFile("model.onnx").getFullPathName().toStdString(), voices = dir.getChildFile("voices.bin").getFullPathName().toStdString(),
            tokens = dir.getChildFile("tokens.txt").getFullPathName().toStdString(),
            lex = dir.getChildFile(british ? "lexicon-gb-en.txt" : "lexicon-us-en.txt").getFullPathName().toStdString() + "," + dir.getChildFile("lexicon-zh.txt").getFullPathName().toStdString(),
            dict = dir.getChildFile("dict").getFullPathName().toStdString(), numberFst = dir.getChildFile("number-zh.fst").getFullPathName().toStdString(),
            dateFst = dir.getChildFile("date-zh.fst").getFullPathName().toStdString(), phoneFst = dir.getChildFile("phone-zh.fst").getFullPathName().toStdString();
        const std::string rules = dateFst + "," + phoneFst + "," + numberFst;
        SherpaOnnxOfflineTtsConfig c; std::memset(&c, 0, sizeof c);
        c.model.kokoro.model = model.c_str(); c.model.kokoro.voices = voices.c_str(); c.model.kokoro.tokens = tokens.c_str();
        c.model.kokoro.dict_dir = dict.c_str(); c.model.kokoro.lexicon = lex.c_str();
        c.model.num_threads = std::clamp((int)std::thread::hardware_concurrency() / 2, 2, 8);
        c.model.provider = "cpu"; c.rule_fsts = rules.c_str(); c.max_num_sentences = 1;
        tts = rt.create(&c);
        if (!tts) { error = "Sherpa-ONNX could not load the model package '" + modelId + "'."; return nullptr; }
        loadedKey = key; sampleRate = rt.sampleRate(tts);
        return tts;
    }
};

SherpaKokoroProvider::SherpaKokoroProvider(juce::File modelsRoot) : impl(new Impl) { impl->root = std::move(modelsRoot); }
SherpaKokoroProvider::~SherpaKokoroProvider() { unload(); }

std::string SherpaKokoroProvider::description() const
{
    return "Kokoro-82M neural text-to-speech running locally on the CPU through the Sherpa-ONNX native runtime. Offline after installation. Apache-2.0 licensed (runtime and model).";
}

ProviderCapabilities SherpaKokoroProvider::capabilities() const
{
    ProviderCapabilities c;
    c.params = { { "rate", "Speaking rate", "x", 0.5, 2.0, 1.0, 0.05, "1.0 is the model's natural pace." },
                 { "sentencePause", "Pause between sentences", "s", 0.0, 1.5, 0.25, 0.05, "Silence inserted after each sentence." },
                 { "paragraphPause", "Pause between paragraphs", "s", 0.0, 3.0, 0.6, 0.05, "Silence inserted at a blank line." } };
    c.pitch = false; c.expression = false; c.wordTimings = false; c.sentenceTimings = true; c.pronunciationRules = true;
    c.cancellable = true; c.offline = true; c.devices = { "cpu" };
    return c;
}

std::string SherpaKokoroProvider::runtimeStatus() const { auto& rt = runtime(); return rt.ok ? "" : rt.error; }

juce::File SherpaKokoroProvider::packageFolder(const std::string& modelId) const { return impl->folder(modelId); }

std::vector<ModelInfo> SherpaKokoroProvider::models() const
{
    std::vector<ModelInfo> out;
    for (const auto& p : packages())
    {
        ModelInfo m; m.providerId = kProviderId; m.modelId = p.id; m.displayName = p.name; m.version = p.version;
        m.license = "Apache-2.0"; m.upstream = "hexgrad/Kokoro-82M via k2-fsa/sherpa-onnx (release tag tts-models)";
        m.statusDetail = impl->validate(p, m.status);
        m.path = m.status == "not-installed" ? "" : impl->folder(p.id).getFullPathName().toStdString();
        m.languages = { "en", "zh" }; m.voiceCount = (int)p.speakers.size(); m.sizeBytes = p.bytes;
        out.push_back(m);
    }
    return out;
}

std::vector<VoiceInfo> SherpaKokoroProvider::voices(const std::string& modelId) const
{
    std::vector<VoiceInfo> out;
    if (const auto* p = findPackage(modelId)) for (const auto& s : p->speakers) out.push_back(describeVoice(s));
    return out;
}

std::vector<std::string> SherpaKokoroProvider::unknownWords(const std::string& modelId, const std::string& voiceId, const std::string& text) const
{
    const auto* p = findPackage(modelId);
    if (!p) return {};
    const auto v = describeVoice(voiceId);
    if (v.language != "en") return {};
    return frontEnd(impl->folder(modelId), v.locale == "en-GB").unknownWords(text);
}

SynthesisResult SherpaKokoroProvider::synthesize(const SynthesisRequest& req, const ProgressFn& progress)
{
    SynthesisResult res;
    const auto t0 = std::chrono::steady_clock::now();
    auto fail = [&](const std::string& e) { res.error = e; res.ok = false; return res; };
    auto& rt = runtime();
    if (!rt.ok) return fail(rt.error);
    const auto* pkg = findPackage(req.modelId);
    if (!pkg) return fail("Unknown model: " + req.modelId);
    std::string status; const auto detail = impl->validate(*pkg, status);
    if (status != "installed") return fail("Model '" + req.modelId + "' is not usable: " + detail);
    int sid = -1; for (size_t i = 0; i < pkg->speakers.size(); ++i) if (pkg->speakers[i] == req.voiceId) sid = (int)i;
    if (sid < 0) return fail("Unknown voice '" + req.voiceId + "' in model " + req.modelId);
    const auto voice = describeVoice(req.voiceId);
    if (!voice.available) return fail("Voice '" + req.voiceId + "' is unavailable: " + voice.reason);
    auto param = [&](const char* k, double d) { auto it = req.params.find(k); return it == req.params.end() ? d : it->second; };
    const double rate = std::clamp(param("rate", 1.0), 0.5, 2.0), sentencePause = std::clamp(param("sentencePause", 0.25), 0.0, 1.5),
                 paragraphPause = std::clamp(param("paragraphPause", 0.6), 0.0, 3.0);

    const bool english = voice.language == "en";
    const KokoroEnglishFrontEnd* fe = english ? &frontEnd(impl->folder(req.modelId), voice.locale == "en-GB") : nullptr;
    if (fe && !fe->ok()) return fail("The model's lexicon could not be read.");
    const std::string& text = req.text;
    auto sentences = splitSentences(text);
    if (sentences.empty()) return fail("There is no speakable text.");
    size_t totalChars = 0; for (const auto& s : sentences) totalChars += s.text.size();

    std::lock_guard<std::mutex> lock(impl->engineMutex);
    std::string error;
    const auto* tts = impl->engine(req.modelId, voice.locale == "en-GB", error);
    if (!tts) return fail(error);
    res.sampleRate = impl->sampleRate;

    size_t doneChars = 0;
    for (size_t i = 0; i < sentences.size(); ++i)
    {
        if (progress && !progress((double)doneChars / (double)totalChars)) { res.cancelled = true; return res; }
        SherpaOnnxGenerationConfig g; std::memset(&g, 0, sizeof g);
        g.sid = sid; g.speed = (float)rate; g.silence_scale = 0.0f;
        std::vector<int32_t> codepoints; int32_t codepointCount = 0;
        if (fe)
        {   // English: our own phonemizer, so no word is silently skipped
            std::vector<std::string> unknown;
            codepoints = fe->phonemize(sentences[i].text, unknown);
            for (const auto& w : unknown)
                if (std::find(res.unknownWords.begin(), res.unknownWords.end(), w) == res.unknownWords.end())
                { res.unknownWords.push_back(w); res.warnings.push_back("'" + w + "' cannot be pronounced by the model and was skipped; add a pronunciation override."); }
            if (codepoints.empty()) { res.warnings.push_back("Nothing speakable in: " + sentences[i].text); doneChars += sentences[i].text.size(); continue; }
            codepointCount = (int32_t)codepoints.size();
            g.phoneme_codepoints = codepoints.data(); g.phoneme_codepoints_lens = &codepointCount; g.phoneme_codepoints_num_sentences = 1;
        }
        struct Ctx { const ProgressFn* progress; double base, span; bool cancelled = false; } ctx{ &progress, (double)doneChars / (double)totalChars, (double)sentences[i].text.size() / (double)totalChars };
        auto cb = [](const float*, int32_t, float p, void* arg) -> int32_t
        {
            auto* c = static_cast<Ctx*>(arg);
            if (*c->progress && !(*c->progress)(c->base + c->span * (double)p)) { c->cancelled = true; return 0; }
            return 1;
        };
        const auto* audio = rt.generate(tts, fe ? "" : sentences[i].text.c_str(), &g, cb, &ctx);
        if (ctx.cancelled) { if (audio) rt.destroyAudio(audio); res.cancelled = true; return res; }
        if (!audio || audio->n <= 0) { if (audio) rt.destroyAudio(audio); res.warnings.push_back("No audio for sentence: " + sentences[i].text); doneChars += sentences[i].text.size(); continue; }
        // pause before this sentence (not before the first)
        if (!res.samples.empty())
        {
            const double pause = sentences[i].paragraphBreakBefore ? paragraphPause : sentencePause;
            res.samples.insert(res.samples.end(), (size_t)std::llround(pause * res.sampleRate), 0.0f);
        }
        SegmentTiming t; t.startSeconds = (double)res.samples.size() / res.sampleRate; t.text = sentences[i].text;
        res.samples.insert(res.samples.end(), audio->samples, audio->samples + audio->n);
        t.endSeconds = (double)res.samples.size() / res.sampleRate;
        res.timings.push_back(t);
        rt.destroyAudio(audio);
        doneChars += sentences[i].text.size();
    }
    if (progress) progress(1.0);
    res.durationSeconds = (double)res.samples.size() / res.sampleRate;
    res.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    res.ok = !res.samples.empty();
    if (!res.ok) res.error = "The model produced no audio.";
    return res;
}

bool SherpaKokoroProvider::installModel(const std::string& modelId, const ProgressFn& progress, std::string& error)
{
    const auto* p = findPackage(modelId);
    if (!p) { error = "Unknown model package: " + modelId; return false; }
    std::string status; impl->validate(*p, status);
    if (status == "installed") return true;
    const auto base = impl->root.getChildFile(kFolder);
    const auto staging = impl->root.getChildFile("_downloads");
    if (!staging.createDirectory().wasOk() || !base.createDirectory().wasOk()) { error = "Cannot create the shared models folder " + impl->root.getFullPathName().toStdString(); return false; }
    const auto archive = staging.getChildFile(juce::String(p->id) + ".tar.bz2");
    {
        juce::URL url{ juce::String(p->url) };
        std::unique_ptr<juce::InputStream> in(url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress).withConnectionTimeoutMs(30000).withNumRedirectsToFollow(6)));
        if (!in) { error = "Download failed: cannot reach " + std::string(p->url); return false; }
        juce::FileOutputStream out(archive); out.setPosition(0); out.truncate();
        if (out.failedToOpen()) { error = "Cannot write " + archive.getFullPathName().toStdString(); return false; }
        char buf[1 << 16]; juce::int64 total = 0;
        for (;;)
        {
            const int n = in->read(buf, sizeof buf);
            if (n < 0) { error = "Download interrupted."; archive.deleteFile(); return false; }
            if (n == 0) break;
            out.write(buf, (size_t)n); total += n;
            if (progress && !progress(0.9 * (double)total / (double)p->bytes)) { out.flush(); archive.deleteFile(); error = "Cancelled."; return false; }
        }
        out.flush();
    }
    {
        juce::FileInputStream in(archive);
        const auto digest = juce::SHA256(in).toHexString().toStdString();
        if (lower(digest) != p->sha256) { archive.deleteFile(); error = "Downloaded package failed verification (checksum mismatch). Nothing was installed."; return false; }
    }
    if (progress && !progress(0.92)) { archive.deleteFile(); error = "Cancelled."; return false; }
    const auto extractTo = staging.getChildFile(juce::String(p->id) + "_extract");
    extractTo.deleteRecursively(); extractTo.createDirectory();
    juce::ChildProcess tar;
    const juce::String cmd = "tar -xjf \"" + archive.getFullPathName() + "\" -C \"" + extractTo.getFullPathName() + "\"";
    if (!tar.start(cmd) || (tar.readAllProcessOutput(), !tar.waitForProcessToFinish(30 * 60 * 1000)) || tar.getExitCode() != 0)
    { extractTo.deleteRecursively(); error = "Could not extract the package (tar failed)."; return false; }
    const auto inner = extractTo.getChildFile(juce::String(p->id));
    if (!inner.isDirectory()) { extractTo.deleteRecursively(); error = "The package has an unexpected layout."; return false; }
    impl->folder(p->id).deleteRecursively();
    if (!inner.moveFileTo(impl->folder(p->id))) { error = "Could not move the package into place."; return false; }
    extractTo.deleteRecursively(); archive.deleteFile();
    impl->validate(*p, status);
    if (status != "installed") { error = "Installed package failed validation."; return false; }
    if (progress) progress(1.0);
    return true;
}

bool SherpaKokoroProvider::removeModel(const std::string& modelId, std::string& error)
{
    if (!findPackage(modelId)) { error = "Unknown model package: " + modelId; return false; }
    unload();
    if (!impl->folder(modelId).deleteRecursively()) { error = "Could not delete the package folder."; return false; }
    return true;
}

void SherpaKokoroProvider::unload()
{
    std::lock_guard<std::mutex> lock(impl->engineMutex);
    if (impl->tts) { runtime().destroy(impl->tts); impl->tts = nullptr; impl->loadedKey.clear(); }
}
}
