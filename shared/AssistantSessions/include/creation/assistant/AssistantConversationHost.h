#pragma once

#include <creation/assistant/AssistantSessionHub.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>

namespace creation::assistant
{
// One assistant's conversation: header (identity, connection kind, status, queued count, collapse, close), transcript,
// the operation progress, and a message box. Queued (not yet delivered) messages to the assistant are drawn dimmed and
// marked "queued". Any connection kind looks and works the same.
class AssistantConversationPanel final : public juce::Component
{
public:
    AssistantConversationPanel(AssistantSessionHub& hub, const juce::String& sessionId);
    ~AssistantConversationPanel() override;

    const juce::String& getSessionId() const noexcept { return sessionId; }
    void refresh(); // message thread: re-reads the session from the hub
    // Optional host-specific controls under the header (the BYOK account/model chooser, Stop, Undo).
    void setAccessory(std::unique_ptr<juce::Component> accessory, int height);

    std::function<void(const juce::String&)> onCollapseToggled; // session id
    std::function<void(const juce::String&)> onClosed;
    bool collapsed = false;

    void paint(juce::Graphics&) override;
    void resized() override;
    juce::String transcriptText() const { return transcript.getText(); }

private:
    void send();
    AssistantSessionHub& hub;
    juce::String sessionId;
    juce::Label title;
    juce::TextButton collapseButton { "-" }, closeButton { "x" }, sendButton { "Send" };
    juce::TextEditor transcript, input;
    std::unique_ptr<juce::Component> accessory;
    int accessoryHeight = 0;
    juce::String lastSignature;
    Session snapshot;
};

// Every assistant connected to the app, as panels in an orientation-aware, resizable split: side by side when the
// area is landscape, stacked when portrait, the whole area for a single assistant. A strip of chips navigates
// (focus, expand, reopen a closed panel) when more than one assistant is present. Panels are created when a session
// registers and kept (collapsed or closed) when it disconnects - history is not discarded.
class AssistantConversationHost final : public juce::Component, private AssistantSessionHub::Listener, private juce::AsyncUpdater
{
public:
    explicit AssistantConversationHost(AssistantSessionHub& hub);
    ~AssistantConversationHost() override;

    // Used for each new panel; lets a host attach its own accessory (the BYOK chooser) by session.
    std::function<void(AssistantConversationPanel&, const Session&)> onPanelCreated;

    enum class Orientation { sideBySide, stacked };
    Orientation currentOrientation() const noexcept { return orientation; }
    int visiblePanelCount() const;
    AssistantConversationPanel* panelFor(const juce::String& sessionId) const;
    void focusSession(const juce::String& sessionId);

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;

private:
    struct Slot
    {
        juce::String id;
        std::unique_ptr<AssistantConversationPanel> panel;
        double weight = 1.0;
        juce::Rectangle<int> bounds;
        juce::Rectangle<int> chip;
    };
    void sessionsChanged(const juce::String&) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;
    void layoutPanels();
    static constexpr int collapsedSize = 34, chipBarHeight = 26, dividerSize = 6;

    AssistantSessionHub& hub;
    std::vector<std::unique_ptr<Slot>> slots;
    Orientation orientation = Orientation::sideBySide;
    int draggingDivider = -1;
    juce::Array<juce::Rectangle<int>> dividers;
    std::map<juce::String, bool> closed; // sessions the user closed, shown as chips
};
} // namespace creation::assistant
