#include <creation/agent/SuiteAssistantConversation.h>

#include <creation/services/SuiteVfsJsonStore.h>

namespace creation::agent
{
namespace
{
juce::String storePath(creation::assets::SuiteAppDomain app)
{
    return "assistants/" + creation::assets::toStorageToken(app) + "-sessions.json";
}

// The BYOK panel's own controls: stop the running request, undo its changes.
class ByokBar final : public juce::Component
{
public:
    explicit ByokBar(VirtualEngineer& e) : engineer(e)
    {
        stop.onClick = [this] { engineer.cancel(); };
        undo.onClick = [this] { engineer.undoLastRequest(false); };
        addAndMakeVisible(stop);
        addAndMakeVisible(undo);
    }
    void resized() override
    {
        auto a = getLocalBounds().reduced(4, 2);
        stop.setBounds(a.removeFromLeft(70));
        a.removeFromLeft(4);
        undo.setBounds(a.removeFromLeft(140));
    }

private:
    VirtualEngineer& engineer;
    juce::TextButton stop { "Stop" }, undo { "Undo last request" };
};
} // namespace

SuiteAssistantConversation::SuiteAssistantConversation(VirtualEngineer& e, AgentApi& api, const juce::String& byokName) : engineer(e)
{
    const auto path = storePath(engineer.getApp());
    sessions.setStore({ [path] {
                           juce::String error;
                           return creation::services::SuiteVfsJsonStore::loadJson(path, error);
                       },
                        [path](const juce::var& v) {
                            juce::String error;
                            creation::services::SuiteVfsJsonStore::saveJson(path, v, error);
                        } });
    conversationHost.onPanelCreated = [this](creation::assistant::AssistantConversationPanel& panel, const creation::assistant::Session& s) {
        if (s.kind == creation::assistant::ConnectionKind::byok)
            panel.setAccessory(std::make_unique<ByokBar>(engineer), 28);
    };
    byok = std::make_unique<ByokSessionBridge>(engineer, sessions, byokName);
    api.assistantHub = &sessions;
}

SuiteAssistantConversation::~SuiteAssistantConversation()
{
    byok.reset();
}

namespace
{
juce::File serviceFile()
{
    if (const auto dir = juce::SystemStats::getEnvironmentVariable("DJEHUTI_CONNECT_DIR", {}); dir.isNotEmpty())
        return juce::File(dir).getChildFile("connect").getChildFile("service.json");
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Djehuti-Suite").getChildFile("connect").getChildFile("service.json");
}

juce::File serviceExe()
{
    if (const auto env = juce::SystemStats::getEnvironmentVariable("DJEHUTI_CONNECT_EXE", {}); env.isNotEmpty())
        return juce::File(env);
    auto dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    for (int up = 0; up < 4; ++up, dir = dir.getParentDirectory())
        for (const auto& rel : { "DjehutiConnect.exe", "services/DjehutiConnect.exe", "ConnectionService/DjehutiConnect.exe" })
            if (dir.getChildFile(rel).existsAsFile())
                return dir.getChildFile(rel);
    return {};
}

juce::var serviceCall(const juce::String& method, const juce::String& path)
{
    const auto info = juce::JSON::parse(serviceFile());
    const auto base = info.getProperty("baseUrl", {}).toString();
    if (base.isEmpty())
        return {};
    auto url = juce::URL(base + path).withPOSTData(method == "POST" ? "{}" : juce::String());
    auto options = juce::URL::InputStreamOptions(method == "POST" ? juce::URL::ParameterHandling::inPostData : juce::URL::ParameterHandling::inAddress)
                       .withExtraHeaders("Authorization: Bearer " + info.getProperty("token", {}).toString() + "\r\nContent-Type: application/json")
                       .withHttpRequestCmd(method)
                       .withConnectionTimeoutMs(3000);
    if (auto stream = url.createInputStream(options))
        return juce::JSON::parse(stream->readEntireStreamAsString());
    return {};
}

juce::String describe(const juce::var& status)
{
    if (! status.isObject())
        return "Not running";
    const auto s = status.getProperty("status", {}).toString();
    if (s == "connected")
        return "Connected to LagDaemon (" + juce::String(status.getProperty("apps", {}).size()) + " apps shared)";
    return "LagDaemon: " + (s.isEmpty() ? juce::String("unknown") : s) + (static_cast<bool>(status.getProperty("connected", false)) ? "" : " - sign-in needed");
}

void deliver(std::function<void(const juce::String&)> cb, juce::String text)
{
    juce::MessageManager::callAsync([cb = std::move(cb), text = std::move(text)] { if (cb) cb(text); });
}
} // namespace

void LagDaemonConnect::refresh(std::function<void(const juce::String&)> onState)
{
    juce::Thread::launch([onState] { deliver(onState, describe(serviceCall("GET", "/status"))); });
}

void LagDaemonConnect::connect(std::function<void(const juce::String&)> onState)
{
    juce::Thread::launch([onState] {
        if (! serviceCall("GET", "/status").isObject())
        {
            const auto exe = serviceExe();
            if (! exe.existsAsFile())
                return deliver(onState, "The LagDaemon connection service (DjehutiConnect.exe) was not found next to this app.");
            if (! exe.startAsProcess("run")) // detached: the service outlives this app
                return deliver(onState, "The LagDaemon connection service could not be started.");
            for (int i = 0; i < 30 && ! serviceCall("GET", "/status").isObject(); ++i)
                juce::Thread::sleep(250);
        }
        const auto reply = serviceCall("POST", "/connect");
        deliver(onState, reply.isObject() ? "Sign in to LagDaemon in your browser to finish connecting."
                                          : "The LagDaemon connection service did not answer.");
    });
}
} // namespace creation::agent
