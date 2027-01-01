#include "creation/services/SuiteVfsServiceClient.h"

#include <creation/services/SuiteProcessRegistry.h>
#include <creation/suite/SuiteSettings.h>

#include <atomic>
#include <mutex>
#include <vector>

#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace
{
constexpr const char* kServiceAppId = "CreationSuiteVfsService";

// How an app finds the one storage service, starts it when it is not running, and finds it again after it went away.
// Every SuiteVfsJsonStore/ProjectSession/... call makes its own short-lived client and calls discover() first, so a
// service that stopped (crashed, was killed, or closed itself after an hour idle) is noticed and started again on the next
// call, and the app never needs a restart to get its storage back.
//
// Root cause of the 5 December 2026 outage, corrected here: discover() remembered "a launch was attempted" for the life
// of the app process. After an app had once started the service, it never started it again: when that service later
// went away, every save in that app failed until the app was restarted. A heartbeat left behind by a crashed service
// also kept pointing apps at a dead port for up to 15 seconds, because the record was trusted without checking its
// process. Now a launch failure only holds off retries for a short while (so a missing service does not stall every call
// during startup), a record is trusted only while its process exists, concurrent launches across processes are
// serialized by a named mutex, and the service itself refuses to run twice (Services/VfsService, instance mutex).
std::mutex& discoveryMutex()
{
    static std::mutex m;
    return m;
}

// When the last launch failed (Time::getMillisecondCounter), 0 if none. A failure holds off further launches for
// kLaunchRetryHoldOffMs so a broken install answers at once instead of stalling every caller for the full timeout.
std::atomic<juce::uint32>& lastLaunchFailureMs()
{
    static std::atomic<juce::uint32> t { 0 };
    return t;
}
constexpr juce::uint32 kLaunchRetryHoldOffMs = 30000;

bool processIsAlive(juce::uint32 pid)
{
#if JUCE_WINDOWS
    if (pid == 0) return false;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (handle == nullptr) return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(handle, &code) && code == STILL_ACTIVE;
    CloseHandle(handle);
    return alive;
#else
    return pid != 0;
#endif
}

// A service process exists (it holds its instance mutex from its first moment), even if it has not written its
// heartbeat yet.
bool serviceProcessExists()
{
#if JUCE_WINDOWS
    HANDLE handle = OpenMutexW(SYNCHRONIZE, FALSE, creation::suite::vfsServiceInstanceMutexName().toWideCharPointer());
    if (handle == nullptr) return false;
    CloseHandle(handle);
    return true;
#else
    return false;
#endif
}

// The service's heartbeat record, only if it is fresh AND its process still exists.
bool findLiveService(creation::services::SuiteProcessRecord& out)
{
    // Every VFS operation discovers the service first, and enumerating the heartbeat registry parses one JSON file per
    // suite process: with thousands of reads that alone cost seconds on the calling (often the message) thread. The
    // service a record names stays the same service for as long as its process lives, so reuse the last live record
    // while that process exists; a restarted service has a new process id and falls through to a fresh enumeration.
    static std::mutex cacheMutex;
    static creation::services::SuiteProcessRecord cached;
    static bool haveCached = false;
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (haveCached && processIsAlive(cached.processId))
        {
            out = cached;
            return true;
        }
        haveCached = false;
    }
    for (const auto& record : creation::services::SuiteProcessRegistry::EnumerateLiveProcesses())
    {
        if (record.appId == kServiceAppId && record.httpPort > 0 && processIsAlive(record.processId))
        {
            out = record;
            {
                std::lock_guard<std::mutex> lock(cacheMutex);
                cached = record;
                haveCached = true;
            }
            return true;
        }
    }
    return false;
}

bool serviceAnswers(int port, int timeoutMs)
{
    int statusCode = 0;
    auto stream = juce::URL("http://127.0.0.1:" + juce::String(port) + "/health").createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(timeoutMs)
            .withStatusCode(&statusCode));
    return stream != nullptr && statusCode == 200;
}

