#pragma once

#include <creation/agent/VirtualEngineer.h>
#include <creation/assistant/AssistantSessionHub.h>
#include <juce_core/juce_core.h>

#include <functional>
#include <map>
#include <memory>

namespace creation::agent
{
// A local HTTP API on an app's Virtual Engineer (shared/VirtualEngineer/README.md), so a developer's tools - or
// another agent - can talk to the engineer and look into the app. Loopback only, a random port, a bearer token per
// run. It registers with the suite VFS service's live app registry ({ app, baseUrl, token, pid, instance }) and
// deregisters when it stops; the service lists only apps that are running (GET /suite/apps).
//
//   GET  /v1/status             the app, its open project, whether the engineer is busy, the app's endpoints
//   POST /v1/messages           {"content": "..."} -> 202 {"requestId"}; the request goes to the engineer
//   GET  /v1/requests/{id}      queued | running | completed | failed, with "response" or "error" and "details"
//   POST /v1/cancel             stops waiting for the running request
//   GET  /v1/cards/match?q=...  the cards a request would bring up (tokens, cards, context), nothing sent
//   GET  /v1/app                the app's own endpoints
//   GET  /v1/app/{name}         one of them: whatever the app chose to show (its open graph, its types...)
class AgentApi final : private juce::Thread
{
public:
    AgentApi(VirtualEngineer& engineer);
    ~AgentApi() override;

    // An endpoint for looking into the app, answered on the message thread: GET /v1/app/<name>. Add them before start().
    void addAppEndpoint(const juce::String& name, const juce::String& description, std::function<juce::var()> handler);

    // Explicit operator commands, without a model call. POST /v1/commands/{name} with
    // schema-checked arguments returns a requestId; GET /v1/requests/{id} reports the
    // result. Hosts register their normal UI command handlers, including undo and any
    // confirmation appropriate to that command. Model-issued tools retain their own
    // VirtualEngineer effect gates. Register before start().
    void addAppCommand(const juce::String& name, const juce::String& description,
                       juce::var parameters, ToolHandler handler);

    bool start(juce::String& errorMessage);
    void stop();
    bool isRunning() const { return isThreadRunning(); }
    int getPort() const;
    juce::String getToken() const { return token; }

    // The most recent live registration of this app's API ({ baseUrl, token, ... }), or a void var when it is not
    // running. Asks the VFS service's live app registry.
    static juce::var registration(creation::assets::SuiteAppDomain app);

    // The app's universal assistant conversation hub; when set, /v1/assistant/... serves the shared session contract.
    creation::assistant::AssistantSessionHub* assistantHub = nullptr;

    // For tests: run on-message-thread work where it happens (a console test has no message loop).
    bool runDirectlyForTesting = false;

private:
    struct State;
    struct HttpRequest;
    struct Endpoint
    {
        juce::String description;
        std::function<juce::var()> handler;
    };

    void run() override;
    void handle(juce::StreamingSocket& socket);
    bool onMessageThread(std::function<void()> work, int timeoutMs);
    static bool readRequest(juce::StreamingSocket& socket, HttpRequest& request);
    static bool writeJson(juce::StreamingSocket& socket, int statusCode, const juce::String& statusText, const juce::var& body);

    VirtualEngineer& engineer;
    juce::StreamingSocket listener;
    juce::String token;
    juce::String instance;
    std::shared_ptr<State> state;
    std::map<juce::String, Endpoint> endpoints;
    struct Command { juce::String description; juce::var parameters; ToolHandler handler; };
    std::map<juce::String, Command> commands;
};
} // namespace creation::agent
