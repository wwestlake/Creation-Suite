#pragma once

#include <creation/assets/ProjectManifest.h>

#include <juce_core/juce_core.h>
#include <functional>

namespace creation::services
{
// HTTP client for reaching the suite VFS service (services/VfsService) --
// the sole owner of the entire VFS, settings entries and project storage
// alike. See docs/architecture/Suite-Shared-Project-Model.md, "Mechanism
// chosen". No caller ever touches VFS files directly; everything here is
// an HTTP round-trip to the one running service process.
//
// Every logical path passed to readEntry/writeEntry/removeEntry is scoped
// under "suite/" by the service itself -- callers just pass their own
// entry name (e.g. "ai-settings.json"), not a full path.
// The wire protocol of the VFS service. The service reports the one it speaks and a client refuses a service older than
// the one it needs. Raise it (in this one place) only when the service's API changes in a way an older service cannot serve.
constexpr int vfsServiceProtocol = 2;
constexpr int minimumVfsServiceProtocol = 2;

class SuiteVfsServiceClient final
{
public:
    // Whether the suite's storage service is there, running (started if it was not) and new enough. Every suite app needs
    // it, so an app checks this once at startup and says what is wrong instead of hanging.
    struct ServiceStatus
    {
        bool ready = false;
        juce::String problem;          // in words a person can act on, set when not ready
        juce::String version;          // of the service that answered
        juce::File executable;         // the service program that was (or would have been) started
    };
    static ServiceStatus checkService(int timeoutMs = 15000);

    struct ProjectSummary
    {
        juce::String projectId;
        creation::assets::ProjectManifest manifest;
        std::int64_t totalSizeBytes = 0;
    };

    // Finds the running service via SuiteProcessRegistry (a fresh heartbeat whose process exists). If there is none it
    // starts the service -- once across every suite app, detached from the caller -- and waits until it answers /health.
    // Called before every operation, so a service that went away is started again and the app reconnects without a
    // restart. Returns false if the service could not be reached within timeoutMs; after a failed launch, calls in the
    // next 30 seconds fail at once instead of waiting again.
    bool discover(int timeoutMs = 10000);

    bool readEntry(const juce::String& logicalPath, juce::MemoryBlock& outData) const;
    bool writeEntry(const juce::String& logicalPath, const juce::MemoryBlock& data) const;
    bool removeEntry(const juce::String& logicalPath) const;

    // Every entry path currently stored (the flat list backing GET /suite/entries) --
    // read-only inspection, not part of the read/write/remove-by-path surface above.
    bool listEntries(juce::StringArray& outPaths) const;

    // The live app registry. An app (or an engineering tool, which registers for discovery only and stores nothing in
    // the VFS) announces { app, baseUrl, token, pid, instance, ... }; listApps returns ONLY the apps that are running,
    // so an app missing from it is not active. Deregister on shutdown; a crash is caught by the service (dead pid /
    // refused connection), so no heartbeat is needed.
    bool registerApp(const juce::var& record) const;
    bool deregisterApp(const juce::String& app, const juce::String& instance) const;
    bool listApps(juce::Array<juce::var>& outApps) const;

    // Project storage -- every project is a real folder the service owns; callers only ever
    // see it by projectId, never a real filesystem path.
    bool createProject(creation::assets::SuiteAppDomain appDomain, const juce::String& projectName,
                       const juce::String& suiteVersion, const juce::String& appVersion,
                       juce::String& outProjectId, creation::assets::ProjectManifest& outManifest,
                       juce::String& errorMessage) const;
    bool readManifest(const juce::String& projectId, creation::assets::ProjectManifest& outManifest,
                      bool* conditionalWritesSupported = nullptr) const;
    // Saves only what changed (creation::assets::computeManifestDelta). `unsupported` means the running service predates the
    // endpoint; the caller then uses compareAndWriteManifest. On `saved`, newRevision is the manifest's revision now.
    enum class ManifestDeltaResult { saved, conflict, failed, unsupported };
    ManifestDeltaResult commitManifestDelta(const juce::String& projectId, const juce::var& delta, int expectedRevision, int& newRevision) const;
    enum class ManifestWriteResult { saved, conflict, failed };
    ManifestWriteResult compareAndWriteManifest(const juce::String& projectId,
        const creation::assets::ProjectManifest& manifest, int expectedRevision,
        creation::assets::ProjectManifest& savedManifest) const;
    // Unfiltered by design -- projects are not owned by any app. See
    // docs/architecture/Suite-Shared-Project-Model.md.
    bool listProjects(juce::Array<ProjectSummary>& outProjects) const;
    bool cloneProject(const juce::String& sourceProjectId, const juce::String& newProjectName,
                      juce::String& outNewProjectId, juce::String& errorMessage) const;
    bool deleteProject(const juce::String& projectId, juce::String& errorMessage) const;

