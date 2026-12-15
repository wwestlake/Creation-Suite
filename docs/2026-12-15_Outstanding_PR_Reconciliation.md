# Outstanding Pull Request Reconciliation and Mandatory Reporting

- **Date** December 15, 2026
- **From** Chief Engineer — Magenta26
- **Authority** Executive Director
- **Priority** Immediate

## Engineering order

Reconcile all outstanding pull requests across Djehuti, Creation and supporting repositories, including FRust. For each open PR, inspect current repository contents to determine whether the changes are still needed, already incorporated, conflict-free, in need of conflict resolution, dependent on other PRs or obsolete. Age alone is insufficient evidence of obsolescence.

Prepare valid PRs for integration, determine their dependency and merge sequence, and document evidence for closing obsolete or superseded PRs. Identify the submodule and shared-library dependencies, rebuilds and distribution updates. The original order required explicit Executive Director approval before merging or closing PRs. The authorization below supersedes that restriction for the existing backlog.

## Supplemental engineering order

The Executive Director authorizes resolution of all PRs outstanding at the time of this order. Compare each with its current target. Resolve conflicts while preserving valid subsequent development. Merge necessary changes in dependency order and close verified superseded, redundant or obsolete PRs. Run regression tests, update dependent submodule pointers, rebuild affected applications, shared libraries and distributions, and verify the builds contain the integrated changes.

The completion target is **zero unresolved pull requests**. Check the final count directly on GitHub. Report merged and closed PRs, blockers that require Executive Director intervention, and rebuild and verification results. This assignment excludes unrelated feature development and unrelated repositories. Future development follows the established Executive Director merge approval policy.

## Standing reporting requirement

Every engineering status, progress, completion and handoff report with open pull requests in scope must start with **ACTION REQUIRED — OUTSTANDING PULL REQUESTS**. Check GitHub before reporting. List every outstanding PR by repository and number with a clickable GitHub link, its purpose, merge readiness, the Executive Director action required, and any dependencies or merge sequence. Repeat the complete notice in each report while the PRs remain open, including previously reported PRs. This applies across Djehuti Suite, Creation applications, games and supporting repositories, including FrustLang.

The December 15, 2026 reconciliation order authorizes merging and closing the backlog outstanding at the time of that order. Subsequent PRs follow the established Executive Director approval policy and repository protections.

Record this standing requirement in the Suite instructions, order register and handoffs so it survives personnel changes and session resets.

## Attachment A — initial GitHub inventory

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

The 22 listed PRs are a starting inventory. Search GitHub independently for other in-scope PRs and determine the integration order from the repositories.
