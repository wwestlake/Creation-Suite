#pragma once

#include <creation/suite/SuiteSettings.h>

#include <juce_core/juce_core.h>

#include <cstdlib>
#include <stdexcept>

#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace creation::suite::testing
{
// A storage root of a test's own, in the temporary folder (kept short: files materialised under it have long paths): this process and the storage service it starts use a fresh
// settings folder and an empty VFS root, so the test neither reads nor changes the user's suite and does not depend on
// what is already in it. The service is stopped and the folder removed when this goes out of scope.
class IsolatedSuiteRoot
{
public:
    IsolatedSuiteRoot()
        : folder_(juce::File::getSpecialLocation(juce::File::tempDirectory)
                      .getChildFile("dsr-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt())))
    {
        const auto config = folder_.getChildFile("c");
        root_ = folder_.getChildFile("v");
        if (! config.createDirectory() || ! root_.createDirectory())
            throw std::runtime_error("Could not create the test storage folder.");
        _wputenv_s(juce::String(suiteConfigDirectoryVariable).toWideCharPointer(), config.getFullPathName().toWideCharPointer());

        SuiteSettings settings;
        settings.suiteVfsRoot = root_.getFullPathName();
        juce::String error;
        if (! SuiteSettingsStore().save(settings, error))
            throw std::runtime_error("Could not save the test storage settings: " + error.toStdString());
    }

    ~IsolatedSuiteRoot()
    {
#if JUCE_WINDOWS
        const auto record = juce::JSON::parse(root_.getChildFile("VfsHeartbeat.json"));
        if (const auto processId = static_cast<DWORD>(static_cast<int>(record.getProperty("processId", 0))); processId != 0)
        {
            if (HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, processId))
            {
                TerminateProcess(process, 0);
                WaitForSingleObject(process, 10000);
                CloseHandle(process);
            }
        }
#endif
        folder_.deleteRecursively();
    }

    IsolatedSuiteRoot(const IsolatedSuiteRoot&) = delete;
    IsolatedSuiteRoot& operator=(const IsolatedSuiteRoot&) = delete;

private:
    juce::File folder_, root_;
};
}
