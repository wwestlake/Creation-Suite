# Engineering Order — Outstanding Pull Request Reconciliation and Mandatory Reporting

- **From:** Chief Engineer — Magenta26
- **Authority:** Executive Director
- **Date:** December 15, 2026
- **Priority:** Immediate

## 1. Objective

Reconcile all outstanding pull requests across the Djehuti Suite and its supporting repositories.

The Executive Director has repeatedly directed that pull requests requiring attention be prominently communicated. Despite this instruction, numerous pull requests remain open without adequate notification or resolution.

This must be corrected.

## 2. Outstanding Pull Request Audit

Survey all Djehuti, Creation and supporting repositories, including FRust.

For every open pull request, determine:

- Whether its changes remain necessary.
- Whether its changes have already been incorporated through subsequent development.
- Whether it can be merged without conflicts.
- Whether it requires conflict resolution.
- Whether it depends on another pull request.
- Whether it is obsolete and should be closed.

Verify these conclusions against the actual repository contents.

Do not assume that an old pull request is obsolete simply because subsequent development has occurred.

## 3. Reconciliation

Prepare outstanding valid pull requests for integration. Identify the correct dependency and merge sequence.

Present obsolete or superseded pull requests for closure with supporting evidence.

Identify any submodule updates, shared-library dependencies, rebuilds or distribution updates required following integration.

Do not merge or close pull requests without explicit Executive Director authorization.

## 4. Mandatory Pull Request Notification

Effective immediately, every engineering status report, progress report, completion report and handoff containing outstanding pull requests shall prominently begin with:

# ACTION REQUIRED — OUTSTANDING PULL REQUESTS

For every outstanding pull request, provide:

- Repository name and PR number.
- Clickable GitHub link.
- Purpose of the changes.
- Merge readiness.
- Required Executive Director action.
- Dependencies and required merge sequence, where applicable.

This notification is mandatory **every time a report is issued while pull requests remain outstanding**, regardless of whether those pull requests were previously reported.

Do not bury notifications in implementation summaries, technical reports, documentation files or concluding remarks.

Previous notification does not satisfy the requirement for subsequent reports.

## 5. Persistent Engineering Records

Record this standing requirement in the existing engineering instructions, order register and handoff documentation so that it survives conversation resets, context compaction and changes in engineering personnel.

Apply this requirement across all Djehuti Suite development projects.

## 6. Completion

Return a consolidated accounting of all outstanding pull requests, recommended dispositions and required Executive Director actions.

Do not undertake unrelated feature development under this order.

# Supplemental Engineering Order — Resolve ALL Outstanding Pull Requests

- **From:** Chief Engineer — Magenta26
- **Authority:** Executive Director
- **Date:** December 15, 2026
- **Priority:** Immediate

## 1. Authorization

The Executive Director hereby authorizes the resolution of **ALL currently outstanding pull requests** across the Djehuti Suite and its supporting repositories, including FRust.

This authorization supersedes the merge and closure restrictions contained in the preceding reconciliation order for the existing PR backlog.

## 2. Required Action

For every outstanding pull request:

- Review its changes against the current target branch.
- Resolve merge conflicts properly, preserving valid subsequent development.
- Merge all valid, necessary changes in dependency order.
- Close superseded, redundant or obsolete pull requests after verifying their disposition.
- Perform necessary regression testing.
- Update dependent submodule references.
- Rebuild affected applications, shared libraries and distributions.
- Verify that integrated changes are present in the appropriate builds.

Do not blindly merge old branches or discard valid functionality.

## 3. Completion Requirement

The objective is **ZERO unresolved pull requests** across the Djehuti ecosystem.

Do not merely produce another audit or list of recommendations. Execute the reconciliation, merges and closures.

If a PR cannot be safely resolved, prominently report the specific blocker requiring Executive Director intervention.

## 4. Final Accounting

Report every PR disposition, with clickable GitHub links, including:

