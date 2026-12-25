#pragma once

#include <creation/agent/VirtualEngineer.h>
#include <creation/assistant/AssistantSessionHub.h>

namespace creation::agent
{
// The app's own BYOK Virtual Engineer as one more assistant session in the universal conversation hub: same identity,
// history, queue and status as any externally connected assistant, no preferential path. A message the user sends to
// it is handed to the engineer (push-capable, so it is delivered at once); the engineer's answer comes back as an
// assistant message, and its busy state shows as the session's progress.
class ByokSessionBridge
{
public:
    ByokSessionBridge(VirtualEngineer& engineer, creation::assistant::AssistantSessionHub& hub, const juce::String& displayName);
    ~ByokSessionBridge();
    const juce::String& sessionId() const noexcept { return id; }

private:
    VirtualEngineer& engineer;
    creation::assistant::AssistantSessionHub& hub;
    juce::String id;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};
} // namespace creation::agent
