#include <creation/assistant/AssistantSessionApi.h>

namespace creation::assistant
{
namespace
{
const juce::String prefix = "/v1/assistant/sessions";

ApiResponse fail(int status, const juce::String& message)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("error", message);
    return { status, juce::var(o) };
}

ApiResponse ok(const juce::var& body, int status = 200) { return { status, body }; }

juce::var parseBody(const juce::String& body)
{
    const auto v = juce::JSON::parse(body);
    return v.isObject() ? v : juce::var();
}

juce::String queryValue(const juce::String& query, const juce::String& key)
{
    for (const auto& part : juce::StringArray::fromTokens(query, "&", ""))
        if (part.upToFirstOccurrenceOf("=", false, false) == key)
            return juce::URL::removeEscapeChars(part.fromFirstOccurrenceOf("=", false, false));
    return {};
}
} // namespace

bool isAssistantApiPath(const juce::String& path) { return path.startsWith(prefix); }

ApiResponse handleAssistantApi(AssistantSessionHub& hub, const juce::String& method, const juce::String& path,
                               const juce::String& query, const juce::String& body, const juce::String& authorization,
                               bool appAuthorized)
{
    if (! isAssistantApiPath(path))
        return fail(404, "Unknown endpoint.");
    const auto rest = path.substring(prefix.length());
    const juce::String bearer = authorization.startsWith("Bearer ") ? authorization.substring(7) : juce::String();

    if (rest.isEmpty())
    {
        if (! appAuthorized)
            return fail(401, "The app's bearer token is required to register or list sessions.");
        if (method == "GET")
        {
            juce::Array<juce::var> list;
            for (const auto& s : hub.sessions())
                list.add(AssistantSessionHub::toVar(s, false));
            auto* o = new juce::DynamicObject();
            o->setProperty("sessions", juce::var(list));
            return ok(juce::var(o));
        }
        if (method != "POST")
            return fail(405, "Method not allowed.");
        const auto in = parseBody(body);
        if (! in.isObject())
            return fail(400, "The body is JSON with a \"displayName\" and a \"kind\".");
        RegisterRequest r;
        r.displayName = in.getProperty("displayName", {}).toString().trim().substring(0, 80);
        if (r.displayName.isEmpty())
            return fail(400, "\"displayName\" is required.");
        if (! fromToken(in.getProperty("kind", "external-agent").toString(), r.kind))
            return fail(400, "Unknown \"kind\" (local-developer-api, local-mcp, remote-gateway, byok, local-model, external-agent).");
        r.resumeKey = in.getProperty("resumeKey", {}).toString().substring(0, 200);
        r.capabilities.canReceivePush = (bool) in.getProperty("canReceivePush", false);
        r.capabilities.streams = (bool) in.getProperty("streams", false);
        r.authContext = in.getProperty("authContext", {});
        juce::String token;
        bool resumed = false;
        const auto id = hub.registerSession(r, token, &resumed);
        auto* o = new juce::DynamicObject();
        o->setProperty("sessionId", id);
        o->setProperty("sessionToken", token);
        o->setProperty("resumed", resumed);
        return ok(juce::var(o), 201);
    }

    if (! rest.startsWith("/"))
        return fail(404, "Unknown endpoint.");
    const auto id = rest.substring(1).upToFirstOccurrenceOf("/", false, false);
    const auto sub = rest.substring(1 + id.length());
    // A session token reaches its own session only; the app's bearer does not read or write conversations here.
    if (! hub.authenticate(id, bearer))
        return fail(401, "A valid session token for this session is required.");
    hub.touch(id);

    if (sub.isEmpty())
    {
        if (method == "DELETE")
        {
            hub.endSession(id);
            return ok(juce::var(new juce::DynamicObject()));
        }
        Session s;
        if (method == "GET" && hub.find(id, s))
            return ok(AssistantSessionHub::toVar(s, true));
        return fail(405, "Method not allowed.");
    }
    if (sub == "/messages")
    {
        if (method == "POST")
        {
            const auto in = parseBody(body);
            const auto text = in.getProperty("text", {}).toString();
            if (text.isEmpty())
                return fail(400, "\"text\" is required.");
            auto kind = MessageKind::text;
            const auto k = in.getProperty("kind", "text").toString();
            if (k == "error")
                kind = MessageKind::error;
            const auto m = hub.postFromAssistant(id, text.substring(0, 100000), kind, in.getProperty("data", {}));
            return ok(AssistantSessionHub::toVar(m), 201);
        }
        if (method == "GET")
        {
            const auto messages = queryValue(query, "pending") == "1" ? hub.fetchPending(id, true) : hub.messagesAfter(id, queryValue(query, "after"));
            juce::Array<juce::var> list;
            for (const auto& m : messages)
                list.add(AssistantSessionHub::toVar(m));
            auto* o = new juce::DynamicObject();
            o->setProperty("messages", juce::var(list));
            return ok(juce::var(o));
        }
        return fail(405, "Method not allowed.");
    }
    if (sub == "/progress" && method == "POST")
    {
        const auto in = parseBody(body);
        Progress p;
        p.operation = in.getProperty("operation", {}).toString().substring(0, 200);
        p.fraction = in.hasProperty("fraction") ? juce::jlimit(-1.0, 1.0, (double) in.getProperty("fraction", -1.0)) : -1.0;
        p.text = in.getProperty("text", {}).toString().substring(0, 500);
        hub.setProgress(id, p);
        return ok(juce::var(new juce::DynamicObject()));
    }
    if (sub == "/result" && method == "POST")
    {
        const auto in = parseBody(body);
        const bool good = (bool) in.getProperty("ok", true);
        const auto op = in.getProperty("operation", {}).toString();
        auto text = in.getProperty("text", {}).toString();
        if (text.isEmpty())
            text = (good ? "Finished: " : "Failed: ") + op;
        hub.setProgress(id, {});
        const auto m = hub.postFromAssistant(id, text, good ? MessageKind::result : MessageKind::error, in.getProperty("data", {}));
        return ok(AssistantSessionHub::toVar(m), 201);
    }
    return fail(404, "Unknown endpoint.");
}
} // namespace creation::assistant