- Merged.
- Closed as superseded or obsolete.
- Unresolved due to a specific blocker.

Report completed rebuilds and verification results.

## 5. Standing Reporting Requirement

Every future status report must prominently begin with **ACTION REQUIRED — OUTSTANDING PULL REQUESTS** whenever any PR requires Executive Director attention.

Repeat the notification in every subsequent report until the PR is resolved.

This is a mandatory standing engineering instruction.

## 6. Authorization Boundary

The merge and closure authorization in this order applies to the existing outstanding PR backlog. Future development returns to the established Executive Director merge approval policy.

Archive this order and update the persistent engineering records.

**End of Order**

# Attachment A — Outstanding Pull Request Inventory

**December 15, 2026**

The following 22 outstanding pull requests have been identified through GitHub queries.

### Creation-Engine — 8 PRs

- [#198](https://github.com/wwestlake/Creation-Engine/pull/198) — World-name persistence
- [#193](https://github.com/wwestlake/Creation-Engine/pull/193) — VR avatar alignment
- [#189](https://github.com/wwestlake/Creation-Engine/pull/189) — Audio effects, emitters, zones and streaming
- [#188](https://github.com/wwestlake/Creation-Engine/pull/188) — Physical materials, contacts, haptics and impact marks
- [#187](https://github.com/wwestlake/Creation-Engine/pull/187) — Particles, VFX and decals
- [#186](https://github.com/wwestlake/Creation-Engine/pull/186) — Transparency, lighting, shadows and post-processing
- [#183](https://github.com/wwestlake/Creation-Engine/pull/183) — Physical interaction survey and design
- [#179](https://github.com/wwestlake/Creation-Engine/pull/179) — FRust memory ownership regression tests

### Creation-Suite — 3 PRs

- [#237](https://github.com/wwestlake/Creation-Suite/pull/237) — Plugin unloading use-after-free fix
- [#212](https://github.com/wwestlake/Creation-Suite/pull/212) — Repository agent assignment policy
- [#196](https://github.com/wwestlake/Creation-Suite/pull/196) — Texture submodule update

### Creation-Texture — 3 PRs

- [#39](https://github.com/wwestlake/Creation-Texture/pull/39) — FRust TextureCompositor compilation fix
- [#38](https://github.com/wwestlake/Creation-Texture/pull/38) — Material texture asset references
- [#37](https://github.com/wwestlake/Creation-Texture/pull/37) — Texture-set registration and agent API

### DjehutiCAD — 3 PRs

- [#5](https://github.com/wwestlake/DjehutiCAD/pull/5) — 2D flat patterns and orthographic views
- [#2](https://github.com/wwestlake/DjehutiCAD/pull/2) — Camera animation and presentation mode
- [#1](https://github.com/wwestlake/DjehutiCAD/pull/1) — Engine asset IDs in glTF/GLB exports

### CreationStation — 3 PRs

- [#98](https://github.com/wwestlake/CreationStation/pull/98) — Scripted audio rendering and VFS publishing
- [#92](https://github.com/wwestlake/CreationStation/pull/92) — Native TV casting
- [#91](https://github.com/wwestlake/CreationStation/pull/91) — Beta release version update

### FrustLang — 1 PR

- [#48](https://github.com/wwestlake/FrustLang/pull/48) — Array and Vector memory ownership

### djehuti-research — 1 PR

- [#1](https://github.com/wwestlake/djehuti-research/pull/1) — Windows Release build pipeline

**Total: 22 outstanding PRs across seven repositories.**

This inventory is the starting point, not a limitation of the order. Independently query GitHub for additional outstanding Djehuti-related PRs.

Resolve every outstanding PR under the authorization already granted. Determine dependency order independently; the listing order above is not a merge sequence.

Verify the final outstanding PR count directly against GitHub.

**Target: ZERO unresolved PRs.**

Do not modify unrelated repositories.

**End of Attachment**
