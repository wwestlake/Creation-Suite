#include <creation/assistant/AssistantSessionHub.h>

#include <algorithm>

namespace creation::assistant
{
namespace
{
const char* const kindTokens[] = { "local-developer-api", "local-mcp", "remote-gateway", "byok", "local-model", "external-agent" };
const char* const stateTokens[] = { "connecting", "connected", "busy", "disconnected" };
const char* const directionTokens[] = { "user", "assistant", "system" };
const char* const deliveryTokens[] = { "pending", "delivered" };
const char* const messageKindTokens[] = { "text", "progress", "result", "error" };
constexpr size_t kMaxMessages = 2000;

template <typename E, size_t N>
bool parseToken(const char* const (&tokens)[N], const juce::String& s, E& out)
{
    for (size_t i = 0; i < N; ++i)
        if (s == tokens[i])
        {
            out = static_cast<E>(i);
            return true;
        }
    return false;
}
} // namespace

juce::String toToken(ConnectionKind k) { return kindTokens[(int) k]; }
bool fromToken(const juce::String& s, ConnectionKind& k) { return parseToken(kindTokens, s, k); }
juce::String toToken(SessionState s) { return stateTokens[(int) s]; }
juce::String toToken(Direction d) { return directionTokens[(int) d]; }
juce::String toToken(Delivery d) { return deliveryTokens[(int) d]; }
juce::String toToken(MessageKind k) { return messageKindTokens[(int) k]; }

int Session::pendingCount() const
{
    int n = 0;
    for (const auto& m : messages)
        if (m.direction == Direction::fromUser && m.delivery == Delivery::pending)
            ++n;
    return n;
}

struct AssistantSessionHub::Impl
{
    mutable std::mutex mutex;
    std::vector<Session> sessions;
    std::map<juce::String, juce::String> tokens;
    std::map<juce::String, std::function<void(const Message&)>> responders;
    std::vector<Listener*> listeners;
    Store store;
    juce::int64 counter = 0;

    static juce::int64 now() { return juce::Time::currentTimeMillis(); }
    Session* get(const juce::String& id)
    {
        for (auto& s : sessions)
            if (s.id == id)
                return &s;
        return nullptr;
    }
    Message make(Direction d, MessageKind k, const juce::String& text, const juce::var& data)
    {
        Message m;
        m.id = "m" + juce::String(++counter) + "-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt());
        m.direction = d;
        m.kind = k;
        m.text = text;
        m.data = data;
        m.timeMs = now();
        m.delivery = Delivery::delivered;
        m.deliveredMs = m.timeMs;
        return m;
    }
    static void append(Session& s, const Message& m)
    {
        s.messages.push_back(m);
        if (s.messages.size() > kMaxMessages)
            s.messages.erase(s.messages.begin(), s.messages.begin() + (s.messages.size() - kMaxMessages));
        s.lastActivityMs = m.timeMs;
    }
};

AssistantSessionHub::AssistantSessionHub() : impl(std::make_unique<Impl>()) {}
AssistantSessionHub::~AssistantSessionHub() = default;

void AssistantSessionHub::addListener(Listener* l)
{
    std::lock_guard g(impl->mutex);
    impl->listeners.push_back(l);
}
void AssistantSessionHub::removeListener(Listener* l)
{
    std::lock_guard g(impl->mutex);
    impl->listeners.erase(std::remove(impl->listeners.begin(), impl->listeners.end(), l), impl->listeners.end());
}

juce::var AssistantSessionHub::toVar(const Message& m)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("id", m.id);
    o->setProperty("from", toToken(m.direction));
    o->setProperty("kind", toToken(m.kind));
    o->setProperty("delivery", toToken(m.delivery));
    o->setProperty("text", m.text);
    if (! m.data.isVoid())
        o->setProperty("data", m.data);
    o->setProperty("timeMs", m.timeMs);
    o->setProperty("deliveredMs", m.deliveredMs);
    return juce::var(o);
}