    bool readProjectEntry(const juce::String& projectId, const juce::String& logicalPath, juce::MemoryBlock& outData) const;
    bool writeProjectEntry(const juce::String& projectId, const juce::String& logicalPath, const juce::MemoryBlock& data) const;
    // Streams a file up in pieces (16 MB each), so the size is limited by disk, not by one request. `progress`
    // is called after each piece with the fraction done (0..1); returning false cancels the upload and the
    // half-written copy is discarded. Runs on the calling thread - call it from a worker for big files.
    using ProgressFn = std::function<bool(double fraction)>;
    bool writeProjectEntryFromFile(const juce::String& projectId, const juce::String& logicalPath,
                                   const juce::File& sourceFile, const ProgressFn& progress = {}) const;
    // Streams an entry down into a file in pieces; the same progress/cancel contract as the upload.
    // Falls back to nothing: if the service predates ranged reads this fails (see getLastReadError()).
    bool readProjectEntryToFile(const juce::String& projectId, const juce::String& logicalPath,
                                const juce::File& destination, const ProgressFn& progress = {}) const;
    juce::String getLastReadError() const { return lastReadError_; }
    // One piece of an entry, read into memory (offset/length in bytes; fewer bytes come back at the end of the entry).
    // outTotalSize is the whole entry's size. This is how a big asset is read without ever copying it out to a file.
    // Service-owned open-ended write; begin/write/inspect/finish, bounded 4 MiB pieces.
    // Caller supplies a stable UUID and serialized revision; inspect/retry survives a lost reply.
    // Unfinished bytes remain inside VFS until explicitly finalized; no OS scratch fallback.
    bool streamProjectEntry(const juce::String& projectId,const juce::String& operationId,
                            const juce::String& action,const juce::String& path,juce::int64 offset,
                            juce::int64 revision,const void* bytes,size_t size,juce::var& status) const;
    bool supportsStreamingWrites() const;
    bool readProjectEntryRange(const juce::String& projectId, const juce::String& logicalPath,
                               juce::int64 offset, juce::int64 length,
                               juce::MemoryBlock& outData, juce::int64& outTotalSize) const;
    // True when the last write failed because `progress` returned false.
    bool lastWriteWasCancelled() const { return lastWriteCancelled_; }
    // For tests that run their own stand-in service.
    void setHttpPortForTesting(int port) { httpPort_ = port; }
    // Why the last writeProjectEntry() failed, in words a user can act on ("" after a success).
    juce::String getLastWriteError() const { return lastWriteError_; }
    bool removeProjectEntry(const juce::String& projectId, const juce::String& logicalPath) const;
    bool listProjectEntries(const juce::String& projectId, juce::StringArray& outPaths) const;

private:
    juce::URL entryUrl(const juce::String& logicalPath) const;
    juce::URL entriesUrl() const;
    juce::URL projectEntryUrl(const juce::String& projectId, const juce::String& logicalPath) const;
    juce::URL baseUrl(const juce::String& path) const;

    int httpPort_ = 0;
    int serviceProtocol_ = 0;
    juce::String serviceVersion_;
    mutable juce::String lastWriteError_;
    mutable bool lastWriteCancelled_ = false;
    mutable juce::String lastReadError_;
};
}
