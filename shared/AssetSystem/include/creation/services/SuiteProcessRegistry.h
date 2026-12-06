#pragma once

#include <juce_core/juce_core.h>

namespace creation::services
{
// The one file the VFS service writes so apps can find it: VfsHeartbeat.json, directly in the VFS root next to vfs.bin.
// It holds the service's process id, the random port it chose at start-up, and a timestamp it refreshes. Apps read it;
// they write nothing.
inline constexpr const char* kVfsServiceAppId = "CreationSuiteVfsService";
inline constexpr const char* kVfsHeartbeatFileName = "VfsHeartbeat.json";

// One running suite app's discovery record -- what another process
// needs to find and reach it. oscPort == 0 / pipeName empty means "not
// offering that endpoint" (a process can register purely to be
// discoverable without exposing either IPC-2 or IPC-3 transport itself).
struct SuiteProcessRecord
{
    juce::String appId;
    juce::uint32 processId = 0;
    int oscPort = 0;
    juce::String pipeName;

    // The suite VFS service's localhost HTTP port, 0 if this record isn't
    // the VFS service (or it isn't listening yet). Named distinctly from
    // oscPort/pipeName above rather than reusing either -- this is a
    // different transport, not a third meaning grafted onto a field named
    // for something else.
    int httpPort = 0;

    // The VFS service says which protocol it speaks and which version it is, so a client can refuse a service that is
    // too old instead of failing in some confusing way later. 0 / empty for a service that predates this (or a process
    // that is not the service).
    int serviceProtocol = 0;
    juce::String serviceVersion;

    juce::Time startedAt;
    juce::Time lastHeartbeat;

    // Full path of the project container this process currently has open,
    // or empty if none. This is how another app finds out who to ask for
    // a project before it bothers trying (and failing) to mount it --
    // see SuiteProjectHandoff.h for the actual release request.
    juce::String openProjectContainerPath;
};

// Owns this process's OWN registration file and the background thread
// that keeps it fresh. One instance per running app, held for the
// app's entire lifetime -- construct it, call RegisterSelf() once at
// startup, let it live until the app closes. Never touches any
// real-time thread: all file I/O happens on this class's own
// juce::Thread, which simply sleeps between heartbeats.
//
// A crash (no graceful destructor run) leaves a stale registration file
// behind on purpose rather than trying to detect crashes -- that's
// exactly what SuiteProcessRegistry::EnumerateLiveProcesses' staleness
// filter is for, not something this class needs to handle itself.
class SuiteProcessRegistration final : private juce::Thread
{
public:
    SuiteProcessRegistration();
    ~SuiteProcessRegistration() override;

    // Starts the heartbeat thread and writes the initial registration
    // file immediately (not waiting for the first heartbeat interval to
    // elapse) so a just-started process is discoverable right away. If
    // pipeName is left empty, a real one is generated (unique per app +
    // process) so this process is always reachable for control-channel
    // requests -- see SuiteProjectHandoff.h -- without every caller
    // needing to invent its own naming scheme.
    void RegisterSelf(const juce::String& appId, int oscPort = 0, const juce::String& pipeName = {}, int httpPort = 0);

    // The pipe name this process is actually listening on (whatever was
    // passed to RegisterSelf, or the generated one). Wire a
    // SuiteProjectHandoffListener to this same name so requesters --
    // which read it back out of the registry -- can actually reach it.
    juce::String getPipeName() const noexcept { return pipeName_; }

    // Publishes/clears which project container this process currently has
    // open, so another process can find out who owns a project before
    // trying (and failing) to mount it itself. Rewrites the heartbeat file
    // immediately rather than waiting for the next interval, since a
    // project open/close is exactly the moment another app might be
    // checking.
    // The VFS service calls this before RegisterSelf: the protocol it speaks and its own version.
    void SetServiceInfo(int protocol, const juce::String& version) { serviceProtocol_ = protocol; serviceVersion_ = version; }

    void SetOpenProject(const juce::File& containerFile);
    void ClearOpenProject();

    static constexpr int kHeartbeatIntervalMs = 5000;

private:
    void run() override;
    void WriteHeartbeatFile();
    juce::File RegistrationFile() const;

    juce::String appId_;
    int oscPort_ = 0;
    juce::String pipeName_;
    int httpPort_ = 0;
    int serviceProtocol_ = 0;
    juce::String serviceVersion_;
    juce::Time startedAt_;
    juce::uint32 processId_ = 0;
    juce::String openProjectContainerPath_;
};

// Discovery side -- stateless, callable by any process (whether or not
// it's registered itself) to find its live suite-mates.
class SuiteProcessRegistry final
{
public:
    // Records with no heartbeat within staleSeconds are excluded from
    // the result AND their file is deleted -- a crashed process's stale
    // entry doesn't linger cluttering the registry directory forever.
    // Default of 15s is 3x the heartbeat interval, a standard margin
    // against one missed beat before declaring a process dead.
    static juce::Array<SuiteProcessRecord> EnumerateLiveProcesses(double staleSeconds = 15.0);

    static juce::File RegistryDirectory();
    // This process's OS id (0 where unsupported).
    static juce::uint32 CurrentProcessId();
};
}
