#include <creation/assistant/AssistantConversationHost.h>
#include <creation/assistant/AssistantSessionApi.h>

#include <iostream>

using namespace creation::assistant;
namespace
{
int failures = 0;
void check(const char* what, bool good)
{
    std::cout << (good ? "ok   " : "FAIL ") << what << "\n";
    if (! good)
        ++failures;
}
void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(50); }
juce::String S(const juce::var& v, const char* key) { return v.getProperty(key, {}).toString(); }
const juce::String app = "Bearer APPTOKEN";
ApiResponse call(AssistantSessionHub& hub, const juce::String& method, const juce::String& path, const juce::String& body = {},
                 const juce::String& auth = app, const juce::String& query = {})
{
    return handleAssistantApi(hub, method, path, query, body, auth, auth == app);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    AssistantSessionHub hub;
    juce::var saved;
    hub.setStore({ [&] { return saved; }, [&](const juce::var& v) { saved = v; } });

    // Registration over the contract: a remote (queued) assistant and a local one; each gets its own token.
    auto r1 = call(hub, "POST", "/v1/assistant/sessions", R"({"displayName":"Claude","kind":"remote-gateway","resumeKey":"claude-1","authContext":{"scopes":["read","edit"]}})");
    auto r2 = call(hub, "POST", "/v1/assistant/sessions", R"({"displayName":"Codex","kind":"local-mcp","resumeKey":"codex-1"})");
    check("register 201", r1.status == 201 && r2.status == 201);
    const auto id1 = S(r1.body, "sessionId"), tok1 = "Bearer " + S(r1.body, "sessionToken");
    const auto id2 = S(r2.body, "sessionId"), tok2 = "Bearer " + S(r2.body, "sessionToken");
    check("registration needs the app bearer", call(hub, "POST", "/v1/assistant/sessions", R"({"displayName":"x"})", "Bearer nope").status == 401);

    // Isolation: a session token reaches only its own session; the app bearer does not read conversations.
    check("cross-session denied", call(hub, "GET", "/v1/assistant/sessions/" + id1, {}, tok2).status == 401);
    check("app bearer cannot read a conversation", call(hub, "GET", "/v1/assistant/sessions/" + id1, {}, app).status == 401);
    check("own session readable", call(hub, "GET", "/v1/assistant/sessions/" + id1, {}, tok1).status == 200);

    // Independent messaging; the user's message to a non-push assistant is queued (pending), not delivered.
    check("assistant -> user", call(hub, "POST", "/v1/assistant/sessions/" + id1 + "/messages", R"({"text":"hello from claude"})", tok1).status == 201);
    check("assistant 2 -> user", call(hub, "POST", "/v1/assistant/sessions/" + id2 + "/messages", R"({"text":"hello from codex"})", tok2).status == 201);
    const auto m = hub.postFromUser(id1, "please open the model");
    check("user message pending for non-push assistant", m.delivery == Delivery::pending);
    Session s;
    hub.find(id1, s);
    check("pending counted", s.pendingCount() == 1);
    hub.find(id2, s);
    check("other session unaffected", s.pendingCount() == 0);
    auto got = call(hub, "GET", "/v1/assistant/sessions/" + id1 + "/messages", {}, tok1, "pending=1");
    check("retrieval returns the queued message", got.body.getProperty("messages", {}).size() == 1);
    hub.find(id1, s);
    check("retrieval marks delivered", s.pendingCount() == 0);
    check("second retrieval empty", call(hub, "GET", "/v1/assistant/sessions/" + id1 + "/messages", {}, tok1, "pending=1").body.getProperty("messages", {}).size() == 0);

    // Push-capable (BYOK-style) assistant: delivered at once through the responder, same interface.
    RegisterRequest byok;
    byok.displayName = "BYOK GPT";
    byok.kind = ConnectionKind::byok;
    byok.capabilities.canReceivePush = true;
    juce::String t3;
    const auto id3 = hub.registerSession(byok, t3);
    juce::String heard;
    hub.setResponder(id3, [&](const Message& msg) { heard = msg.text; hub.postFromAssistant(id3, "echo: " + msg.text); });
    const auto pm = hub.postFromUser(id3, "ping");
    check("push delivered immediately", pm.delivery == Delivery::delivered && heard == "ping");

    // Progress and results.
    check("progress", call(hub, "POST", "/v1/assistant/sessions/" + id1 + "/progress", R"({"operation":"render","fraction":0.5,"text":"frame 10"})", tok1).status == 200);
    hub.find(id1, s);
    check("busy while operating", s.state == SessionState::busy && s.progress.operation == "render");
    check("result clears progress", call(hub, "POST", "/v1/assistant/sessions/" + id1 + "/result", R"({"operation":"render","ok":false,"text":"disk full"})", tok1).status == 201);
    hub.find(id1, s);
    check("error recorded", s.messages.back().kind == MessageKind::error && s.progress.operation.isEmpty());

    // Disconnect keeps history; reconnect with the same resumeKey resumes it.
    const auto before = s.messages.size();
    call(hub, "DELETE", "/v1/assistant/sessions/" + id1, {}, tok1);
    hub.find(id1, s);
    check("disconnect keeps history", s.state == SessionState::disconnected && s.messages.size() > before - 1);
    check("old token dead", call(hub, "GET", "/v1/assistant/sessions/" + id1, {}, tok1).status == 401);
    auto again = call(hub, "POST", "/v1/assistant/sessions", R"({"displayName":"Claude","kind":"remote-gateway","resumeKey":"claude-1"})");
    check("reconnect resumes same session", S(again.body, "sessionId") == id1 && (bool) again.body.getProperty("resumed", false));

    // Persistence round trip: history survives a restart.
    AssistantSessionHub restored;
    restored.setStore({ [&] { return saved; }, [&](const juce::var&) {} });
    Session rs;
    check("history restored as disconnected", restored.find(id1, rs) && rs.state == SessionState::disconnected && rs.messages.size() >= 3);

    // Adaptive layout.
    AssistantConversationHost host(hub);
    host.setSize(1200, 500);
    pump();
    check("landscape side by side", host.currentOrientation() == AssistantConversationHost::Orientation::sideBySide);
    auto* p1 = host.panelFor(id1);
    auto* p2 = host.panelFor(id2);
    auto* p3 = host.panelFor(id3);
    check("one panel per assistant (local, remote, BYOK)", p1 && p2 && p3 && host.visiblePanelCount() == 3);
    check("side by side bounds", p1->getX() < p2->getX() && p1->getY() == p2->getY() && p1->getHeight() == p2->getHeight());
    host.setSize(500, 1200);
    check("portrait stacked", host.currentOrientation() == AssistantConversationHost::Orientation::stacked && p1->getY() < p2->getY() && p1->getWidth() == p2->getWidth());
    hub.dismissSession(id2, true);
    hub.dismissSession(id3, true);
    pump();
    check("single assistant uses the whole area", host.visiblePanelCount() == 1 && p1->getWidth() == host.getWidth());
    host.focusSession(id2);
    pump();
    check("closed panel reopened with history", host.visiblePanelCount() == 2 && p2->transcriptText().contains("hello from codex"));
    check("transcript shows queued marker for pending", [&] {
        hub.postFromUser(id2, "later");
        pump();
        return p2->transcriptText().contains("queued");
    }());

    std::cout << (failures == 0 ? "ALL OK\n" : "FAILURES\n");
    return failures == 0 ? 0 : 1;
}