juce::var AssistantSessionHub::toVar(const Session& s, bool withMessages)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("id", s.id);
    o->setProperty("resumeKey", s.resumeKey);
    o->setProperty("displayName", s.displayName);
    o->setProperty("kind", toToken(s.kind));
    o->setProperty("state", toToken(s.state));
    o->setProperty("canReceivePush", s.capabilities.canReceivePush);
    o->setProperty("streams", s.capabilities.streams);
    o->setProperty("authContext", s.authContext);
    auto* p = new juce::DynamicObject();
    p->setProperty("operation", s.progress.operation);
    p->setProperty("fraction", s.progress.fraction);
    p->setProperty("text", s.progress.text);
    o->setProperty("progress", juce::var(p));
    o->setProperty("createdMs", s.createdMs);
    o->setProperty("lastActivityMs", s.lastActivityMs);
    o->setProperty("dismissed", s.dismissed);
    o->setProperty("pending", s.pendingCount());
    o->setProperty("messageCount", (int) s.messages.size());
    if (withMessages)
    {
        juce::Array<juce::var> list;
        for (const auto& m : s.messages)
            list.add(toVar(m));
        o->setProperty("messages", juce::var(list));
    }
    return juce::var(o);
}

static bool messageFromVar(const juce::var& v, Message& m)
{
    if (! v.isObject())
        return false;
    m.id = v.getProperty("id", {}).toString();
    m.text = v.getProperty("text", {}).toString();
    m.data = v.getProperty("data", {});
    m.timeMs = (juce::int64) v.getProperty("timeMs", 0);
    m.deliveredMs = (juce::int64) v.getProperty("deliveredMs", 0);
    const auto from = v.getProperty("from", "system").toString();
    m.direction = from == "user" ? Direction::fromUser : from == "assistant" ? Direction::fromAssistant : Direction::system;
    parseToken(messageKindTokens, v.getProperty("kind", "text").toString(), m.kind);
    parseToken(deliveryTokens, v.getProperty("delivery", "delivered").toString(), m.delivery);
    return m.id.isNotEmpty();
}

void AssistantSessionHub::setStore(Store store)
{
    std::function<juce::var()> load = store.load;
    {
        std::lock_guard g(impl->mutex);
        impl->store = std::move(store);
    }
    if (! load)
        return;
    const auto root = load();
    const auto* list = root.getProperty("sessions", {}).getArray();
    if (list == nullptr)
        return;
    {
        std::lock_guard g(impl->mutex);
        for (const auto& v : *list)
        {
            Session s;
            s.id = v.getProperty("id", {}).toString();
            if (s.id.isEmpty() || impl->get(s.id) != nullptr)
                continue;
            s.resumeKey = v.getProperty("resumeKey", {}).toString();
            s.displayName = v.getProperty("displayName", {}).toString();
            fromToken(v.getProperty("kind", {}).toString(), s.kind);
            s.state = SessionState::disconnected;
            s.capabilities.canReceivePush = (bool) v.getProperty("canReceivePush", false);
            s.capabilities.streams = (bool) v.getProperty("streams", false);
            s.authContext = v.getProperty("authContext", {});
            s.createdMs = (juce::int64) v.getProperty("createdMs", 0);
            s.lastActivityMs = (juce::int64) v.getProperty("lastActivityMs", 0);
            s.dismissed = (bool) v.getProperty("dismissed", false);
            if (const auto* msgs = v.getProperty("messages", {}).getArray())
                for (const auto& mv : *msgs)
                {
                    Message m;
                    if (messageFromVar(mv, m))
                    {
                        s.messages.push_back(m);
                        if (m.id.startsWith("m"))
                            impl->counter = std::max(impl->counter, (juce::int64) m.id.substring(1).getLargeIntValue());
                    }
                }
            impl->sessions.push_back(std::move(s));
        }
    }
}

namespace
{
} // namespace

