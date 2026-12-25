#include <creation/assistant/AssistantConversationHost.h>

#include <algorithm>

namespace creation::assistant
{
namespace
{
juce::Colour stateColour(SessionState s)
{
    switch (s)
    {
        case SessionState::connected: return juce::Colour(0xff4caf50);
        case SessionState::busy: return juce::Colour(0xffffb300);
        case SessionState::connecting: return juce::Colour(0xff64b5f6);
        default: return juce::Colour(0xff757575);
    }
}
juce::String kindLabel(ConnectionKind k)
{
    switch (k)
    {
        case ConnectionKind::localDeveloperApi: return "Local API";
        case ConnectionKind::localMcp: return "Local MCP";
        case ConnectionKind::remoteGateway: return "Remote";
        case ConnectionKind::byok: return "BYOK";
        case ConnectionKind::localModel: return "Local model";
        default: return "Agent";
    }
}
} // namespace

AssistantConversationPanel::AssistantConversationPanel(AssistantSessionHub& h, const juce::String& id) : hub(h), sessionId(id)
{
    title.setColour(juce::Label::textColourId, juce::Colours::white);
    title.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    addAndMakeVisible(title);
    collapseButton.onClick = [this] { if (onCollapseToggled) onCollapseToggled(sessionId); };
    collapseButton.setTooltip("Collapse or expand this conversation");
    closeButton.onClick = [this] { if (onClosed) onClosed(sessionId); };
    closeButton.setTooltip("Close this panel (the conversation is kept)");
    addAndMakeVisible(collapseButton);
    addAndMakeVisible(closeButton);
    transcript.setMultiLine(true, true);
    transcript.setReadOnly(true);
    transcript.setScrollbarsShown(true);
    transcript.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff17181a));
    transcript.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff2f3033));
    addAndMakeVisible(transcript);
    input.setMultiLine(true, true);
    input.setReturnKeyStartsNewLine(false); // Enter sends, Shift+Enter is a new line
    input.setTextToShowWhenEmpty("Message this assistant...", juce::Colours::grey);
    input.onReturnKey = [this] { send(); };
    addAndMakeVisible(input);
    sendButton.onClick = [this] { send(); };
    addAndMakeVisible(sendButton);
    refresh();
}

AssistantConversationPanel::~AssistantConversationPanel() = default;

void AssistantConversationPanel::setAccessory(std::unique_ptr<juce::Component> a, int height)
{
    accessory = std::move(a);
    accessoryHeight = height;
    if (accessory != nullptr)
        addAndMakeVisible(*accessory);
    resized();
}

void AssistantConversationPanel::send()
{
    const auto text = input.getText().trim();
    if (text.isEmpty())
        return;
    input.clear();
    hub.postFromUser(sessionId, text);
}

void AssistantConversationPanel::refresh()
{
    if (! hub.find(sessionId, snapshot))
        return;
    const auto last = snapshot.messages.empty() ? juce::String() : snapshot.messages.back().id;
    int pending = snapshot.pendingCount();
    const auto signature = last + "|" + juce::String((int) snapshot.messages.size()) + "|" + juce::String(pending) + "|"
                         + toToken(snapshot.state) + "|" + snapshot.displayName;
    title.setText(snapshot.displayName, juce::dontSendNotification);
    const bool disconnected = snapshot.state == SessionState::disconnected;
    input.setEnabled(true);
    sendButton.setButtonText(disconnected || (! snapshot.capabilities.canReceivePush && snapshot.state != SessionState::busy) ? "Queue" : "Send");
    sendButton.setTooltip(snapshot.capabilities.canReceivePush && ! disconnected ? "Delivered to the assistant now"
                                                                                 : "Held and delivered when the assistant next connects or asks");
    if (signature != lastSignature)
    {
        lastSignature = signature;
        transcript.clear();
        for (const auto& m : snapshot.messages)
        {
            juce::Colour colour = m.direction == Direction::fromUser ? juce::Colour(0xff90caf9)
                                : m.direction == Direction::system   ? juce::Colour(0xff8a8a8a)
                                : m.kind == MessageKind::error       ? juce::Colour(0xffef5350)
                                                                     : juce::Colour(0xffe0e0e0);
            if (m.direction == Direction::fromUser && m.delivery == Delivery::pending)
                colour = colour.withAlpha(0.55f);
            transcript.setColour(juce::TextEditor::textColourId, colour);
            transcript.setCaretPosition(transcript.getTotalNumChars());
            juce::String who = m.direction == Direction::fromUser ? "You" : m.direction == Direction::system ? "" : snapshot.displayName;
            juce::String line = (who.isEmpty() ? juce::String() : who + ": ") + m.text;
            if (m.direction == Direction::fromUser && m.delivery == Delivery::pending)
                line += "   [queued - not yet delivered]";
            transcript.insertTextAtCaret(line + "\n");
        }
        transcript.moveCaretToEnd();
    }
    repaint();
}