// Starts the service as a process of its own: no inherited handles or console, its own process group, and out of the
// launching app's job when Windows allows it, so closing (or killing) the app that happened to start it never takes
// the service down with it.
bool launchServiceDetached(const juce::File& serviceExe)
{
#if JUCE_WINDOWS
    const auto path = serviceExe.getFullPathName();
    const auto folder = serviceExe.getParentDirectory().getFullPathName();
    juce::String commandLine = "\"" + path + "\"";
    std::vector<wchar_t> command(commandLine.toWideCharPointer(), commandLine.toWideCharPointer() + commandLine.length());
    command.push_back(0);

    const auto start = [&](DWORD flags)
    {
        STARTUPINFOW startup {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info {};
        if (! CreateProcessW(path.toWideCharPointer(), command.data(), nullptr, nullptr, FALSE, flags, nullptr,
                             folder.toWideCharPointer(), &startup, &info))
            return false;
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        return true;
    };

    const DWORD detached = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    return start(detached | CREATE_BREAKAWAY_FROM_JOB) || start(detached);   // breakaway is refused inside some jobs
#else
    juce::ChildProcess launcher;
    return launcher.start(serviceExe.getFullPathName(), 0);
#endif
}

// Held while an app checks for and starts the service, so apps launched together start it once.
struct LaunchLock
{
    explicit LaunchLock(int timeoutMs)
    {
#if JUCE_WINDOWS
        handle = CreateMutexW(nullptr, FALSE, creation::suite::vfsServiceLaunchMutexName().toWideCharPointer());
        if (handle != nullptr)
        {
            const auto result = WaitForSingleObject(handle, (DWORD) juce::jmax(0, timeoutMs));
            owned = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        }
#else
        juce::ignoreUnused(timeoutMs);
        owned = true;
#endif
    }
    ~LaunchLock()
    {
#if JUCE_WINDOWS
        if (owned) ReleaseMutex(handle);
        if (handle != nullptr) CloseHandle(handle);
#endif
    }
#if JUCE_WINDOWS
    HANDLE handle = nullptr;
#endif
    bool owned = false;
};

// Where the suite's storage service is, in order: beside the program that is running (every app's build stages the service
// there, see creation_suite_use_vfs_service), then where the installer put it. Nothing is read from AppData: the only thing
// the suite keeps outside the VFS is the VFS root pointer.
juce::File findServiceExecutable()
{
    const juce::File own = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    const juce::File folders[] = { own, creation::suite::installedServicesDirectory() };
    for (const auto& folder : folders)
        if (folder != juce::File() && folder.getChildFile(creation::suite::vfsServiceExecutableName).existsAsFile())
            return folder.getChildFile(creation::suite::vfsServiceExecutableName);

    // Not found anywhere: where it was expected, so a message can name it.
    return own.getChildFile(creation::suite::vfsServiceExecutableName);
}
}

namespace creation::services
{
SuiteVfsServiceClient::ServiceStatus SuiteVfsServiceClient::checkService(int timeoutMs)
{
    ServiceStatus status;
    status.executable = findServiceExecutable();

    SuiteVfsServiceClient client;
    if (! client.discover(timeoutMs))
    {
        status.problem = status.executable.existsAsFile()
            ? "The Djehuti Suite storage service could not be started (" + status.executable.getFullPathName()
                  + "). Djehuti cannot run without it. Restart your computer, and if this message returns, run the Djehuti installer again."
            : "The Djehuti Suite storage service (" + juce::String(creation::suite::vfsServiceExecutableName)
                  + ") is not installed. Djehuti cannot run without it. Run the Djehuti installer again: it installs the service.";
        return status;
    }

    status.version = client.serviceVersion_;
    if (! serviceAnswers(client.httpPort_, 3000))
    {
        status.problem = "The Djehuti Suite storage service is running but does not answer (port "
                         + juce::String(client.httpPort_) + "). Close every Djehuti program and start this one again; if this "
                         "message returns, restart your computer.";
        return status;
    }

    if (client.serviceProtocol_ < minimumVfsServiceProtocol)
    {
        status.problem = "The Djehuti Suite storage service that is running is older than this program needs"
                         + (status.version.isNotEmpty() ? " (version " + status.version + ")" : juce::String())
                         + ". Close every Djehuti program and run the Djehuti installer again, which updates it.";
        return status;
    }

    status.ready = true;
    return status;
}

bool SuiteVfsServiceClient::discover(int timeoutMs)
{
    const auto use = [this](const SuiteProcessRecord& record)
    {
        httpPort_ = record.httpPort;
        serviceProtocol_ = record.serviceProtocol;
        serviceVersion_ = record.serviceVersion;
        return true;
    };

    SuiteProcessRecord record;
    if (findLiveService(record))
        return use(record);

    // Not running. A launch that failed a moment ago is not retried yet (see lastLaunchFailureMs).
    const auto failedAt = lastLaunchFailureMs().load(std::memory_order_acquire);
    if (failedAt != 0 && juce::Time::getMillisecondCounter() - failedAt < kLaunchRetryHoldOffMs)
        return false;

    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) juce::jmax(0, timeoutMs);
    const auto remainingMs = [deadline] { return (int) juce::jmax<juce::int64>(0, (juce::int64) deadline - (juce::int64) juce::Time::getMillisecondCounter()); };

