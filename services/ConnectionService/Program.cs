// Djehuti Connection Service (MCP Gateway order, 2026-12-25).
// One small local process shared by every Djehuti application. It makes an OUTBOUND
// WSS connection to the LagDaemon gateway, publishes the capability manifests of the
// running applications, and executes verified calls against each app's own loopback
// API. No inbound port is opened to the network; no app credential leaves this machine.
//
//   DjehutiConnect connect      sign in to LagDaemon (browser, loopback + PKCE) and enrol this computer
//   DjehutiConnect run          run the service (default)
//   DjehutiConnect disconnect   forget this computer's enrolment (also revoke on the dashboard)
//   DjehutiConnect status
using System.Diagnostics;
using System.Net;
using System.Net.Http.Headers;
using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Djehuti.Connect;

static class Paths
{
    public static string Dir => Directory.CreateDirectory(Path.Combine(
        Environment.GetEnvironmentVariable("DJEHUTI_CONNECT_DIR") ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Djehuti-Suite"), "connect")).FullName;
    public static string Agent => Path.Combine(Dir, "agent.json");
    public static string Service => Path.Combine(Dir, "service.json");
    public static string Policy => Path.Combine(Dir, "policy.json");
    public static string AdapterDir => Directory.CreateDirectory(Path.Combine(Dir, "adapters")).FullName;
}

record AgentCfg(string Server, string AgentId, string UserId, string TokenProtected);

static class Secrets
{
    public static string Protect(string s) => Convert.ToBase64String(OperatingSystem.IsWindows()
        ? ProtectedData.Protect(Encoding.UTF8.GetBytes(s), null, DataProtectionScope.CurrentUser) : Encoding.UTF8.GetBytes(s));
    public static string Unprotect(string s) => Encoding.UTF8.GetString(OperatingSystem.IsWindows()
        ? ProtectedData.Unprotect(Convert.FromBase64String(s), null, DataProtectionScope.CurrentUser) : Convert.FromBase64String(s));
}

static class Cfg
{
    public static AgentCfg? Load() => File.Exists(Paths.Agent) ? JsonSerializer.Deserialize<AgentCfg>(File.ReadAllText(Paths.Agent)) : null;
    public static void Save(AgentCfg c) => File.WriteAllText(Paths.Agent, JsonSerializer.Serialize(c));
}

/// <summary>An application adapter: how to find a running instance and speak its local API.</summary>
record Adapter(string AppId, string DisplayName, string DiscoveryFile, string Protocol = "agent-api-v1");

record AppInstance(string InstanceId, string AppId, string DisplayName, string BaseUrl, string Token, string Version, JsonArray Tools)
{
    /// <summary>The application serves the universal assistant conversation contract (/v1/assistant/sessions).</summary>
    public bool Conversational { get; init; }
    /// <summary>"agent-api-v1" (CAD, DEWB, Virtual Engineer apps) or "developer-api-v1" (Creation Engine: /v1/discovery, /v1/commands, /v1/jobs).</summary>
    public string Protocol { get; init; } = "agent-api-v1";
}

/// <summary>
/// Universal AI conversation bridge. Every remote assistant that works with an application gets its own session (and
/// panel) inside that application, through the application's /v1/assistant contract: identity, history, progress,
/// results, and a queue for messages the user types to an assistant that cannot be pushed to.
/// </summary>
static class Conversation
{
    public static readonly string[] ToolNames = { "assistant_say", "assistant_inbox", "assistant_progress" };
    record Sess(string Id, string Token);
    static readonly Dictionary<string, Sess> sessions = new();   // instanceId|grantId

    public static JsonArray VirtualTools() => new()
    {
        Tool("assistant_say", "Post a message to the user, in YOUR OWN conversation panel inside this application. Use it to report what you did or to ask the user something.",
             new JsonObject { ["text"] = new JsonObject { ["type"] = "string" } }, "text"),
        Tool("assistant_inbox", "Fetch messages the user typed to you in your conversation panel in this application (they are queued while you are away). Call it at the start of each turn; tool results also report pendingUserMessages.",
             new JsonObject()),
        Tool("assistant_progress", "Show what you are doing in this application, with optional 0..1 fraction, in your panel. Empty operation clears it.",
             new JsonObject { ["operation"] = new JsonObject { ["type"] = "string" }, ["fraction"] = new JsonObject { ["type"] = "number" }, ["text"] = new JsonObject { ["type"] = "string" } }),
    };

    static JsonObject Tool(string name, string description, JsonObject props, params string[] required)
    {
        var req = new JsonArray(); foreach (var r in required) req.Add(r);
        return new JsonObject { ["name"] = name, ["description"] = description, ["class"] = "read",
            ["inputSchema"] = new JsonObject { ["type"] = "object", ["properties"] = props, ["required"] = req } };
    }

    static HttpRequestMessage Req(AppInstance app, HttpMethod m, string path, string token, JsonNode? body = null)
    {
        var r = new HttpRequestMessage(m, app.BaseUrl.TrimEnd('/') + path);
        r.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        if (body != null) r.Content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json");
        return r;
    }

    public static async Task<bool> Probe(HttpClient http, string baseUrl, string token)
    {
        try
        {
            using var r = new HttpRequestMessage(HttpMethod.Get, baseUrl.TrimEnd('/') + "/v1/assistant/sessions");
            r.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
            using var resp = await http.SendAsync(r);
            return resp.IsSuccessStatusCode;
        }
        catch { return false; }
    }

    static async Task<Sess?> Ensure(HttpClient http, AppInstance app, string grantId, string name, string userId, bool fresh = false)
    {
        var key = app.InstanceId + "|" + grantId;
        if (!fresh) lock (sessions) if (sessions.TryGetValue(key, out var have)) return have;
        var body = new JsonObject
        {
            ["displayName"] = name, ["kind"] = "remote-gateway", ["resumeKey"] = "gw:" + grantId, ["canReceivePush"] = false,
            ["authContext"] = new JsonObject { ["via"] = "lagdaemon-mcp-gateway", ["grantId"] = grantId, ["account"] = userId },
        };
        using var resp = await http.SendAsync(Req(app, HttpMethod.Post, "/v1/assistant/sessions", app.Token, body));
        if (!resp.IsSuccessStatusCode) return null;
        var j = JsonNode.Parse(await resp.Content.ReadAsStringAsync());
        var s = new Sess(j!["sessionId"]!.GetValue<string>(), j["sessionToken"]!.GetValue<string>());
        lock (sessions) sessions[key] = s;
        return s;
    }

    // One call on behalf of an assistant; re-registers once if the application restarted and forgot the session.
    static async Task<JsonNode?> Send(HttpClient http, AppInstance app, string grantId, string name, string userId, HttpMethod m, string suffix, JsonNode? body)
    {
        for (int attempt = 0; attempt < 2; attempt++)
        {
            var s = await Ensure(http, app, grantId, name, userId, attempt > 0);
            if (s == null) return null;
            using var resp = await http.SendAsync(Req(app, m, $"/v1/assistant/sessions/{s.Id}{suffix}", s.Token, body));
            if (resp.StatusCode == System.Net.HttpStatusCode.Unauthorized) continue;
            var t = await resp.Content.ReadAsStringAsync();
            try { return JsonNode.Parse(t); } catch { return null; }
        }
        return null;
    }

    public static async Task<(bool, JsonNode?, string?)> HandleTool(HttpClient http, AppInstance app, string tool, JsonNode args, string grantId, string name, string userId)
    {
        switch (tool)
        {
            case "assistant_say":
                var text = args["text"]?.ToString() ?? "";
                if (text == "") return (false, null, "text is required.");
                var posted = await Send(http, app, grantId, name, userId, HttpMethod.Post, "/messages", new JsonObject { ["text"] = text });
                return posted == null ? (false, null, "The application did not accept the message.") : (true, new JsonObject { ["delivered"] = true }, null);
            case "assistant_inbox":
                var inbox = await Send(http, app, grantId, name, userId, HttpMethod.Get, "/messages?pending=1", null);
                return inbox == null ? (false, null, "The application's conversation is unavailable.") : (true, inbox, null);
            default:
                var p = await Send(http, app, grantId, name, userId, HttpMethod.Post, "/progress", args.DeepClone());
                return (true, new JsonObject { ["ok"] = true }, null);
        }
    }

    /// <summary>Show a regular tool call in the assistant's panel (progress while it runs, result or error after) and report queued user messages.</summary>
    public static Task Begin(HttpClient http, AppInstance app, string grantId, string name, string userId, string tool) =>
        Send(http, app, grantId, name, userId, HttpMethod.Post, "/progress", new JsonObject { ["operation"] = tool, ["text"] = "running" });

    public static async Task<int> End(HttpClient http, AppInstance app, string grantId, string name, string userId, string tool, bool ok, string? error)
    {
        await Send(http, app, grantId, name, userId, HttpMethod.Post, "/result", new JsonObject { ["operation"] = tool, ["ok"] = ok, ["text"] = ok ? "Finished: " + tool : "Failed: " + tool + " - " + error });
        var s = await Send(http, app, grantId, name, userId, HttpMethod.Get, "", null);
        return s?["messages"] is JsonArray ms ? ms.Count(m => m?["from"]?.ToString() == "user" && m?["delivery"]?.ToString() == "pending") : 0;
    }
}

static class Adapters
{
    static string Roaming => Environment.GetEnvironmentVariable("DJEHUTI_APPDATA") ?? Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);

    // Built-in adapters: each app keeps its own architecture; only its discovery file differs.
    public static List<Adapter> All()
    {
        var list = new List<Adapter>
        {
            new("djehuti-cad", "Djehuti CAD", Path.Combine(Roaming, "DjehutiCAD", "agent-api.json")),
            new("djehuti-electronics", "Djehuti Electronics Lab", Path.Combine(Roaming, "DjehutiElectronicsLab", "agent-api.json")),
            new("djehuti-math", "Djehuti Math", Path.Combine(Roaming, "DjehutiMath", "agent-api.json")),
        };
        // Drop-in descriptors for new or future apps: adapters/<name>.json {appId, displayName, discoveryFile}
        foreach (var f in Directory.EnumerateFiles(Paths.AdapterDir, "*.json"))
        {
            try
            {
                var a = JsonSerializer.Deserialize<Adapter>(File.ReadAllText(f), new JsonSerializerOptions(JsonSerializerDefaults.Web));
                if (a != null && !string.IsNullOrEmpty(a.AppId)) list.Add(a with { DiscoveryFile = Environment.ExpandEnvironmentVariables(a.DiscoveryFile) });
            }
            catch { }
        }
        return list;
    }

    // VFS-hosted apps (Engine, Movie, Texture, Station...) are one optional discovery source.
    static async Task<List<(string app, string baseUrl, string token, int pid)>> VfsApps(HttpClient http)
    {
        var res = new List<(string, string, string, int)>();
        try
        {
            var settings = Path.Combine(Roaming, "Djehuti-Suite", "suite-settings.json");
            if (!File.Exists(settings)) return res;
            var root = JsonNode.Parse(File.ReadAllText(settings))?["suiteVfsRoot"]?.GetValue<string>();
            if (root == null) return res;
            var hb = JsonNode.Parse(File.ReadAllText(Path.Combine(root, "VfsHeartbeat.json")));
            var port = hb?["httpPort"]?.GetValue<int>() ?? 0;
            if (port == 0) return res;
            var json = JsonNode.Parse(await http.GetStringAsync($"http://127.0.0.1:{port}/suite/apps"));
            var arr = json as JsonArray ?? json?["apps"] as JsonArray;
            if (arr == null) return res;
            foreach (var a in arr)
                res.Add((a?["app"]?.GetValue<string>() ?? "", a?["baseUrl"]?.GetValue<string>() ?? "", a?["token"]?.GetValue<string>() ?? "", a?["pid"]?.GetValue<int>() ?? 0));
        }
        catch { }
        return res;
    }

    public static string ClassFor(string name)
    {
        var n = name.ToLowerInvariant();
        string[] read = { "get", "list", "read", "query", "state", "status", "inspect", "measure", "analy", "describe", "find", "search", "health", "info", "check" };
        if (n.Contains("export")) return "export";
        if (n.Contains("render") || n.Contains("simulat") || n.Contains("record") || n.Contains("compile") || n.Contains("build")) return "render";
        if (read.Any(n.Contains)) return "read";
        if (n.EndsWith("_ui") || n.Contains("window") || n.Contains("setting") || n.Contains("workspace") || n.Contains("shutdown") || n.Contains("quit")) return "control";
        return "edit";
    }

    // Creation Engine's Developer API: the command catalog becomes the tool list (permission read -> read; control -> by name).
    static async Task<JsonArray> FetchDeveloperTools(HttpClient http, string baseUrl, string token)
    {
        var tools = new JsonArray();
        using var req = new HttpRequestMessage(HttpMethod.Get, baseUrl.TrimEnd('/') + "/v1/discovery?detail=full");
        req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        using var resp = await http.SendAsync(req);
        if (!resp.IsSuccessStatusCode) return tools;
        var root = JsonNode.Parse(await resp.Content.ReadAsStringAsync());
        foreach (var c in root?["commands"] as JsonArray ?? new JsonArray())
        {
            var id = c?["id"]?.GetValue<string>();
            if (string.IsNullOrEmpty(id) || c?["available"]?.GetValue<bool>() == false || c?["allowed"]?.GetValue<bool>() == false) continue;
            var read = c?["permission"]?.GetValue<string>() == "read";
            var schema = c?["parameters"];
            tools.Add(new JsonObject
            {
                ["name"] = id, ["description"] = c?["description"]?.GetValue<string>() ?? "",
                ["class"] = read ? "read" : (ClassFor(id) is "read" ? "edit" : ClassFor(id)),
                ["inputSchema"] = schema is JsonObject so && so.ContainsKey("type") ? schema.DeepClone() : new JsonObject { ["type"] = "object", ["additionalProperties"] = true },
            });
        }
        return tools;
    }

    static async Task<JsonArray> FetchTools(HttpClient http, string baseUrl, string token)
    {
        var tools = new JsonArray();
        using var req = new HttpRequestMessage(HttpMethod.Get, baseUrl.TrimEnd('/') + "/v1/tools");
        req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        using var resp = await http.SendAsync(req);
        if (!resp.IsSuccessStatusCode) return tools;
        var root = JsonNode.Parse(await resp.Content.ReadAsStringAsync());
        var arr = root as JsonArray ?? root?["tools"] as JsonArray ?? root?["result"]?["tools"] as JsonArray;
        if (arr == null) return tools;
        foreach (var t in arr)
        {
            var name = t?["name"]?.GetValue<string>();
            if (string.IsNullOrEmpty(name)) continue;
            var o = new JsonObject
            {
                ["name"] = name,
                ["description"] = t?["description"]?.GetValue<string>() ?? "",
                ["class"] = t?["class"]?.GetValue<string>() ?? ClassFor(name),
            };
            var schema = t?["inputSchema"] ?? t?["parameters"] ?? t?["schema"] ?? t?["input_schema"];
            o["inputSchema"] = schema?.DeepClone() ?? new JsonObject { ["type"] = "object" };
            tools.Add(o);
        }
        return tools;
    }

    public static async Task<List<AppInstance>> Discover(HttpClient http, Dictionary<string, AppInstance> cache)
    {
        var found = new List<AppInstance>();
        async Task Add(string appId, string display, string baseUrl, string token, string version, string instanceKey, string protocol = "agent-api-v1")
        {
            var id = $"{appId}:{instanceKey}";
            if (cache.TryGetValue(id, out var c) && c.BaseUrl == baseUrl && c.Token == token) { found.Add(c); return; }
            try
            {
                var tools = protocol == "developer-api-v1" ? await FetchDeveloperTools(http, baseUrl, token) : await FetchTools(http, baseUrl, token);
                var conversational = protocol == "agent-api-v1" && await Conversation.Probe(http, baseUrl, token);
                if (conversational) foreach (var vt in Conversation.VirtualTools()) tools.Add(vt);
                var inst = new AppInstance(id, appId, display, baseUrl, token, version, tools) { Conversational = conversational, Protocol = protocol };
                cache[id] = inst; found.Add(inst);
            }
            catch { }
        }
        foreach (var a in All())
        {
            try
            {
                if (!File.Exists(a.DiscoveryFile)) continue;
                var j = JsonNode.Parse(File.ReadAllText(a.DiscoveryFile));
                var baseUrl = j?["baseUrl"]?.GetValue<string>(); var token = j?["token"]?.GetValue<string>();
                if (baseUrl == null || token == null || !baseUrl.StartsWith("http://127.0.0.1")) continue;   // loopback only
                await Add(a.AppId, a.DisplayName, baseUrl, token, j?["version"]?.ToString() ?? "", new Uri(baseUrl).Port.ToString());
            }
            catch { }
        }
        foreach (var (app, baseUrl, token, pid) in await VfsApps(http))
            if (app == "engine-developer" && token != "" && baseUrl.StartsWith("http://127.0.0.1"))
                await Add("djehuti-engine", "Djehuti Engine", baseUrl, token, "", pid.ToString(), "developer-api-v1");
            else if (app != "" && baseUrl.StartsWith("http://127.0.0.1"))
                await Add("djehuti-" + app.ToLowerInvariant(), "Djehuti " + app, baseUrl, token, "", pid.ToString());
        foreach (var k in cache.Keys.Where(k => found.All(f => f.InstanceId != k)).ToList()) cache.Remove(k);
        return found;
    }
}

class Service
{
    readonly HttpClient http = new() { Timeout = TimeSpan.FromSeconds(120) };
    readonly Dictionary<string, AppInstance> cache = new();
    readonly HashSet<string> seenNonces = new();
    readonly Dictionary<string, CancellationTokenSource> running = new();
    readonly HashSet<string> disabled = new(StringComparer.OrdinalIgnoreCase);   // locally disconnected apps
    volatile bool paused;
    byte[] sessionKey = Array.Empty<byte>();
    string status = "starting";