void AssistantConversationPanel::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff1e1f22));
    auto header = getLocalBounds().removeFromTop(collapsed ? getHeight() : 30);
    g.setColour(juce::Colour(0xff2a2b2e));
    g.fillRect(getLocalBounds().removeFromTop(30));
    g.setColour(stateColour(snapshot.state));
    g.fillEllipse(8.0f, 10.0f, 10.0f, 10.0f);
    g.setColour(juce::Colours::lightgrey);
    g.setFont(11.0f);
    auto info = kindLabel(snapshot.kind) + (snapshot.state == SessionState::disconnected ? "  (disconnected)" : "");
    const int pending = snapshot.pendingCount();
    if (pending > 0)
        info += "  " + juce::String(pending) + " queued";
    g.drawText(info, getWidth() - 220, 0, 130, 30, juce::Justification::centredRight, true);
    if (! collapsed && snapshot.progress.operation.isNotEmpty())
    {
        auto bar = getLocalBounds().withTop(30 + accessoryHeight).removeFromTop(18).reduced(6, 2);
        g.setColour(juce::Colour(0xff2f3033));
        g.fillRect(bar);
        g.setColour(juce::Colour(0xffffb300));
        const float f = snapshot.progress.fraction;
        g.fillRect(f >= 0.0f ? bar.withWidth((int) (bar.getWidth() * f)) : bar.withWidth(bar.getWidth() / 5).translated((int) ((juce::Time::getMillisecondCounter() / 8) % (bar.getWidth() * 4 / 5)), 0));
        g.setColour(juce::Colours::white);
        g.drawText(snapshot.progress.operation + (snapshot.progress.text.isEmpty() ? "" : ": " + snapshot.progress.text), bar, juce::Justification::centredLeft, true);
    }
    juce::ignoreUnused(header);
}

void AssistantConversationPanel::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(30);
    closeButton.setBounds(header.removeFromRight(26).reduced(2));
    collapseButton.setBounds(header.removeFromRight(26).reduced(2));
    header.removeFromRight(130);
    title.setBounds(header.withTrimmedLeft(22));
    const bool show = ! collapsed;
    for (auto* c : { (juce::Component*) &transcript, (juce::Component*) &input, (juce::Component*) &sendButton })
        c->setVisible(show);
    if (accessory != nullptr)
        accessory->setVisible(show);
    if (! show)
        return;
    if (accessory != nullptr)
        accessory->setBounds(area.removeFromTop(accessoryHeight));
    if (snapshot.progress.operation.isNotEmpty())
        area.removeFromTop(18);
    auto bottom = area.removeFromBottom(juce::jlimit(36, 90, area.getHeight() / 4)).reduced(4);
    sendButton.setBounds(bottom.removeFromRight(60));
    bottom.removeFromRight(4);
    input.setBounds(bottom);
    transcript.setBounds(area.reduced(4, 2));
}