    std::lock_guard<std::mutex> lock(discoveryMutex());   // one launcher per app process...
    LaunchLock launchLock(remainingMs());                 // ...and one across every suite app
    if (findLiveService(record))
        return use(record);

    // A copy that is still starting holds its instance mutex before it writes its heartbeat: wait for it rather than
    // start another.
    if (! serviceProcessExists())
    {
        const auto serviceExe = findServiceExecutable();
        if (! serviceExe.existsAsFile() || ! launchServiceDetached(serviceExe))
        {
            lastLaunchFailureMs().store(juce::jmax<juce::uint32>(1, juce::Time::getMillisecondCounter()), std::memory_order_release);
            return false;
        }
    }

    // Readiness: the heartbeat is written and the service answers HTTP.
    while (remainingMs() > 0)
    {
        if (findLiveService(record) && serviceAnswers(record.httpPort, juce::jmin(1000, juce::jmax(100, remainingMs()))))
        {
            lastLaunchFailureMs().store(0, std::memory_order_release);
            return use(record);
        }
        juce::Thread::sleep(100);
    }

    lastLaunchFailureMs().store(juce::jmax<juce::uint32>(1, juce::Time::getMillisecondCounter()), std::memory_order_release);
    return false;
}

juce::URL SuiteVfsServiceClient::entryUrl(const juce::String& logicalPath) const
{
    return juce::URL("http://127.0.0.1:" + juce::String(httpPort_) + "/suite/entry")
        .withParameter("path", logicalPath);
}

juce::URL SuiteVfsServiceClient::entriesUrl() const
{
    return juce::URL("http://127.0.0.1:" + juce::String(httpPort_) + "/suite/entries");
}

juce::URL SuiteVfsServiceClient::baseUrl(const juce::String& path) const
{
    return juce::URL("http://127.0.0.1:" + juce::String(httpPort_) + path);
}

juce::URL SuiteVfsServiceClient::projectEntryUrl(const juce::String& projectId, const juce::String& logicalPath) const
{
    return baseUrl("/project/entry").withParameter("projectId", projectId).withParameter("path", logicalPath);
}

bool SuiteVfsServiceClient::readEntry(const juce::String& logicalPath, juce::MemoryBlock& outData) const
{
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = entryUrl(logicalPath).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    outData.reset();
    stream->readIntoMemoryBlock(outData);
    return true;
}

bool SuiteVfsServiceClient::writeEntry(const juce::String& logicalPath, const juce::MemoryBlock& data) const
{
    if (httpPort_ <= 0)
        return false;

    auto url = entryUrl(logicalPath).withPOSTData(data);

    int statusCode = 0;
    auto stream = url.createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("PUT")
            .withConnectionTimeoutMs(5000)
            .withExtraHeaders("Content-Type: application/octet-stream\r\n")
            .withStatusCode(&statusCode));

    return stream != nullptr && statusCode == 200;
}

bool SuiteVfsServiceClient::removeEntry(const juce::String& logicalPath) const
{
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = entryUrl(logicalPath).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("DELETE")
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    return stream != nullptr && statusCode == 200;
}

bool SuiteVfsServiceClient::listEntries(juce::StringArray& outPaths) const
{
    outPaths.clear();
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = entriesUrl().createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* array = parsed.getArray();
    if (array == nullptr)
        return false;

    for (const auto& entry : *array)
        outPaths.add(entry.toString());

    return true;
}

bool SuiteVfsServiceClient::registerApp(const juce::var& record) const
{
    if (httpPort_ <= 0)
        return false;
    const auto json = juce::JSON::toString(record, false);
    const juce::MemoryBlock data(json.toRawUTF8(), json.getNumBytesAsUTF8());
    int statusCode = 0;
    auto stream = baseUrl("/suite/apps/register").withPOSTData(data).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("POST")
            .withConnectionTimeoutMs(5000)
            .withExtraHeaders("Content-Type: application/json\r\n")
            .withStatusCode(&statusCode));
    return stream != nullptr && statusCode == 200;
}

