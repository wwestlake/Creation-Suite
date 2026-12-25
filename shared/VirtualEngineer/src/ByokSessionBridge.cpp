#include <creation/agent/ByokSessionBridge.h>

namespace creation::agent
{
namespace assistant = creation::assistant;

ByokSessionBridge::ByokSessionBridge(VirtualEngineer& e, assistant::AssistantSessionHub& h, const juce::String& displayName)
    : engineer(e), hub(h)
{
    assistant::RegisterRequest request;
    request.displayName = displayName;
    request.kind = assistant::ConnectionKind::byok;
    request.resumeKey = "byok:" + creation::assets::toStorageToken(engineer.getApp());
    request.capabilities.canReceivePush = true;
    auto* ctx = new juce::DynamicObject();
    ctx->setProperty("source", "the app's own suite AI account (BYOK)");
    request.authContext = juce::var(ctx);
    juce::String token;
    id = hub.registerSession(request, token);
    hub.setResponder(id, [this, alive = alive](const assistant::Message& message) {
        // The conversation component calls from the message thread; the engineer answers on it too.
        juce::MessageManager::callAsync([this, alive, text = message.text] {
            if (! *alive)
                return;
            const auto sessionId = id;
            hub.setProgress(sessionId, { "thinking", -1.0, {} });
            const bool sent = engineer.ask(text, [this, alive, sessionId](const AskResult& result) {
                if (! *alive)
                    return;
                hub.setProgress(sessionId, {});
                hub.postFromAssistant(sessionId, result.ok ? result.text : result.error,
                                      result.ok ? assistant::MessageKind::text : assistant::MessageKind::error);
            });
            if (! sent)
            {
                hub.setProgress(sessionId, {});
                hub.postFromAssistant(sessionId, "Still working on the last request - send again when it has answered.",
                                      assistant::MessageKind::error);
            }
        });
    });
}

ByokSessionBridge::~ByokSessionBridge()
{
    *alive = false;
    hub.setResponder(id, nullptr);
    hub.endSession(id);
}
} // namespace creation::agent