// (helpers below take a snapshot under lock, then call out)
#define CA_AFTER_CHANGE(sessionId)                                                                                   \
    do                                                                                                               \
    {                                                                                                                \
        std::vector<Listener*> ls;                                                                                   \
        std::function<void(const juce::var&)> save;                                                                  \
        juce::var snapshot;                                                                                          \
        {                                                                                                            \
            std::lock_guard g(impl->mutex);                                                                          \
            ls = impl->listeners;                                                                                    \
            save = impl->store.save;                                                                                 \
            if (save)                                                                                                \
            {                                                                                                        \
                juce::Array<juce::var> list;                                                                         \
                for (const auto& s : impl->sessions)                                                                 \
                    list.add(toVar(s, true));                                                                        \
                auto* root = new juce::DynamicObject();                                                              \
                root->setProperty("schema", "djehuti-assistant-sessions");                                           \
                root->setProperty("version", 1);                                                                     \
                root->setProperty("sessions", juce::var(list));                                                      \
                snapshot = juce::var(root);                                                                          \
            }                                                                                                        \
        }                                                                                                            \
        if (save)                                                                                                    \
            save(snapshot);                                                                                          \
        for (auto* l : ls)                                                                                           \
            l->sessionsChanged(sessionId);                                                                           \
    } while (false)

juce::String AssistantSessionHub::registerSession(const RegisterRequest& request, juce::String& sessionToken, bool* resumed)
{
    juce::String id;
    sessionToken = juce::Uuid().toString() + juce::Uuid().toString();
    {
        std::lock_guard g(impl->mutex);
        Session* s = nullptr;
        if (request.resumeKey.isNotEmpty())
            for (auto& existing : impl->sessions)
                if (existing.resumeKey == request.resumeKey && existing.kind == request.kind)
                {
                    s = &existing;
                    break;
                }
        if (resumed != nullptr)
            *resumed = s != nullptr;
        if (s == nullptr)
        {
            impl->sessions.emplace_back();
            s = &impl->sessions.back();
            s->id = "s-" + juce::Uuid().toString().substring(0, 8);
            s->createdMs = Impl::now();
        }
        s->resumeKey = request.resumeKey;
        s->displayName = request.displayName.isEmpty() ? "Assistant" : request.displayName;
        s->kind = request.kind;
        s->capabilities = request.capabilities;
        s->authContext = request.authContext;
        s->state = SessionState::connected;
        s->dismissed = false;
        s->progress = {};
        s->lastActivityMs = Impl::now();
        impl->tokens[s->id] = sessionToken;
        id = s->id;
        Impl::append(*s, impl->make(Direction::system, MessageKind::text, "Connected.", {}));
    }
    CA_AFTER_CHANGE(id);
    return id;
}

bool AssistantSessionHub::authenticate(const juce::String& sessionId, const juce::String& token) const
{
    std::lock_guard g(impl->mutex);
    const auto it = impl->tokens.find(sessionId);
    return it != impl->tokens.end() && token.isNotEmpty() && it->second == token;
}

void AssistantSessionHub::endSession(const juce::String& id)
{
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr || s->state == SessionState::disconnected)
            return;
        s->state = SessionState::disconnected;
        s->progress = {};
        impl->tokens.erase(id);
        impl->responders.erase(id);
        Impl::append(*s, impl->make(Direction::system, MessageKind::text, "Disconnected.", {}));
    }
    CA_AFTER_CHANGE(id);
}

void AssistantSessionHub::dismissSession(const juce::String& id, bool dismissed)
{
    {
        std::lock_guard g(impl->mutex);
        if (auto* s = impl->get(id))
            s->dismissed = dismissed;
        else
            return;
    }
    CA_AFTER_CHANGE(id);
}

void AssistantSessionHub::forgetSession(const juce::String& id)
{
    {
        std::lock_guard g(impl->mutex);
        impl->sessions.erase(std::remove_if(impl->sessions.begin(), impl->sessions.end(), [&](const Session& s) { return s.id == id; }),
                             impl->sessions.end());
        impl->tokens.erase(id);
        impl->responders.erase(id);
    }
    CA_AFTER_CHANGE(id);
}

void AssistantSessionHub::touch(const juce::String& id)
{
    bool changed = false;
    {
        std::lock_guard g(impl->mutex);
        if (auto* s = impl->get(id))
        {
            s->lastActivityMs = Impl::now();
            if (s->state == SessionState::disconnected || s->state == SessionState::connecting)
            {
                s->state = SessionState::connected;
                changed = true;
            }
        }
    }
    if (changed)
        CA_AFTER_CHANGE(id);
}

