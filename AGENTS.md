## Fork scope and doc ownership

This fork (`odogono/Tempest-Collection`, default branch `macos`) maintains the native macOS Apple Silicon port of Tempest Collection.

- `AGENTS.md`, `GLOSSARY.md`, `docs/agents/`, and `docs/adr/` are the authoritative docs for this fork.
- `CLAUDE.md`, `NOTES.md`, and `PLAN.md` belong to upstream Windows/Steam Deck (`jedeyesniv-art/Tempest-Collection`). Keep them untouched on `macos` to avoid upstream-sync merge conflicts, and follow `AGENTS.md` whenever `CLAUDE.md` conflicts with fork workflow.

## Branching & PRs

All PRs and development work target `macos` on `odogono/Tempest-Collection` (never `main`, which mirrors `upstream/main`, and never `jedeyesniv-art/Tempest-Collection`).

- **Feature/fix PRs:** Squash-merge into `macos` using a `<Area>: <summary>` PR title (GitHub uses the PR title as the squash commit subject).
- **Upstream sync PRs (`Upstream sync:`):** Merge into `macos` with a **merge commit** (not squash) so `git merge-base upstream/main origin/macos` advances cleanly.

## Commit messages

Follow the upstream `<Area>: <plain-English summary>` style (not Conventional Commits `feat:`, `fix:`, `chore:`, `docs:`, etc.).

- **Common areas:** `T81:`, `T2K:`, `T3K:`, `TxK:`, `Launcher:`, `Settings menus:`, `macOS:`, `AGENTS.md:`, `README:`, `Upstream sync:`
- **Enforcement:** Enable the repo's `commit-msg` hook once per clone:
  ```sh
  git config core.hooksPath .githooks
  ```

## Navigation

- **Building, testing, packaging, or reusing prebuilt cores on macOS:** read [`docs/agents/macos-build.md`](docs/agents/macos-build.md).
- **Syncing upstream commits into `main` and `macos`:** read [`docs/agents/upstream-sync.md`](docs/agents/upstream-sync.md).
- **Locating game entrypoints, macOS platform modules, or game-file discovery owners:** read [`docs/agents/codebase-map.md`](docs/agents/codebase-map.md).
- **Editing macOS SDL3 window/dialog/path/lifecycle code or launcher game-file discovery:** read [`docs/agents/macos-gotchas.md`](docs/agents/macos-gotchas.md).
- **Issue tracker (GitHub Issues on `odogono/Tempest-Collection` via `gh`):** read [`docs/agents/issue-tracker.md`](docs/agents/issue-tracker.md).
- **Triage labels (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`):** read [`docs/agents/triage-labels.md`](docs/agents/triage-labels.md).
- **Domain docs (`GLOSSARY.md` and `docs/adr/`):** read [`docs/agents/domain.md`](docs/agents/domain.md).
