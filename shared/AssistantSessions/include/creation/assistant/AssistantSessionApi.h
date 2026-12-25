#pragma once

#include <creation/assistant/AssistantSessionHub.h>

namespace creation::assistant
{
struct ApiResponse
{
    int status = 404;
    juce::var body;
};

// The one session registration and messaging contract, as HTTP routes under /v1/assistant/. An app mounts it on its
// own loopback API next to whatever else it serves; the transport that carries an assistant to it (MCP gateway,
// local developer tools, an in-process BYOK client) does not matter.
//
//   POST   /v1/assistant/sessions                    (app bearer) {displayName, kind, resumeKey?, canReceivePush?, authContext?}
//                                                     -> {sessionId, sessionToken, resumed}
//   GET    /v1/assistant/sessions                    (app bearer) the sessions, no messages, no secrets
//   GET    /v1/assistant/sessions/{id}               (session token) own session with history
//   POST   /v1/assistant/sessions/{id}/messages      (session token) {text, kind?, data?}  assistant -> user
//   GET    /v1/assistant/sessions/{id}/messages      (session token) ?pending=1 returns and delivers queued user messages;
//                                                     ?after=<messageId> returns history after it
//   POST   /v1/assistant/sessions/{id}/progress      (session token) {operation, fraction?, text?}  (empty operation clears)
//   POST   /v1/assistant/sessions/{id}/result        (session token) {operation, ok, text?, data?}  result or error
//   DELETE /v1/assistant/sessions/{id}               (session token) disconnect; history stays
//
// A session token reaches its own session only. `appAuthorized` says the caller presented the app's bearer.
ApiResponse handleAssistantApi(AssistantSessionHub& hub, const juce::String& method, const juce::String& path,
                               const juce::String& query, const juce::String& body, const juce::String& authorization,
                               bool appAuthorized);

bool isAssistantApiPath(const juce::String& path);
} // namespace creation::assistant