bool SuiteVfsServiceClient::deregisterApp(const juce::String& app, const juce::String& instance) const
{
    if (httpPort_ <= 0)
        return false;
    int statusCode = 0;
    auto stream = baseUrl("/suite/apps?app=" + juce::URL::addEscapeChars(app, true) + "&instance=" + juce::URL::addEscapeChars(instance, true))
        .createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("DELETE")
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));
    return stream != nullptr && statusCode == 200;
}

bool SuiteVfsServiceClient::listApps(juce::Array<juce::var>& outApps) const
{
    outApps.clear();
    if (httpPort_ <= 0)
        return false;
    int statusCode = 0;
    auto stream = baseUrl("/suite/apps").createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));
    if (stream == nullptr || statusCode != 200)
        return false;
    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* array = parsed.getArray();
    if (array == nullptr)
        return false;
    outApps = *array;
    return true;
}

bool SuiteVfsServiceClient::createProject(creation::assets::SuiteAppDomain appDomain, const juce::String& projectName,
                                          const juce::String& suiteVersion, const juce::String& appVersion,
                                          juce::String& outProjectId, creation::assets::ProjectManifest& outManifest,
                                          juce::String& errorMessage) const
{
    if (httpPort_ <= 0)
    {
        errorMessage = "The suite VFS service has not been discovered yet.";
        return false;
    }

    auto* body = new juce::DynamicObject();
    body->setProperty("appDomain", creation::assets::toStorageToken(appDomain));
    body->setProperty("projectName", projectName);
    body->setProperty("suiteVersion", suiteVersion);
    body->setProperty("appVersion", appVersion);
    const auto json = juce::JSON::toString(juce::var(body), false);
    const juce::MemoryBlock data(json.toRawUTF8(), json.getNumBytesAsUTF8());

    int statusCode = 0;
    auto stream = baseUrl("/project/create").withPOSTData(data).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("POST")
            .withConnectionTimeoutMs(5000)
            .withExtraHeaders("Content-Type: application/json\r\n")
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
    {
        errorMessage = "Could not create the project.";
        return false;
    }

    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* object = parsed.getDynamicObject();
    if (object == nullptr)
    {
        errorMessage = "The service returned an unexpected response.";
        return false;
    }

    outProjectId = object->getProperty("projectId").toString();
    return creation::assets::fromVar(object->getProperty("manifest"), outManifest);
}

bool SuiteVfsServiceClient::readManifest(const juce::String& projectId, creation::assets::ProjectManifest& outManifest,
                                        bool* conditionalWritesSupported) const
{
    if (conditionalWritesSupported != nullptr) *conditionalWritesSupported = false;
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    juce::StringPairArray responseHeaders;
    auto stream = baseUrl("/project/manifest").withParameter("projectId", projectId).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withResponseHeaders(&responseHeaders)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    if (!creation::assets::fromVar(juce::JSON::parse(stream->readEntireStreamAsString()), outManifest)) return false;
    if (conditionalWritesSupported != nullptr)
        *conditionalWritesSupported = responseHeaders.getValue("X-Djehuti-Manifest-CAS", {}) == "1";
    return true;
}

SuiteVfsServiceClient::ManifestDeltaResult SuiteVfsServiceClient::commitManifestDelta(
    const juce::String& projectId, const juce::var& delta, int expectedRevision, int& newRevision) const
{
    if (httpPort_ <= 0 || expectedRevision < 0) return ManifestDeltaResult::failed;
    const auto json = juce::JSON::toString(delta, true);
    int statusCode = 0;
    auto stream = baseUrl("/project/manifest/delta").withParameter("projectId", projectId)
        .withPOSTData(juce::MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8())).createInputStream(
            juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                .withHttpRequestCmd("POST").withConnectionTimeoutMs(5000)
                .withExtraHeaders("Content-Type: application/json\r\nIf-Match: " + juce::String(expectedRevision) + "\r\n")
                .withStatusCode(&statusCode));
    if (statusCode == 409) return ManifestDeltaResult::conflict;
    if (statusCode == 404 || statusCode == 405) return ManifestDeltaResult::unsupported;   // an older service has no such route
    if (stream == nullptr || statusCode != 200) return ManifestDeltaResult::failed;
    const auto reply = juce::JSON::parse(stream->readEntireStreamAsString());
    newRevision = static_cast<int>(reply["revision"]);
    return newRevision > expectedRevision ? ManifestDeltaResult::saved : ManifestDeltaResult::failed;
}

