#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace creation::assistant
{
// The Suite's universal AI conversation model. Independent of any app, the VFS, the MCP gateway and every AI
// provider: whatever connects (a local Developer API client, a local MCP client, a remote MCP gateway assistant, a BYOK
// provider, a local model, an external coding agent) is one Session with the same identity, history, status, progress
// and message queue. The connection method is only the `kind` label and the capabilities it declared.
enum class ConnectionKind { localDeveloperApi, localMcp, remoteGateway, byok, localModel, externalAgent };
enum class SessionState { connecting, connected, busy, disconnected };
enum class Direction { fromUser, fromAssistant, system };
// A message to an assistant is `pending` until the assistant has taken it (pushed to it, or retrieved at its next
// interaction); everything else is `delivered`.
enum class Delivery { pending, delivered };
enum class MessageKind { text, progress, result, error };

juce::String toToken(ConnectionKind);
bool fromToken(const juce::String&, ConnectionKind&);
juce::String toToken(SessionState);
juce::String toToken(Direction);
juce::String toToken(Delivery);
juce::String toToken(MessageKind);

struct Message
{
    juce::String id;
    Direction direction = Direction::system;
    MessageKind kind = MessageKind::text;
    Delivery delivery = Delivery::delivered;
    juce::String text;
    juce::var data;
    juce::int64 timeMs = 0;
    juce::int64 deliveredMs = 0;
};

struct Progress
{
    juce::String operation; // what the assistant is doing in the app, empty when nothing
    double fraction = -1.0; // 0..1, negative = unknown
    juce::String text;
};

struct Capabilities
{
    bool canReceivePush = false; // false -> messages to it are queued until it next interacts
    bool streams = false;
};

struct Session
{
    juce::String id;
    juce::String resumeKey; // stable identity of the assistant (client + account), so a reconnect resumes this history
    juce::String displayName;
    ConnectionKind kind = ConnectionKind::externalAgent;
    SessionState state = SessionState::connecting;
    Capabilities capabilities;
    juce::var authContext; // what this connection is authorized to do (scopes, who granted, app instance) - shown, never shared
    Progress progress;
    juce::int64 createdMs = 0, lastActivityMs = 0;
    bool dismissed = false; // the user closed its panel; history is kept
    std::vector<Message> messages;

    int pendingCount() const;
};

struct RegisterRequest
{
    juce::String displayName;
    juce::String resumeKey;
    ConnectionKind kind = ConnectionKind::externalAgent;
    Capabilities capabilities;
    juce::var authContext;
};

// Thread-safe. Listeners are called on whatever thread changed the hub - UI listeners hop to the message thread.
class AssistantSessionHub
{
public:
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void sessionsChanged(const juce::String& sessionId) = 0;
    };

    AssistantSessionHub();
    ~AssistantSessionHub();

    void addListener(Listener*);
    void removeListener(Listener*);

    // Persistence, supplied by the host (the app keeps it in its VFS project, never a raw OS file). History is saved
    // after each change; sessions load as disconnected.
    struct Store
    {
        std::function<juce::var()> load;
        std::function<void(const juce::var&)> save;
    };
    void setStore(Store);

    // Registers (or resumes, by resumeKey) a session; returns its id. `sessionToken` is a fresh secret that
    // authenticates only that session's calls - never persisted, never shared between sessions.
    juce::String registerSession(const RegisterRequest&, juce::String& sessionToken, bool* resumed = nullptr);
    bool authenticate(const juce::String& sessionId, const juce::String& sessionToken) const;
    void endSession(const juce::String& sessionId);          // disconnect; history stays
    void dismissSession(const juce::String& sessionId, bool); // hide/show its panel
    void forgetSession(const juce::String& sessionId);       // delete history (user action only)
    void touch(const juce::String& sessionId);               // assistant is active (marks connected)

    // Push-capable assistants (BYOK, local models, in-process) answer through a responder: messages to them are
    // handed over at once (delivered); the responder replies through postFromAssistant.
    void setResponder(const juce::String& sessionId, std::function<void(const Message&)>);

    Message postFromUser(const juce::String& sessionId, const juce::String& text);
    Message postFromAssistant(const juce::String& sessionId, const juce::String& text, MessageKind = MessageKind::text, const juce::var& data = {});
    Message postSystem(const juce::String& sessionId, const juce::String& text);
    void setProgress(const juce::String& sessionId, const Progress&);
    // Messages waiting for this assistant, oldest first; marks them delivered when `markDelivered`.
    std::vector<Message> fetchPending(const juce::String& sessionId, bool markDelivered = true);
    std::vector<Message> messagesAfter(const juce::String& sessionId, const juce::String& afterId) const;

    std::vector<Session> sessions(bool includeDismissed = true) const;
    bool find(const juce::String& sessionId, Session& out) const;
    // JSON forms (no secrets).
    static juce::var toVar(const Message&);
    static juce::var toVar(const Session&, bool withMessages);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace creation::assistant
