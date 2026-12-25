# The Suite's universal AI conversation facility: session model + messaging contract (juce_core only, independent of
# every app, the VFS, the MCP gateway and every AI provider) and the reusable conversation component.
add_library(creation_suite_assistant_sessions STATIC
    src/AssistantSessionHub.cpp
    src/AssistantSessionApi.cpp
)
target_include_directories(creation_suite_assistant_sessions PUBLIC include)
target_link_libraries(creation_suite_assistant_sessions PUBLIC juce::juce_core)
target_compile_features(creation_suite_assistant_sessions PUBLIC cxx_std_20)

add_library(creation_suite_assistant_sessions_ui STATIC
    src/AssistantConversationHost.cpp
)
target_link_libraries(creation_suite_assistant_sessions_ui PUBLIC creation_suite_assistant_sessions juce::juce_gui_basics)
target_compile_features(creation_suite_assistant_sessions_ui PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(creation_suite_assistant_sessions PRIVATE /FS)
    target_compile_options(creation_suite_assistant_sessions_ui PRIVATE /FS)
endif()

add_executable(creation_suite_assistant_sessions_smoke tests/AssistantSessionsSmoke.cpp)
target_link_libraries(creation_suite_assistant_sessions_smoke PRIVATE creation_suite_assistant_sessions_ui)
target_compile_definitions(creation_suite_assistant_sessions_smoke PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1)
add_test(NAME creation_suite_assistant_sessions_smoke COMMAND creation_suite_assistant_sessions_smoke)