SuiteVfsServiceClient::ManifestWriteResult SuiteVfsServiceClient::compareAndWriteManifest(
    const juce::String& projectId, const creation::assets::ProjectManifest& manifest,
    int expectedRevision, creation::assets::ProjectManifest& savedManifest) const
{
    if (httpPort_ <= 0 || expectedRevision < 0) return ManifestWriteResult::failed;
    const auto json = creation::assets::serializeManifest(manifest, false);
    int statusCode = 0;
    auto stream = baseUrl("/project/manifest").withParameter("projectId", projectId)
        .withPOSTData(juce::MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8())).createInputStream(
            juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                .withHttpRequestCmd("PUT").withConnectionTimeoutMs(5000)
                .withExtraHeaders("Content-Type: application/json\r\nIf-Match: " + juce::String(expectedRevision) + "\r\n")
                .withStatusCode(&statusCode));
    if (statusCode == 409) return ManifestWriteResult::conflict;
    if (stream == nullptr || statusCode != 200
        || !creation::assets::fromVar(juce::JSON::parse(stream->readEntireStreamAsString()), savedManifest)
        || savedManifest.projectId != projectId || savedManifest.revision <= expectedRevision)
        return ManifestWriteResult::failed;
    return ManifestWriteResult::saved;
}

bool SuiteVfsServiceClient::listProjects(juce::Array<ProjectSummary>& outProjects) const
{
    outProjects.clear();
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = baseUrl("/project/list").createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* array = parsed.getArray();
    if (array == nullptr)
        return false;

    for (const auto& entry : *array)
    {
        const auto* object = entry.getDynamicObject();
        if (object == nullptr)
            continue;

        ProjectSummary summary;
        summary.projectId = object->getProperty("projectId").toString();
        creation::assets::fromVar(object->getProperty("manifest"), summary.manifest);
        summary.totalSizeBytes = static_cast<std::int64_t>(static_cast<juce::int64>(object->getProperty("totalSizeBytes")));
        outProjects.add(summary);
    }

    return true;
}

bool SuiteVfsServiceClient::cloneProject(const juce::String& sourceProjectId, const juce::String& newProjectName,
                                         juce::String& outNewProjectId, juce::String& errorMessage) const
{
    if (httpPort_ <= 0)
    {
        errorMessage = "The suite VFS service has not been discovered yet.";
        return false;
    }

    auto* body = new juce::DynamicObject();
    body->setProperty("sourceProjectId", sourceProjectId);
    body->setProperty("newProjectName", newProjectName);
    const auto json = juce::JSON::toString(juce::var(body), false);
    const juce::MemoryBlock data(json.toRawUTF8(), json.getNumBytesAsUTF8());

    int statusCode = 0;
    auto stream = baseUrl("/project/clone").withPOSTData(data).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("POST")
            .withConnectionTimeoutMs(5000)
            .withExtraHeaders("Content-Type: application/json\r\n")
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
    {
        errorMessage = "Could not clone the project.";
        return false;
    }

    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* object = parsed.getDynamicObject();
    if (object == nullptr)
    {
        errorMessage = "The service returned an unexpected response.";
        return false;
    }

    outNewProjectId = object->getProperty("projectId").toString();
    return true;
}

bool SuiteVfsServiceClient::deleteProject(const juce::String& projectId, juce::String& errorMessage) const
{
    if (httpPort_ <= 0)
    {
        errorMessage = "The suite VFS service has not been discovered yet.";
        return false;
    }

    int statusCode = 0;
    auto stream = baseUrl("/project").withParameter("projectId", projectId).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("DELETE")
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
    {
        errorMessage = "Could not delete the project.";
        return false;
    }

    return true;
}

bool SuiteVfsServiceClient::readProjectEntry(const juce::String& projectId, const juce::String& logicalPath, juce::MemoryBlock& outData) const
{
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = projectEntryUrl(projectId, logicalPath).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    outData.reset();
    stream->readIntoMemoryBlock(outData);
    return true;
}

