#pragma once

#include <juce_core/juce_core.h>

namespace creation::suite
{
struct SuiteSettings
{
    juce::String suiteVfsRoot;
    // Optional: where the shared model packages (voice synthesis and future model-backed tools) live. Empty = the
    // default, "Models" inside the VFS root. Set it only to put multi-gigabyte models on another drive.
    juce::String sharedModelsRoot;
};

// The name of the suite's storage service, which every suite app needs in order to run.
constexpr const char* vfsServiceExecutableName = "DjehutiSuiteVfsService.exe";
// Named OS mutexes (per Windows session) that keep the service single. The service holds the instance one for its whole
// life and a second copy exits before opening the VFS; apps hold the launch one while they check for and start the
// service, so concurrent app launches start it once.
constexpr const wchar_t* vfsServiceInstanceMutexName = L"Local\\DjehutiSuiteVfsService.Instance";
constexpr const wchar_t* vfsServiceLaunchMutexName = L"Local\\DjehutiSuiteVfsService.Launch";

// Where the installer put the suite's shared services: the folder it recorded in the registry, else the default install
// folder. An empty File if the service is in neither, so a caller can say plainly that it is not installed.
juce::File installedServicesDirectory();

class SuiteSettingsStore final
{
public:
    SuiteSettingsStore();

    SuiteSettings load(juce::String& errorMessage) const;
    bool save(const SuiteSettings& settings, juce::String& errorMessage) const;

    juce::File getSuiteConfigDirectory() const;
    juce::File getSuiteSettingsFile() const;

private:
    SuiteSettings makeDefaultSettings() const;
};
}