void AssistantSessionHub::setResponder(const juce::String& id, std::function<void(const Message&)> fn)
{
    std::lock_guard g(impl->mutex);
    if (fn)
        impl->responders[id] = std::move(fn);
    else
        impl->responders.erase(id);
}

Message AssistantSessionHub::postFromUser(const juce::String& id, const juce::String& text)
{
    Message m;
    std::function<void(const Message&)> responder;
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr)
            return m;
        m = impl->make(Direction::fromUser, MessageKind::text, text, {});
        const auto it = impl->responders.find(id);
        if (it != impl->responders.end() && s->state != SessionState::disconnected)
            responder = it->second; // pushed at once: delivered
        else
        {
            m.delivery = Delivery::pending; // queued until the assistant's next interaction
            m.deliveredMs = 0;
        }
        Impl::append(*s, m);
    }
    CA_AFTER_CHANGE(id);
    if (responder)
        responder(m);
    return m;
}

Message AssistantSessionHub::postFromAssistant(const juce::String& id, const juce::String& text, MessageKind kind, const juce::var& data)
{
    Message m;
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr)
            return m;
        m = impl->make(Direction::fromAssistant, kind, text, data);
        Impl::append(*s, m);
        if (s->state == SessionState::disconnected || s->state == SessionState::connecting)
            s->state = SessionState::connected;
    }
    CA_AFTER_CHANGE(id);
    return m;
}

Message AssistantSessionHub::postSystem(const juce::String& id, const juce::String& text)
{
    Message m;
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr)
            return m;
        m = impl->make(Direction::system, MessageKind::text, text, {});
        Impl::append(*s, m);
    }
    CA_AFTER_CHANGE(id);
    return m;
}

void AssistantSessionHub::setProgress(const juce::String& id, const Progress& p)
{
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr)
            return;
        s->progress = p;
        if (s->state != SessionState::disconnected)
            s->state = p.operation.isEmpty() ? SessionState::connected : SessionState::busy;
        s->lastActivityMs = Impl::now();
    }
    CA_AFTER_CHANGE(id);
}

std::vector<Message> AssistantSessionHub::fetchPending(const juce::String& id, bool markDelivered)
{
    std::vector<Message> out;
    {
        std::lock_guard g(impl->mutex);
        auto* s = impl->get(id);
        if (s == nullptr)
            return out;
        for (auto& m : s->messages)
            if (m.direction == Direction::fromUser && m.delivery == Delivery::pending)
            {
                if (markDelivered)
                {
                    m.delivery = Delivery::delivered;
                    m.deliveredMs = Impl::now();
                }
                out.push_back(m);
            }
        s->lastActivityMs = Impl::now();
        if (s->state == SessionState::disconnected || s->state == SessionState::connecting)
            s->state = SessionState::connected;
    }
    if (markDelivered && ! out.empty())
        CA_AFTER_CHANGE(id);
    return out;
}

std::vector<Message> AssistantSessionHub::messagesAfter(const juce::String& id, const juce::String& afterId) const
{
    std::vector<Message> out;
    std::lock_guard g(impl->mutex);
    for (const auto& s : impl->sessions)
        if (s.id == id)
        {
            bool seen = afterId.isEmpty();
            for (const auto& m : s.messages)
            {
                if (seen)
                    out.push_back(m);
                else if (m.id == afterId)
                    seen = true;
            }
        }
    return out;
}

std::vector<Session> AssistantSessionHub::sessions(bool includeDismissed) const
{
    std::lock_guard g(impl->mutex);
    std::vector<Session> out;
    for (const auto& s : impl->sessions)
        if (includeDismissed || ! s.dismissed)
            out.push_back(s);
    return out;
}

bool AssistantSessionHub::find(const juce::String& id, Session& out) const
{
    std::lock_guard g(impl->mutex);
    for (const auto& s : impl->sessions)
        if (s.id == id)
        {
            out = s;
            return true;
        }
    return false;
}
} // namespace creation::assistant