    JsonNode Policy() => File.Exists(Paths.Policy) ? JsonNode.Parse(File.ReadAllText(Paths.Policy))! : new JsonObject();

    bool LocallyAllowed(string appId, string cls)
    {
        // policy.json: {"apps": {"djehuti-cad": {"deny": ["export"]}}}
        var deny = Policy()["apps"]?[appId]?["deny"] as JsonArray;
        return !disabled.Contains(appId) && (deny == null || !deny.Any(d => d?.GetValue<string>() == cls));
    }

    public async Task Run(CancellationToken ct)
    {
        var cfg = Cfg.Load();
        if (cfg == null) { Console.Error.WriteLine("Not connected. Run: DjehutiConnect connect"); return; }
        var token = Secrets.Unprotect(cfg.TokenProtected);
        _ = Task.Run(() => ControlApi(ct));
        var delay = 2;
        while (!ct.IsCancellationRequested)
        {
            try
            {
                using var ws = new ClientWebSocket();
                ws.Options.SetRequestHeader("Authorization", "Bearer " + token);
                ws.Options.KeepAliveInterval = TimeSpan.FromSeconds(20);
                var url = cfg.Server.Replace("https://", "wss://").Replace("http://", "ws://").TrimEnd('/') + "/gateway/agent";
                status = "connecting";
                await ws.ConnectAsync(new Uri(url), ct);
                status = "connected"; delay = 2;
                Console.WriteLine("Connected to " + cfg.Server);
                using var linked = CancellationTokenSource.CreateLinkedTokenSource(ct);
                var pump = Task.Run(() => Publisher(ws, linked.Token), linked.Token);
                var sendLock = new SemaphoreSlim(1, 1);
                async Task Send(JsonNode n)
                {
                    await sendLock.WaitAsync(linked.Token);
                    try { await ws.SendAsync(Encoding.UTF8.GetBytes(n.ToJsonString()), WebSocketMessageType.Text, true, linked.Token); }
                    finally { sendLock.Release(); }
                }
                senders = Send;
                var buf = new byte[65536];
                while (ws.State == WebSocketState.Open)
                {
                    using var ms = new MemoryStream();
                    WebSocketReceiveResult r;
                    do { r = await ws.ReceiveAsync(buf, ct); ms.Write(buf, 0, r.Count); } while (!r.EndOfMessage);
                    if (r.MessageType == WebSocketMessageType.Close) break;
                    var msg = JsonNode.Parse(Encoding.UTF8.GetString(ms.ToArray()));
                    switch (msg?["type"]?.GetValue<string>())
                    {
                        case "welcome": sessionKey = Convert.FromBase64String(msg["sessionKey"]!.GetValue<string>()); lastApps = ""; break;
                        case "call": _ = Task.Run(() => HandleCall(msg, cfg, Send), ct); break;
                        case "cancel": if (running.TryGetValue(msg["id"]?.GetValue<string>() ?? "", out var cts)) cts.Cancel(); break;
                    }
                }
                linked.Cancel();
            }
            catch (OperationCanceledException) { break; }
            catch (Exception ex) { status = "offline: " + ex.Message; Console.Error.WriteLine(status); }
            senders = null;
            try { await Task.Delay(TimeSpan.FromSeconds(delay), ct); } catch { break; }
            delay = Math.Min(delay * 2, 60);   // backoff
        }
    }

