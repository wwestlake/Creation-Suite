# Shared voice synthesis (provider interface, pronunciation rules, Kokoro through Sherpa-ONNX).
# The Sherpa-ONNX runtime is loaded at run time (LoadLibrary), so nothing here links against it; only its C header is
# used (ThirdParty/sherpa-onnx). Apache-2.0 license texts are kept in ThirdParty. See docs/VOICE_SYNTHESIS.md.
add_library(creation_suite_voice STATIC
    include/creation/voice/VoiceTypes.h
    include/creation/voice/VoiceProvider.h
    include/creation/voice/VoiceRegistry.h
    include/creation/voice/PronunciationRules.h
    include/creation/voice/AudioUtil.h
    include/creation/voice/SherpaKokoroProvider.h
    src/AudioUtil.cpp
    src/PronunciationRules.cpp
    src/VoiceRegistry.cpp
    src/KokoroEnglishFrontEnd.cpp
    src/KokoroEnglishFrontEnd.h
    src/SherpaKokoroProvider.cpp
)
target_include_directories(creation_suite_voice PUBLIC include PRIVATE ThirdParty)
target_compile_features(creation_suite_voice PUBLIC cxx_std_20)
target_link_libraries(creation_suite_voice PUBLIC juce::juce_core PRIVATE juce::juce_cryptography)
set_target_properties(creation_suite_voice PROPERTIES OUTPUT_NAME "djehuti_suite_voice")

add_executable(creation_suite_voice_tests tests/VoiceSynthesisTests.cpp)
target_link_libraries(creation_suite_voice_tests PRIVATE creation_suite_voice juce::juce_core)
add_test(NAME creation_suite_voice_tests COMMAND creation_suite_voice_tests)