namespace
{
constexpr juce::int64 kChunkBytes = 16 * 1024 * 1024;
// Anything bigger than this goes up in pieces; the service refuses a single request over 100 MB, and a
// piece is also what lets a big upload report progress and be cancelled.
constexpr juce::int64 kSingleRequestLimit = 24 * 1024 * 1024;
}

bool SuiteVfsServiceClient::readProjectEntryRange(const juce::String& projectId, const juce::String& logicalPath,
                                                  juce::int64 offset, juce::int64 length,
                                                  juce::MemoryBlock& outData, juce::int64& outTotalSize) const
{
    outData.reset();
    outTotalSize = -1;
    if (httpPort_ <= 0 || offset < 0 || length < 0)
        return false;

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        juce::StringPairArray headers;
        int statusCode = 0;
        auto url = baseUrl("/project/entry/range")
                       .withParameter("projectId", projectId)
                       .withParameter("path", logicalPath)
                       .withParameter("offset", juce::String(offset))
                       .withParameter("length", juce::String(length));

        auto stream = url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                                .withConnectionTimeoutMs(120000)
                                                .withResponseHeaders(&headers)
                                                .withStatusCode(&statusCode));
        if (stream == nullptr)
            continue; // the connection dropped: the same piece is safe to ask for again

        if (statusCode != 200)
            return false; // a definite answer (not found, out of range) will not improve by retrying

        stream->readIntoMemoryBlock(outData);
        outTotalSize = headers.getValue("X-Total-Size", "-1").getLargeIntValue();
        return outTotalSize >= 0;
    }

    return false;
}

bool SuiteVfsServiceClient::readProjectEntryToFile(const juce::String& projectId, const juce::String& logicalPath,
                                                   const juce::File& destination, const ProgressFn& progress) const
{
    lastReadError_ = {};

    if (httpPort_ <= 0)
    {
        lastReadError_ = "the project service is not running";
        return false;
    }

    if (! destination.getParentDirectory().createDirectory())
    {
        lastReadError_ = "the destination folder could not be created";
        return false;
    }

    destination.deleteFile();
    auto out = std::make_unique<juce::FileOutputStream>(destination);
    if (out->failedToOpen())
    {
        lastReadError_ = "the destination file could not be opened for writing";
        return false;
    }

    juce::int64 offset = 0;
    juce::int64 total = -1;

    do
    {
        bool got = false;
        int statusCode = 0;
        for (int attempt = 0; attempt < 3 && ! got; ++attempt)
        {
            juce::StringPairArray headers;
            statusCode = 0;
            auto url = baseUrl("/project/entry/range")
                           .withParameter("projectId", projectId)
                           .withParameter("path", logicalPath)
                           .withParameter("offset", juce::String(offset))
                           .withParameter("length", juce::String(kChunkBytes));

            auto stream = url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                                    .withConnectionTimeoutMs(120000)
                                                    .withResponseHeaders(&headers)
                                                    .withStatusCode(&statusCode));
            if (stream == nullptr)
                continue;

            if (statusCode != 200)
                break;

            juce::MemoryBlock piece;
            stream->readIntoMemoryBlock(piece);
            total = headers.getValue("X-Total-Size", "-1").getLargeIntValue();
            if (total < 0)
                break;

            if (piece.getSize() > 0 && ! out->write(piece.getData(), piece.getSize()))
            {
                lastReadError_ = "the destination file could not be written (disk full?)";
                out.reset();
                destination.deleteFile();
                return false;
            }
            offset += (juce::int64) piece.getSize();
            got = true;
            if (piece.getSize() == 0)
                total = offset; // nothing more to read
        }

        // A service that predates ranged reads answers 404 to the range request: fall back to the plain read it does have.
        if (! got && statusCode == 404 && offset == 0)
        {
            juce::MemoryBlock whole;
            if (readProjectEntry(projectId, logicalPath, whole))
            {
                if (whole.getSize() > 0 && ! out->write(whole.getData(), whole.getSize()))
                {
                    lastReadError_ = "the destination file could not be written (disk full?)";
                    out.reset();
                    destination.deleteFile();
                    return false;
                }
                out->flush();
                if (progress)
                    progress(1.0);
                return true;
            }
        }

        if (! got)
        {
            lastReadError_ = statusCode == 404
                               ? "the project service could not find that file, or is out of date and cannot send large files - restart Djehuti Station and its project service"
                               : "the project service stopped answering during the download";
            out.reset();
            destination.deleteFile();
            return false;
        }

        if (progress && ! progress(total > 0 ? (double) offset / (double) total : 1.0))
        {
            lastReadError_ = "cancelled";
            out.reset();
            destination.deleteFile();
            return false;
        }
    } while (offset < total);

    out->flush();
    return true;
}