    Func<JsonNode, Task>? senders;
    string lastApps = "";

    async Task Publisher(ClientWebSocket ws, CancellationToken ct)
    {
        int tick = 0;
        while (!ct.IsCancellationRequested && ws.State == WebSocketState.Open)
        {
            try
            {
                var apps = paused ? new List<AppInstance>() : (await Adapters.Discover(http, cache)).Where(a => !disabled.Contains(a.AppId)).ToList();
                var arr = new JsonArray();
                foreach (var a in apps)
                    arr.Add(new JsonObject { ["instanceId"] = a.InstanceId, ["appId"] = a.AppId, ["displayName"] = a.DisplayName, ["version"] = a.Version, ["tools"] = a.Tools.DeepClone() });
                var json = arr.ToJsonString();
                if (json != lastApps && senders != null && sessionKey.Length > 0)
                {
                    lastApps = json;
                    await senders(new JsonObject { ["type"] = "apps", ["apps"] = arr });
                }
                else if (++tick % 5 == 0 && senders != null) await senders(new JsonObject { ["type"] = "ping" });
            }
            catch { }
            try { await Task.Delay(4000, ct); } catch { break; }
        }
    }

    async Task HandleCall(JsonNode msg, AgentCfg cfg, Func<JsonNode, Task> send)
    {
        var id = msg["id"]!.GetValue<string>();
        async Task Fail(string e) => await send(new JsonObject { ["type"] = "result", ["id"] = id, ["ok"] = false, ["error"] = e });
        try
        {
            string S(string k) => msg[k]?.ToString() ?? "";
            var args = msg["arguments"] ?? new JsonObject();
            var canon = $"{id}|{S("instanceId")}|{S("tool")}|{S("class")}|{S("nonce")}|{S("exp")}|{S("userId")}|{S("grantId")}|{S("assistantName")}|" +
                        Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(args.ToJsonString()))).ToLowerInvariant();
            var sig = Convert.ToHexString(HMACSHA256.HashData(sessionKey, Encoding.UTF8.GetBytes(canon))).ToLowerInvariant();
            if (!CryptographicOperations.FixedTimeEquals(Encoding.ASCII.GetBytes(sig), Encoding.ASCII.GetBytes(S("sig")))) { await Fail("Invalid invocation signature."); return; }
            if (long.Parse(S("exp")) < DateTimeOffset.UtcNow.ToUnixTimeSeconds()) { await Fail("Invocation expired."); return; }
            if (S("userId") != cfg.UserId) { await Fail("Invocation is for a different account."); return; }
            lock (seenNonces) { if (!seenNonces.Add(S("nonce"))) { _ = Fail("Replay rejected."); return; } if (seenNonces.Count > 5000) seenNonces.Clear(); }
            if (paused || !cache.TryGetValue(S("instanceId"), out var app)) { await Fail("Application is not available."); return; }
            var tool = app.Tools.FirstOrDefault(t => t?["name"]?.GetValue<string>() == S("tool"));
            if (tool == null) { await Fail("Tool is not published by this application."); return; }
            var cls = tool["class"]!.GetValue<string>();
            if (cls != S("class") || !LocallyAllowed(app.AppId, cls)) { await Fail($"Blocked by local policy ({cls})."); return; }
            var assistant = "AI assistant";
            try { assistant = Encoding.UTF8.GetString(Convert.FromBase64String(S("assistantName"))); } catch { }
            var cts = new CancellationTokenSource(TimeSpan.FromMinutes(30));
            lock (running) running[id] = cts;
            try
            {
                if (Conversation.ToolNames.Contains(S("tool")))
                {
                    var (cok, cres, cerr) = await Conversation.HandleTool(http, app, S("tool"), args, S("grantId"), assistant, S("userId"));
                    await send(new JsonObject { ["type"] = "result", ["id"] = id, ["ok"] = cok, ["result"] = cres, ["error"] = cerr });
                    return;
                }
                if (app.Conversational) await Conversation.Begin(http, app, S("grantId"), assistant, S("userId"), S("tool"));
                var (ok, result, error) = await CallApp(app, S("tool"), args, id, cts.Token);
                if (app.Conversational)
                {
                    var queued = await Conversation.End(http, app, S("grantId"), assistant, S("userId"), S("tool"), ok, error);
                    if (queued > 0 && result is JsonObject ro2) ro2["pendingUserMessages"] = queued;
                    else if (queued > 0) result = new JsonObject { ["result"] = result?.DeepClone(), ["pendingUserMessages"] = queued };
                }
                await send(new JsonObject { ["type"] = "result", ["id"] = id, ["ok"] = ok, ["result"] = result, ["error"] = error });
            }
            finally { lock (running) running.Remove(id); }
        }
        catch (Exception ex) { await Fail(ex.Message); }
    }

    async Task<(bool, JsonNode?, string?)> CallApp(AppInstance app, string tool, JsonNode args, string requestId, CancellationToken ct)
    {
        HttpRequestMessage Req(HttpMethod m, string path, JsonNode? body = null)
        {
            var r = new HttpRequestMessage(m, app.BaseUrl.TrimEnd('/') + path);
            r.Headers.Authorization = new AuthenticationHeaderValue("Bearer", app.Token);
            if (body != null) r.Content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json");
            return r;
        }
        if (app.Protocol == "developer-api-v1") return await CallDeveloperApi(app, tool, args, ct);
        using var resp = await http.SendAsync(Req(HttpMethod.Post, "/v1/tools/call", new JsonObject { ["name"] = tool, ["arguments"] = args.DeepClone(), ["requestId"] = requestId }), ct);
        var text = await resp.Content.ReadAsStringAsync(ct);
        var node = TryParse(text);
        for (int i = 0; i < 3600; i++)
        {
            var st = node?["status"]?.GetValue<string>();
            if (st is "queued" or "running")
            {
                try { await Task.Delay(500, ct); }
                catch (OperationCanceledException)
                {
                    try { using var c = await http.SendAsync(Req(HttpMethod.Post, $"/v1/requests/{requestId}/cancel")); } catch { }
                    return (false, null, "Cancelled.");
                }
                using var p = await http.SendAsync(Req(HttpMethod.Get, $"/v1/requests/{requestId}"), ct);
                node = TryParse(await p.Content.ReadAsStringAsync(ct));
                continue;
            }
            break;
        }
        var status = node?["status"]?.GetValue<string>();
        var res = node?["result"] ?? node;
        bool ok = status != null ? status == "completed" : resp.IsSuccessStatusCode;
        if (ok && res is JsonObject ro && ro["ok"]?.GetValue<bool>() == false) ok = false;
        return (ok, res?.DeepClone(), ok ? null : (res?["error"]?.ToString() ?? $"HTTP {(int)resp.StatusCode}"));
    }

    async Task<(bool, JsonNode?, string?)> CallDeveloperApi(AppInstance app, string command, JsonNode args, CancellationToken ct)
    {
        HttpRequestMessage Req(HttpMethod m, string path, JsonNode? body = null)
        {
            var r = new HttpRequestMessage(m, app.BaseUrl.TrimEnd('/') + path);
            r.Headers.Authorization = new AuthenticationHeaderValue("Bearer", app.Token);
            if (body != null) r.Content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json");
            return r;
        }
        using var resp = await http.SendAsync(Req(HttpMethod.Post, "/v1/commands/" + command, args), ct);
        var node = TryParse(await resp.Content.ReadAsStringAsync(ct));
        var jobId = node?["id"]?.GetValue<string>();
        for (int i = 0; i < 3600 && jobId != null && node?["state"]?.GetValue<string>() is "queued" or "running"; i++)
        {
            try { await Task.Delay(500, ct); }
            catch (OperationCanceledException)
            {
                try { using var c = await http.SendAsync(Req(HttpMethod.Delete, "/v1/jobs/" + jobId)); } catch { }
                return (false, null, "Cancelled.");
            }
            using var p = await http.SendAsync(Req(HttpMethod.Get, "/v1/jobs/" + jobId), ct);
            node = TryParse(await p.Content.ReadAsStringAsync(ct));
        }
        var state = node?["state"]?.GetValue<string>();
        bool ok = state != null ? state == "succeeded" : resp.IsSuccessStatusCode;
        return (ok, (node?["result"] ?? node)?.DeepClone(), ok ? null : (node?["error"]?["message"]?.ToString() ?? node?["error"]?.ToString() ?? $"HTTP {(int)resp.StatusCode}"));
    }

    static JsonNode? TryParse(string s) { try { return JsonNode.Parse(s); } catch { return new JsonObject { ["text"] = s }; } }

    // Local control API: lets applications offer "Connect to LagDaemon" / "Disconnect" and show status.
    // Loopback only, bearer token in service.json (same pattern as every app API).
    async Task ControlApi(CancellationToken ct)
    {
        var token = Convert.ToHexString(RandomNumberGenerator.GetBytes(24)).ToLowerInvariant();
        var l = new TcpListenerHttp(token);
        var port = l.Start();
        File.WriteAllText(Paths.Service, JsonSerializer.Serialize(new { schema = "djehuti-connection-service", version = 1, baseUrl = $"http://127.0.0.1:{port}", token, pid = Environment.ProcessId }));
        try
        {
            await l.Serve(async (method, path, body) =>
            {
                switch ($"{method} {path}")
                {
                    case "GET /status":
                        return JsonSerializer.Serialize(new { status, connected = Cfg.Load() != null, paused, disabledApps = disabled, apps = cache.Values.Select(a => new { a.InstanceId, a.AppId, tools = a.Tools.Count }) });
                    case "POST /pause": paused = true; return "{\"ok\":true}";
                    case "POST /resume": paused = false; return "{\"ok\":true}";
                    case "POST /app/disable": disabled.Add(JsonNode.Parse(body)?["appId"]?.GetValue<string>() ?? ""); return "{\"ok\":true}";
                    case "POST /app/enable": disabled.Remove(JsonNode.Parse(body)?["appId"]?.GetValue<string>() ?? ""); return "{\"ok\":true}";
                    case "POST /connect":
                        _ = Task.Run(() => Program.Connect(Cfg.Load()?.Server ?? Program.DefaultServer)); return "{\"ok\":true,\"note\":\"browser sign-in started\"}";
                    default: return null;
                }
            }, ct);
        }
        finally { try { File.Delete(Paths.Service); } catch { } }
    }
}

