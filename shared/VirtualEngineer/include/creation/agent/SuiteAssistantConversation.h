#pragma once

#include <creation/agent/AgentApi.h>
#include <creation/agent/ByokSessionBridge.h>
#include <creation/assistant/AssistantConversationHost.h>

#include <functional>
#include <memory>

namespace creation::agent
{
// The one thing an app adds to get the Suite's universal AI conversation facility: construct it after the engineer and
// its AgentApi (before agentApi.start), and put host() where the AI panels go (a dock panel, a tab). Every assistant
// that connects - the app's own BYOK engineer, a local developer tool, a local MCP client, a remote assistant through
// the MCP gateway, a local model - gets its own panel through the same contract (shared/AssistantSessions). History is
// kept in the suite's VFS (assistants/<app>-sessions.json), never a raw OS file.
class SuiteAssistantConversation final
{
public:
    SuiteAssistantConversation(VirtualEngineer& engineer, AgentApi& api, const juce::String& byokDisplayName = "Virtual Engineer");
    ~SuiteAssistantConversation();

    creation::assistant::AssistantSessionHub& hub() noexcept { return sessions; }
    creation::assistant::AssistantConversationHost& host() noexcept { return conversationHost; }

private:
    VirtualEngineer& engineer;
    creation::assistant::AssistantSessionHub sessions;
    creation::assistant::AssistantConversationHost conversationHost { sessions };
    std::unique_ptr<ByokSessionBridge> byok;
};

// "Connect to LagDaemon": signs this computer in to the user's LagDaemon account through the local Djehuti Connection
// Service (started on demand), which then lets the user's authorized AI assistants work with every running Suite app.
// Every call is non-blocking; `onState` is delivered on the message thread with a one-line state for a menu/status.
class LagDaemonConnect final
{
public:
    static void connect(std::function<void(const juce::String& state)> onState);
    static void refresh(std::function<void(const juce::String& state)> onState);
};
} // namespace creation::agent
