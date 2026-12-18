# Shared Voice Synthesis

Local neural text-to-speech as a suite capability. Written 2026-12-04 for the Movie "Integrated Neural Voice Synthesis" order.
Movie is the first consumer; Station can use the same library unchanged (see "Station requirements").

## 1. Architecture

```
app (Movie / later Station)
   |  movie.voice.* commands, UI panel          <- app glue only (apps/CreationMovie/Source/MovieVoice.*, VoicePanel.inc, VoiceCommands.inc)
   v
creation::voice::VoiceRegistry                  <- shared/VoiceSynthesis  (discovery, pronunciation rules, provider lookup)
   |  VoiceProvider interface
   v
SherpaKokoroProvider  --LoadLibrary-->  sherpa-onnx-c-api.dll + onnxruntime.dll   (CPU)
   |
   v
shared models folder:  <models root>/sherpa-onnx-tts/<package id>/
```

Library: `shared/VoiceSynthesis` (CMake target `creation_suite_voice`, namespace `creation::voice`, depends only on `juce_core`/`juce_cryptography`).

| File | Purpose |
| --- | --- |
| `VoiceTypes.h` | `VoiceInfo`, `ParamSpec`, `ProviderCapabilities`, `ModelInfo`, `SynthesisRequest/Result`, `SegmentTiming`, `PronunciationEntry` |
| `VoiceProvider.h` | the provider interface |
| `VoiceRegistry.h` | provider list, model lookup, `synthesize()` (applies pronunciation rules first) |
| `PronunciationRules.h` | provider-independent text rules: overrides, English numbers, units, glossary |
| `SherpaKokoroProvider.*`, `KokoroEnglishFrontEnd.*` | Kokoro through Sherpa-ONNX |
| `AudioUtil.h` | WAV writing, waveform peaks, sentence splitting |

## 2. Provider interface

A provider implements `VoiceProvider`: `id()`, `displayName()`, `capabilities()`, `runtimeStatus()`, `models()`, `voices(model)`,
`unknownWords()`, `synthesize(request, progress)`, `installModel()`, `removeModel()`, `unload()`.

* `capabilities()` is the contract with the UI and agents. `params` lists only tunables the provider really honours
  (id, label, unit, min, max, default, step); `pitch`, `expression`, `wordTimings`, `sentenceTimings` are booleans.
  An app builds controls from this and must show nothing else. Kokoro reports `rate`, `sentencePause`, `paragraphPause`;
  pitch/expression/word timings are `false`.
* `synthesize()` is blocking and thread-safe; callers run it on a worker. `progress(fraction)` returns `false` to cancel.
  Failures are returned in `SynthesisResult.error`, never thrown. Output is mono float samples at the model's rate
  plus sentence timings, warnings and `unknownWords`.
* Model ids are unique across the suite catalog, so `VoiceRegistry::findByModel` is unambiguous.

## 3. Kokoro and Sherpa-ONNX integration

* Runtime: Sherpa-ONNX **v2.0.3** (win-x64 shared, MD). The C API header is vendored
  (`ThirdParty/sherpa-onnx/c-api.h`); the DLLs are loaded at run time with `LoadLibrary` from the application folder
  (or `DJEHUTI_SHERPA_DIR`), so an app starts and reports "runtime missing" instead of failing to launch. Nothing links
  against Sherpa. The **Release** DLLs serve Debug and Release builds (plain C API). Build input folder: CMake cache
  variable `SHERPA_ONNX_RUNTIME_DIR` (default `D:/Djehuti-Deps/sherpa-onnx/v2.0.3/release`); Movie's post-build copies the
  DLLs and the license texts beside the exe. The installer/package must ship `sherpa-onnx-c-api.dll`, `onnxruntime.dll`,
  `onnxruntime_providers_shared.dll` and the license files.
* Why a custom English front end: Sherpa 2.x removed its built-in phonemizer (espeak) and **silently skips every word that
  is not in the lexicon** (measured: "Djehuti", "STL", "NURBS", "millimetres", plural "minutes" were dropped). The provider
  therefore phonemizes English itself (`KokoroEnglishFrontEnd`) from the package's own lexicon (`lexicon-us-en` / `-gb-en`,
  by the voice's accent) and passes `phoneme_codepoints` to the API. It adds: plural/past/-ing/-ly morphology, hyphen
  and two-word compounds, spelled-out acronyms (letter names), a technical term dictionary (Djehuti, NURBS, Bambu, units),
  and literal phonemes with `[[...]]`. Words still unknown are reported (`unknownWords`, warnings) instead of vanishing.
  Mandarin voices use Sherpa's own text path (lexicon-zh + number/date/phone rules).
* Long scripts: text is split into sentences (paragraph breaks recognised), each synthesised separately and joined with
  configurable pauses. This gives responsive cancellation, progress, and exact sentence-level timings
  (`timings: [{start,end,text}]`).