/// <summary>Minimal loopback-only HTTP listener (127.0.0.1, bearer required, no Origin header allowed).</summary>
class TcpListenerHttp(string token)
{
    readonly HttpListener l = new();
    public int Start()
    {
        for (int i = 0; i < 50; i++)
        {
            int port = Random.Shared.Next(49500, 60000);
            try { l.Prefixes.Clear(); l.Prefixes.Add($"http://127.0.0.1:{port}/"); l.Start(); return port; } catch { }
        }
        throw new Exception("no free port");
    }
    public async Task Serve(Func<string, string, string, Task<string?>> handler, CancellationToken ct)
    {
        ct.Register(() => l.Stop());
        while (!ct.IsCancellationRequested)
        {
            HttpListenerContext c;
            try { c = await l.GetContextAsync(); } catch { break; }
            try
            {
                if (c.Request.Headers["Origin"] != null || c.Request.Headers["Authorization"] != "Bearer " + token) { c.Response.StatusCode = 401; c.Response.Close(); continue; }
                using var sr = new StreamReader(c.Request.InputStream);
                var res = await handler(c.Request.HttpMethod, c.Request.Url!.AbsolutePath, await sr.ReadToEndAsync());
                c.Response.StatusCode = res == null ? 404 : 200;
                if (res != null) { var b = Encoding.UTF8.GetBytes(res); c.Response.ContentType = "application/json"; await c.Response.OutputStream.WriteAsync(b); }
            }
            catch { c.Response.StatusCode = 500; }
            c.Response.Close();
        }
    }
}