AssistantConversationHost::AssistantConversationHost(AssistantSessionHub& h) : hub(h)
{
    hub.addListener(this);
    handleAsyncUpdate();
}

AssistantConversationHost::~AssistantConversationHost()
{
    cancelPendingUpdate();
    hub.removeListener(this);
}

int AssistantConversationHost::visiblePanelCount() const
{
    int n = 0;
    for (const auto& s : slots)
        if (s->panel != nullptr && s->panel->isVisible())
            ++n;
    return n;
}

AssistantConversationPanel* AssistantConversationHost::panelFor(const juce::String& id) const
{
    for (const auto& s : slots)
        if (s->id == id)
            return s->panel.get();
    return nullptr;
}

void AssistantConversationHost::focusSession(const juce::String& id)
{
    closed[id] = false;
    hub.dismissSession(id, false);
    if (auto* p = panelFor(id))
        p->collapsed = false;
    handleAsyncUpdate();
}

void AssistantConversationHost::handleAsyncUpdate()
{
    const auto all = hub.sessions(true);
    for (const auto& s : all)
    {
        Slot* slot = nullptr;
        for (auto& existing : slots)
            if (existing->id == s.id)
                slot = existing.get();
        if (slot == nullptr)
        {
            slots.push_back(std::make_unique<Slot>());
            slot = slots.back().get();
            slot->id = s.id;
            slot->panel = std::make_unique<AssistantConversationPanel>(hub, s.id);
            slot->panel->onCollapseToggled = [this](const juce::String& id) {
                if (auto* p = panelFor(id)) { p->collapsed = ! p->collapsed; resized(); p->resized(); p->repaint(); }
            };
            slot->panel->onClosed = [this](const juce::String& id) { hub.dismissSession(id, true); };
            addChildComponent(*slot->panel);
            if (onPanelCreated)
                onPanelCreated(*slot->panel, s);
        }
        slot->panel->setVisible(! s.dismissed);
        slot->panel->refresh();
    }
    // Sessions forgotten in the hub lose their panels.
    slots.erase(std::remove_if(slots.begin(), slots.end(), [&](const std::unique_ptr<Slot>& slot) {
                    for (const auto& s : all)
                        if (s.id == slot->id)
                            return false;
                    return true;
                }),
                slots.end());
    resized();
    repaint();
}

void AssistantConversationHost::resized()
{
    layoutPanels();
}

void AssistantConversationHost::layoutPanels()
{
    orientation = getWidth() >= getHeight() ? Orientation::sideBySide : Orientation::stacked;
    auto area = getLocalBounds();
    const int total = (int) slots.size();
    // The navigation strip only when there is more than one assistant to move between.
    for (auto& s : slots)
        s->chip = {};
    if (total > 1)
    {
        auto strip = area.removeFromTop(chipBarHeight);
        int x = strip.getX() + 4;
        for (auto& s : slots)
        {
            Session info;
            hub.find(s->id, info);
            const int w = juce::jlimit(70, 190, info.displayName.length() * 8 + 40);
            s->chip = juce::Rectangle<int>(x, strip.getY() + 2, w, chipBarHeight - 4);
            x += w + 4;
        }
    }
    std::vector<Slot*> shown;
    for (auto& s : slots)
        if (s->panel != nullptr && s->panel->isVisible())
            shown.push_back(s.get());
    dividers.clear();
    if (shown.empty())
        return;
    const bool horizontal = orientation == Orientation::sideBySide;
    const int length = horizontal ? area.getWidth() : area.getHeight();
    int fixed = 0;
    double weightSum = 0;
    for (auto* s : shown)
    {
        if (s->panel->collapsed)
            fixed += collapsedSize;
        else
            weightSum += s->weight;
    }
    fixed += dividerSize * ((int) shown.size() - 1);
    const double flexible = juce::jmax(0, length - fixed);
    int pos = horizontal ? area.getX() : area.getY();
    for (size_t i = 0; i < shown.size(); ++i)
    {
        auto* s = shown[i];
        const int size = s->panel->collapsed ? collapsedSize : (weightSum > 0 ? (int) (flexible * s->weight / weightSum) : 0);
        s->bounds = horizontal ? juce::Rectangle<int>(pos, area.getY(), size, area.getHeight())
                               : juce::Rectangle<int>(area.getX(), pos, area.getWidth(), size);
        s->panel->setBounds(s->bounds);
        pos += size;
        if (i + 1 < shown.size())
        {
            dividers.add(horizontal ? juce::Rectangle<int>(pos, area.getY(), dividerSize, area.getHeight())
                                    : juce::Rectangle<int>(area.getX(), pos, area.getWidth(), dividerSize));
            pos += dividerSize;
        }
    }
}