bool SuiteVfsServiceClient::writeProjectEntryFromFile(const juce::String& projectId, const juce::String& logicalPath,
                                                      const juce::File& sourceFile, const ProgressFn& progress) const
{
    lastWriteError_ = {};
    lastWriteCancelled_ = false;

    if (httpPort_ <= 0)
    {
        lastWriteError_ = "the project service is not running";
        return false;
    }

    juce::FileInputStream input(sourceFile);
    if (input.failedToOpen())
    {
        lastWriteError_ = "the file could not be opened for reading";
        return false;
    }

    const auto total = input.getTotalLength();

    // Small files go up as one plain request - the same call an older project service already understands, so a
    // newer app keeps working against a service that predates chunked uploads.
    if (total > 0 && total <= kSingleRequestLimit)
    {
        juce::MemoryBlock whole;
        if (input.readIntoMemoryBlock(whole) != total)
        {
            lastWriteError_ = "the file could not be read (it may have been moved or changed)";
            return false;
        }

        if (! writeProjectEntry(projectId, logicalPath, whole))
            return false;

        if (progress)
            progress(1.0);
        return true;
    }

    juce::MemoryBlock piece;
    juce::int64 offset = 0;

    const auto discardPartial = [&]
    {
        auto url = baseUrl("/project/entry/chunk").withParameter("projectId", projectId).withParameter("path", logicalPath);
        int status = 0;
        auto stream = url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                                .withHttpRequestCmd("DELETE")
                                                .withConnectionTimeoutMs(5000)
                                                .withStatusCode(&status));
        juce::ignoreUnused(stream);
    };

    do
    {
        const auto thisPiece = juce::jmin(kChunkBytes, total - offset);
        piece.setSize((size_t) thisPiece);
        if (thisPiece > 0 && input.read(piece.getData(), (int) thisPiece) != (int) thisPiece)
        {
            lastWriteError_ = "the file could not be read (it may have been moved or changed)";
            discardPartial();
            return false;
        }

        bool sent = false;
        int statusCode = 0;
        juce::String reply;
        for (int attempt = 0; attempt < 3 && ! sent; ++attempt)
        {
            auto url = baseUrl("/project/entry/chunk")
                           .withParameter("projectId", projectId)
                           .withParameter("path", logicalPath)
                           .withParameter("offset", juce::String(offset))
                           .withParameter("total", juce::String(total))
                           .withPOSTData(piece);

            statusCode = 0;
            auto stream = url.createInputStream(
                juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                    .withHttpRequestCmd("PUT")
                    .withConnectionTimeoutMs(120000)
                    .withExtraHeaders("Content-Type: application/octet-stream\r\n")
                    .withStatusCode(&statusCode));

            if (stream == nullptr)
                continue; // the connection dropped; the same piece is safe to send again

            reply = stream->readEntireStreamAsString().substring(0, 160).trim();
            if (statusCode == 200)
                sent = true;
            else
                break; // a definite answer (out of order, disk full, ...) will not improve by retrying
        }

        if (! sent)
        {
            if (statusCode == 404)
                lastWriteError_ = "the project service is out of date and cannot take large files - close Djehuti Station and its project service, then start it again";
            else if (statusCode == 0)
                lastWriteError_ = "the project service stopped answering during the upload";
            else
                lastWriteError_ = "the project service refused the upload (HTTP " + juce::String(statusCode)
                                + (reply.isNotEmpty() ? ": " + reply : juce::String()) + ")";
            discardPartial();
            return false;
        }

        offset += thisPiece;

        if (progress && ! progress(total > 0 ? (double) offset / (double) total : 1.0))
        {
            lastWriteCancelled_ = true;
            lastWriteError_ = "cancelled";
            if (offset < total)
                discardPartial();
            return false;
        }
    } while (offset < total);

    return true;
}