public static class Program
{
    public const string DefaultServer = "https://lagdaemon.com";
    static string ApiPrefix => Environment.GetEnvironmentVariable("DJEHUTI_API_PREFIX") ?? "/djehuti/api";
    static string B64Url(byte[] b) => Convert.ToBase64String(b).Replace('+', '-').Replace('/', '_').TrimEnd('=');

    public static async Task<int> Connect(string server, string? presetJwt = null)
    {
        server = server.TrimEnd('/');
        if (presetJwt != null) return await Enroll(server, presetJwt);
        var verifier = B64Url(RandomNumberGenerator.GetBytes(32));
        var challenge = B64Url(SHA256.HashData(Encoding.ASCII.GetBytes(verifier)));
        var state = B64Url(RandomNumberGenerator.GetBytes(12));
        using var l = new HttpListener();
        int port = 0;
        for (int i = 0; i < 50 && port == 0; i++)
        {
            int p = Random.Shared.Next(49500, 60000);
            try { l.Prefixes.Clear(); l.Prefixes.Add($"http://127.0.0.1:{p}/cb/"); l.Start(); port = p; } catch { }
        }
        var redirect = $"http://127.0.0.1:{port}/cb/";
        var url = $"{server}/auth/desktop?app={Uri.EscapeDataString("Djehuti Connection Service")}&redirect_uri={Uri.EscapeDataString(redirect)}&state={state}&code_challenge={challenge}";
        Console.WriteLine("Opening your browser to sign in to LagDaemon…");
        Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });
        var ctxTask = l.GetContextAsync();
        if (await Task.WhenAny(ctxTask, Task.Delay(TimeSpan.FromMinutes(5))) != ctxTask) { Console.Error.WriteLine("Sign-in timed out."); return 1; }
        var c = await ctxTask;
        var code = c.Request.QueryString["code"];
        var ok = code != null && c.Request.QueryString["state"] == state;
        var page = Encoding.UTF8.GetBytes(ok ? "<h3>Connected. You can close this tab.</h3>" : "<h3>Sign-in failed.</h3>");
        await c.Response.OutputStream.WriteAsync(page); c.Response.Close(); l.Stop();
        if (!ok) { Console.Error.WriteLine("Sign-in failed."); return 1; }

        using var http = new HttpClient();
        var tr = await http.PostAsync($"{server}{ApiPrefix}/auth/desktop/token",
            new StringContent(JsonSerializer.Serialize(new { code, codeVerifier = verifier }), Encoding.UTF8, "application/json"));
        if (!tr.IsSuccessStatusCode) { Console.Error.WriteLine("Token exchange failed."); return 1; }
        var jwt = JsonNode.Parse(await tr.Content.ReadAsStringAsync())!["token"]!.GetValue<string>();
        return await Enroll(server, jwt);
    }

    static async Task<int> Enroll(string server, string jwt)
    {
        using var http = new HttpClient();
        var userId = JsonNode.Parse(Encoding.UTF8.GetString(Convert.FromBase64String(jwt.Split('.')[1].Replace('-', '+').Replace('_', '/').PadRight((jwt.Split('.')[1].Length + 3) / 4 * 4, '='))))!["sub"]!.GetValue<string>();
        using var er = new HttpRequestMessage(HttpMethod.Post, $"{server}{ApiPrefix}/gateway/agents/enroll")
        { Content = new StringContent(JsonSerializer.Serialize(new { machineName = Environment.MachineName }), Encoding.UTF8, "application/json") };
        er.Headers.Authorization = new AuthenticationHeaderValue("Bearer", jwt);
        var resp = await http.SendAsync(er);
        if (!resp.IsSuccessStatusCode) { Console.Error.WriteLine("Enrolment failed: " + (int)resp.StatusCode); return 1; }
        var j = JsonNode.Parse(await resp.Content.ReadAsStringAsync())!;
        Cfg.Save(new AgentCfg(server, j["agentId"]!.ToString(), userId, Secrets.Protect(j["agentToken"]!.GetValue<string>())));
        Console.WriteLine("This computer is connected to your LagDaemon account. Dashboard: " + server + "/gateway");
        return 0;
    }

    public static async Task<int> Main(string[] args)
    {
        var server = Environment.GetEnvironmentVariable("DJEHUTI_GATEWAY") ?? DefaultServer;
        switch (args.FirstOrDefault() ?? "run")
        {
            case "connect": return await Connect(server, args.Length > 2 && args[1] == "--token" ? args[2] : null);
            case "disconnect": if (File.Exists(Paths.Agent)) File.Delete(Paths.Agent); Console.WriteLine("Disconnected. Revoke the computer on your dashboard to invalidate its credential."); return 0;
            case "status": var c = Cfg.Load(); Console.WriteLine(c == null ? "Not connected." : $"Enrolled with {c.Server} (agent {c.AgentId})"); return 0;
            case "run":
                using (var cts = new CancellationTokenSource())
                {
                    Console.CancelKeyPress += (_, e) => { e.Cancel = true; cts.Cancel(); };
                    await new Service().Run(cts.Token);
                }
                return 0;
            default: Console.Error.WriteLine("usage: DjehutiConnect [connect|run|disconnect|status]"); return 2;
        }
    }
}
