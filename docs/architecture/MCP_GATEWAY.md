# Djehuti Suite MCP Gateway

Order: 2026-12-25 Executive Engineering Order (verbatim copy: `D:\0000-VRGame\orders\2026-12-25_order-suite-mcp-gateway.md`).

## Survey result (2026-12-25)

- **Website/API**: `D:\000 LLM Data System\djehuti` (F#/ASP.NET, `Djehuti.Api`, .NET 9), live at lagdaemon.com on host kwestkarz.com behind nginx (`/djehuti/api/` -> 127.0.0.1:5008). Branch flow: feature -> `develop` (self-merge), `develop` -> `main` PR merged by Bill, deployed by GitHub Actions. Postgres `djehuti`; migrations in `migrations/`, run over SSH.
- **Reusable auth**: account JWT (`Auth.fs`), `djehuti_auth` cookie, loopback+PKCE desktop sign-in (`/api/auth/desktop/*`, `DesktopAuthRepository.fs`), API keys, WebSocket hub pattern (`RemoteSignalingManager.fs`).
- **App control surfaces** (all loopback HTTP + bearer token, none exposed publicly):
  - DjehutiCAD (`D:\DjehutiCAD`, independent, no VFS): `%APPDATA%\DjehutiCAD\agent-api.json`, `GET /v1/tools` (105 `cad_*` tools with JSON schemas), `POST /v1/tools/call`, `GET /v1/requests/{id}`, `POST /v1/requests/{id}/cancel`.
  - DEWB (`D:\000 Tech Research`): same "agent API" family (CAD's was modelled on it).
  - Creation Engine / Movie / Texture / Station (VFS apps): discovered through VFS `GET /suite/apps` (running apps, `baseUrl`, `token`, `pid`). Movie and Engine expose command/tool APIs; Texture is driven through its engineer chat (`/v1/messages` + `/v1/requests/{id}`).
  - Djehuti Math (`D:\DjehutiMath`): worksheet app; control surface to be surveyed/added.
- **Gap**: no public ingress, no assistant-facing protocol, no cross-app registration/identity, no account-scoped routing.

## Architecture

```
AI assistant (Claude/ChatGPT/Codex/Gemini...)         user's computer
   | MCP over HTTPS + OAuth 2.1 (PKCE)                  +-----------------------------+
   v                                                    | Djehuti apps (CAD, Engine,  |
 lagdaemon.com  /mcp  /oauth/*  /.well-known/*          | Movie, Texture, DEWB, ...)  |
 +--------------------------------------------+         |   loopback API + bearer     |
 | Gateway (in Djehuti.Api)                    |        +-------------^---------------+
 |  OAuth AS + MCP server + agent hub + audit  |<--outbound WSS------+ Djehuti Connection
 |  account-isolated routing, scopes, jobs     |   (agent token)       Service (local, .NET)
 +--------------------------------------------+         adapters per app
```

Three separate credentials, never interchangeable:
1. **Agent token** (Connection Service <-> gateway): minted after loopback+PKCE LagDaemon sign-in, bound to account + machine, stored DPAPI-encrypted, revocable from dashboard.
2. **Assistant token** (assistant <-> gateway): OAuth 2.1 access/refresh tokens (dynamic client registration, auth-code + PKCE, user consent page), scoped to chosen apps/capability classes, expiring, revocable.
3. **Invocation credential** (gateway -> service -> app): per-call signed envelope (account, app instance, tool, nonce, expiry, scope). The service verifies it and the app's own loopback bearer is held only by the service; assistants never see it. Replay protection by nonce + expiry.

Authorization is enforced twice: gateway checks account/instance/scope on every call; the Connection Service re-checks the envelope plus the local per-app policy (tool allowlist + capability class) before touching the app.

### Capability model
Each app adapter publishes a **manifest**: `appId`, `displayName`, `version`, tools [{name, description, inputSchema, class}], where `class` is one of `read`, `edit`, `render` (long-running), `export`, `control`. Assistant grants are by app + class (standing authorization; no per-call prompts). No shell, no filesystem, no generic forwarding: only tools present in a manifest are callable.

### MCP surface (stable, small tool count regardless of app count)
`djehuti_list_apps`, `djehuti_list_tools {app}`, `djehuti_call {app, tool, arguments, wait?}`, `djehuti_job {id}`, `djehuti_job_cancel {id}`, `djehuti_status`. Long-running work returns a job id.

### Independence
Adapters are per-app descriptors. Protocol `djehuti-agent-api-v1` (CAD/DEWB style) is the base; VFS discovery is one optional *discovery source* used only by apps that live in the VFS. Apps without VFS (CAD, Math, DEWB) need nothing from it.

## Repository ownership
- `djehuti` (web/API, branch `develop`): gateway server, OAuth, dashboard, migrations, nginx. Owner: this thread.
- `DjehutiSuite` (`services/ConnectionService`, docs): Connection Service + adapter descriptors. Owner: this thread.
- App repos (DjehutiCAD, DjehutiMath, DEWB, Station, Movie, Texture, Engine): "Connect to LagDaemon" UI + missing control facilities, one agent per repo, started after the core is live.

## Roadmap
1. Gateway server (DB, agent hub, MCP, OAuth AS, dashboard) -> develop -> PR to main.
2. Connection Service (login, outbound WSS, adapters CAD + VFS apps) -> Suite.
3. nginx routes + deploy; end-to-end test with an MCP client.
4. App adapters/UI per app; add missing control tools (write operations).
5. Executive demo (CAD + Engine/VFS app + Movie) and user/AI docs.