bool SuiteVfsServiceClient::writeProjectEntry(const juce::String& projectId, const juce::String& logicalPath, const juce::MemoryBlock& data) const
{
    lastWriteError_ = {};
    lastWriteCancelled_ = false;

    if ((juce::int64) data.getSize() > kSingleRequestLimit && httpPort_ > 0)
    {
        // Too big for one request: spool it to a temporary file and stream it up in pieces.
        juce::TemporaryFile temp;
        if (! temp.getFile().replaceWithData(data.getData(), data.getSize()))
        {
            lastWriteError_ = "a temporary copy of the data could not be written";
            return false;
        }
        return writeProjectEntryFromFile(projectId, logicalPath, temp.getFile());
    }

    if (httpPort_ <= 0)
    {
        lastWriteError_ = "the project service is not running";
        return false;
    }

    auto url = projectEntryUrl(projectId, logicalPath).withPOSTData(data);

    // The whole entry goes up in one request, so a big file (a video) needs far longer than the usual 5 s:
    // allow about a second per 10 MB on top of the base, capped at ten minutes.
    const auto timeoutMs = 5000 + (int) juce::jmin<juce::int64>(600000, (juce::int64) (data.getSize() / 10000));

    int statusCode = 0;
    auto stream = url.createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("PUT")
            .withConnectionTimeoutMs(timeoutMs)
            .withExtraHeaders("Content-Type: application/octet-stream\r\n")
            .withStatusCode(&statusCode));

    if (stream == nullptr)
    {
        lastWriteError_ = "the project service did not answer the upload of "
                        + juce::File::descriptionOfSizeInBytes((juce::int64) data.getSize())
                        + " (the file may be too large, or the service stopped)";
        return false;
    }

    if (statusCode != 200)
    {
        const auto reply = stream->readEntireStreamAsString().substring(0, 160).trim();
        lastWriteError_ = "the project service answered HTTP " + juce::String(statusCode)
                        + (reply.isNotEmpty() ? " (" + reply + ")" : juce::String());
        return false;
    }

    return true;
}

bool SuiteVfsServiceClient::removeProjectEntry(const juce::String& projectId, const juce::String& logicalPath) const
{
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = projectEntryUrl(projectId, logicalPath).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withHttpRequestCmd("DELETE")
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    return stream != nullptr && statusCode == 200;
}

bool SuiteVfsServiceClient::listProjectEntries(const juce::String& projectId, juce::StringArray& outPaths) const
{
    outPaths.clear();
    if (httpPort_ <= 0)
        return false;

    int statusCode = 0;
    auto stream = baseUrl("/project/entries").withParameter("projectId", projectId).createInputStream(
        juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs(5000)
            .withStatusCode(&statusCode));

    if (stream == nullptr || statusCode != 200)
        return false;

    const auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    const auto* array = parsed.getArray();
    if (array == nullptr)
        return false;

    for (const auto& entry : *array)
        outPaths.add(entry.toString());

    return true;
}

bool SuiteVfsServiceClient::supportsStreamingWrites() const
{
    if(httpPort_<=0)return false;int status=0;
    auto stream=baseUrl("/project/stream/capabilities").createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress).withConnectionTimeoutMs(5000).withStatusCode(&status));
    return stream && status==200 && (int)juce::JSON::parse(stream->readEntireStreamAsString())["version"]==1;
}
bool SuiteVfsServiceClient::streamProjectEntry(const juce::String& project,const juce::String& operation,const juce::String& action,
                                               const juce::String& path,juce::int64 offset,juce::int64 revision,
                                               const void* bytes,size_t size,juce::var& result) const
{
    lastWriteError_={};if(httpPort_<=0 || size>4194304){lastWriteError_="Streaming service unavailable or piece too large.";return false;}
    auto url=baseUrl("/project/stream").withParameter("projectId",project).withParameter("operationId",operation).withParameter("action",action)
        .withParameter("path",path).withParameter("offset",juce::String(offset)).withParameter("revision",juce::String(revision)).withPOSTData(juce::MemoryBlock(bytes,size));
    int code=0;auto reply=url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress).withHttpRequestCmd("PUT")
        .withConnectionTimeoutMs(8000).withExtraHeaders("Content-Type: application/octet-stream\r\n").withStatusCode(&code));
    if(!reply){lastWriteError_="Streaming request timed out; inspect retained operation before retrying.";return false;}
    const auto text=reply->readEntireStreamAsString();if(code!=200){lastWriteError_=text.substring(0,512);return false;}
    result=juce::JSON::parse(text);return result.isObject();
}
}