* Threads: `clamp(hardware_concurrency/2, 2, 8)`; device `cpu`. GPU providers are not enabled.
* The engine stays loaded between calls (about 3 s to load, a few hundred MB resident); `unload()` frees it.

## 4. Model installation and storage

**Location.** `creation::suite::getModelsDirectory(settings)` (`shared/AssetSystem`): `SuiteSettings.sharedModelsRoot`
(optional field in `%APPDATA%\Djehuti-Suite\suite-settings.json`) if set, otherwise `Models` inside the VFS root.
On this machine: `D:\000-DjehutiSuite-Root\Models\sherpa-onnx-tts\<package id>\`.

**Rationale.**
* The suite rule (AGENTS.md "Storage Boundary", Suite-Shared-Project-Model.md) allows exactly one OS-level pointer, the VFS root,
  and forbids any fallback location (it would land on the system drive). The default therefore sits beside the existing
  `Shared`, `Cache`, `Scratch` and `Logs` folders in the VFS root, on the user-chosen large drive. No new OS pointer,
  nothing under an app folder, nothing inside a project.
* Inference engines need real file paths (memory-mapped ONNX, `voices.bin`), so models cannot live inside `vfs.bin`.
  This is the same reason `Scratch` exists as a real folder inside the root.
* One copy serves every app (Movie, Station, Engine...). Overriding `sharedModelsRoot` is only for putting multi-gigabyte
  models on another drive; it is a second field in the existing settings file, not a new file.

**Packages** (catalog in `SherpaKokoroProvider.cpp`; sizes and SHA-256 are pinned):

| Package id | Voices | Download | Notes |
| --- | --- | --- | --- |
| `kokoro-multi-lang-v1_1` | 103 | 347 MB | 3 English (af_maple, af_sol, bf_vale; **no English male**) + 100 Mandarin (zf_/zm_ numbered) |
| `kokoro-multi-lang-v1_0` | 54 | 334 MB | 28 usable English voices (13 male, 15 female; US and UK) + 8 Mandarin; 18 others unavailable (see below) |

Voices of languages other than English and Mandarin (es, fr, hi, it, ja, pt) are listed but marked `available:false` with a
reason: Sherpa 2.x ships no front end for them. `movie.voice.voices` hides them unless asked.

**Management.** `movie.voice.models.install` downloads from the upstream GitHub release, verifies SHA-256, extracts with
the Windows `tar`, validates required files and `voices.bin` size, and moves the folder into place. Status per model:
`installed | incomplete | invalid | not-installed` with a plain-language detail. `movie.voice.models.remove` deletes a package.
Offline operation after installation: synthesis never touches the network.

## 5. Licenses (verified from the package files, 2026-12-04)

| Component | License | Evidence |
| --- | --- | --- |
| Sherpa-ONNX (runtime, C API, v2.0.3) | Apache-2.0 | `LICENSE` from the v2.0.3 source tag, kept as `ThirdParty/sherpa-onnx/LICENSE-sherpa-onnx.txt` |
| Kokoro model packages (weights, voices) | Apache-2.0 | `LICENSE` file inside each model archive, kept as `ThirdParty/LICENSE-kokoro-model-apache-2.0.txt` |
| ONNX Runtime (bundled DLL in the Sherpa package) | MIT upstream | the `-lib` package contains no license file; **not verified from the package**; ship ONNX Runtime's notice with the installer |
| espeak-ng-data folder inside the model archives | GPL-3.0 upstream | present in the downloaded archives but **not used or redistributed** by the suite (Sherpa 2.x ignores it); do not copy it into installers |

Apache-2.0 permits commercial use, including charging for videos that use the generated speech. Obligations: keep license and
notice files with redistributed binaries and models. Not verified: the licensing of Kokoro's training data and of any
individual voice beyond the package-level Apache-2.0 statement; review before relying on it for paid third-party work.

## 6. Adding a provider (for example Qwen3-TTS)

1. Implement `VoiceProvider` in `shared/VoiceSynthesis/src`; report real `capabilities()` (a provider with pitch or
   expression sets those flags and lists the extra `ParamSpec`s; apps show them automatically).
2. Give it model packages with unique ids; reuse the models folder (`<root>/<provider folder>/<package id>`), validation and
   checksum installation pattern.
3. Register it where the registry is created (`movie::voice::registry()` today). Apps need no other change: discovery, voice
   lists, parameter validation, presets and the agent commands are generic. Provider-specific text syntax (like Kokoro's
   `[[...]]`) must be documented in its `description()` and parameter docs.
4. Providers that need a GPU report it in `devices` and fall back to CPU; keep `runtimeStatus()` honest.

## 7. Station requirements (not implemented)

Station links `creation_suite_voice`, creates (or shares) a `VoiceRegistry`, and registers the same providers. It reads voice
presets from the suite entry `voice-presets.json` (already shared: `SuiteVfsJsonStore`). It must run `synthesize()` on a
worker thread and write results through its own media path. Needed from Station's side: the runtime DLLs beside its exe,
the shared models folder (no copy), and a place to show provider capabilities. No change to this library is expected.