void AssistantConversationHost::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff141516));
    if (slots.empty())
    {
        g.setColour(juce::Colours::grey);
        g.drawText("No AI assistants are connected.", getLocalBounds(), juce::Justification::centred);
        return;
    }
    for (auto& s : slots)
        if (! s->chip.isEmpty())
        {
            Session info;
            hub.find(s->id, info);
            g.setColour(juce::Colour(0xff2a2b2e));
            g.fillRoundedRectangle(s->chip.toFloat(), 4.0f);
            g.setColour(stateColour(info.state));
            g.fillEllipse((float) s->chip.getX() + 6, (float) s->chip.getCentreY() - 4, 8.0f, 8.0f);
            g.setColour(s->panel->isVisible() ? juce::Colours::white : juce::Colours::grey);
            g.setFont(12.0f);
            auto label = info.displayName + (info.pendingCount() > 0 ? " (" + juce::String(info.pendingCount()) + ")" : "");
            g.drawText(label, s->chip.withTrimmedLeft(20), juce::Justification::centredLeft, true);
        }
    g.setColour(juce::Colour(0xff3a3b3f));
    for (const auto& d : dividers)
        g.fillRect(d);
}

void AssistantConversationHost::mouseDown(const juce::MouseEvent& e)
{
    draggingDivider = -1;
    for (int i = 0; i < dividers.size(); ++i)
        if (dividers[i].expanded(2).contains(e.getPosition()))
            draggingDivider = i;
    if (draggingDivider >= 0)
        return;
    for (auto& s : slots)
        if (s->chip.contains(e.getPosition()))
            return focusSession(s->id); // the chip: show/expand this conversation (reopens a closed one)
}

void AssistantConversationHost::mouseDrag(const juce::MouseEvent& e)
{
    if (draggingDivider < 0)
        return;
    std::vector<Slot*> flex;
    for (auto& s : slots)
        if (s->panel != nullptr && s->panel->isVisible() && ! s->panel->collapsed)
            flex.push_back(s.get());
    // Divider i sits between the i-th and (i+1)-th visible panels; resize the nearest flexible panels around it.
    std::vector<Slot*> shown;
    for (auto& s : slots)
        if (s->panel != nullptr && s->panel->isVisible())
            shown.push_back(s.get());
    if (draggingDivider + 1 >= (int) shown.size())
        return;
    auto* a = shown[(size_t) draggingDivider];
    auto* b = shown[(size_t) draggingDivider + 1];
    if (a->panel->collapsed || b->panel->collapsed)
        return;
    const bool horizontal = orientation == Orientation::sideBySide;
    const int start = horizontal ? a->bounds.getX() : a->bounds.getY();
    const int end = horizontal ? b->bounds.getRight() : b->bounds.getBottom();
    const int pointer = horizontal ? e.getPosition().x : e.getPosition().y;
    const int minimum = 120;
    const int split = juce::jlimit(start + minimum, end - minimum, pointer);
    const double pair = a->weight + b->weight;
    a->weight = pair * (split - start) / double(end - start);
    b->weight = pair - a->weight;
    layoutPanels();
    repaint();
}
} // namespace creation::assistant
