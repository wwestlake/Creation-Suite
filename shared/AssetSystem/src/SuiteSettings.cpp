#include "creation/suite/SuiteStoragePaths.h"
#include "creation/suite/SuiteSettings.h"

namespace creation::suite
{
juce::File installedServicesDirectory()
{
    // The installer records the folder it put the shared services in; the default is where it puts them unless told otherwise.
    juce::String recorded;
#if JUCE_WINDOWS
    recorded = juce::WindowsRegistry::getValue("HKEY_LOCAL_MACHINE\\SOFTWARE\\LagDaemon Software\\Djehuti Suite\\ServicesDir", {},
                                               juce::WindowsRegistry::WoW64_64bit);
#endif
    if (recorded.isNotEmpty() && juce::File(recorded).getChildFile(vfsServiceExecutableName).existsAsFile())
        return juce::File(recorded);

    const auto standard = juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory)
                              .getChildFile("Djehuti Suite").getChildFile("Services");
    return standard.getChildFile(vfsServiceExecutableName).existsAsFile() ? standard : juce::File();
}
}

namespace
{
juce::var createJsonObject(const creation::suite::SuiteSettings& settings)
{
    auto* object = new juce::DynamicObject();
    object->setProperty("suiteVfsRoot", settings.suiteVfsRoot);
    if (settings.sharedModelsRoot.isNotEmpty())
        object->setProperty("sharedModelsRoot", settings.sharedModelsRoot);
    return juce::var(object);
}

juce::String readStringProperty(const juce::var& json, const juce::Identifier& propertyName)
{
    if (auto* object = json.getDynamicObject())
        return object->getProperty(propertyName).toString();

    return {};
}

void assignIfPresent(const juce::var& json, const juce::Identifier& propertyName, juce::String& target)
{
    auto value = readStringProperty(json, propertyName).trim();
    if (value.isNotEmpty())
        target = value;
}
}

namespace creation::suite
{
SuiteSettingsStore::SuiteSettingsStore() = default;

SuiteSettings SuiteSettingsStore::load(juce::String& errorMessage) const
{
    auto settings = makeDefaultSettings();
    auto settingsFile = getSuiteSettingsFile();
    if (! settingsFile.existsAsFile())
        return settings;

    auto parsed = juce::JSON::parse(settingsFile);
    if (parsed.isVoid())
    {
        errorMessage = "Could not parse the suite settings file. Using defaults.";
        return settings;
    }

    assignIfPresent(parsed, "suiteVfsRoot", settings.suiteVfsRoot);
    assignIfPresent(parsed, "sharedModelsRoot", settings.sharedModelsRoot);
    return settings;
}

bool SuiteSettingsStore::save(const SuiteSettings& settings, juce::String& errorMessage) const
{
    auto configDirectory = getSuiteConfigDirectory();
    if (! configDirectory.exists() && ! configDirectory.createDirectory())
    {
        errorMessage = "Could not create the suite configuration folder.";
        return false;
    }

    auto jsonText = juce::JSON::toString(createJsonObject(settings), true);
    if (! getSuiteSettingsFile().replaceWithText(jsonText))
    {
        errorMessage = "Could not save the suite settings file.";
        return false;
    }

    return true;
}

namespace
{
juce::String serviceMutexName(const char* purpose)
{
    const auto overridden = juce::SystemStats::getEnvironmentVariable(suiteConfigDirectoryVariable, {});
    return juce::String("Local\\DjehutiSuiteVfsService.") + purpose
        + (overridden.isNotEmpty() ? "." + juce::String::toHexString(overridden.toLowerCase().hashCode64()) : juce::String());
}
}

juce::String vfsServiceInstanceMutexName() { return serviceMutexName("Instance"); }
juce::String vfsServiceLaunchMutexName() { return serviceMutexName("Launch"); }

juce::File SuiteSettingsStore::getSuiteConfigDirectory() const
{
    if (const auto overridden = juce::SystemStats::getEnvironmentVariable(suiteConfigDirectoryVariable, {}); overridden.isNotEmpty())
        return juce::File(overridden);

    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Djehuti-Suite");
}

juce::File SuiteSettingsStore::getSuiteSettingsFile() const
{
    return getSuiteConfigDirectory().getChildFile("suite-settings.json");
}

SuiteSettings SuiteSettingsStore::makeDefaultSettings() const
{
    // There is NO default VFS root. The user chooses it once (a large drive that is not the system drive) and only
    // that pointer is saved on the OS filesystem; until then suiteVfsRoot stays empty and the suite asks for it. A
    // built-in default would silently put the whole VFS - projects, caches, everything - on the system drive.
    SuiteSettings settings;
    // The service is found beside the running program (each app build stages it there), not through a saved setting.
    return settings;
}
}
