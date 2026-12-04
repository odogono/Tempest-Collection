## Branching & PRs

All PRs and development work in this fork target the `macos` branch on `odogono/Tempest-Collection` (never `main`, and never `jedeyesniv-art/Tempest-Collection`).

## Commit messages

Follow the upstream repository's `<Area>: <summary>` style — do **not** use Conventional Commits (`feat:`, `fix:`, `chore:`, `docs:`, `refactor:`, `test:`, etc.).

- **Format:** `<Area>: <plain-English summary>`
- **Common areas:**
  - Games: `T81:`, `T2K:`, `T3K:`, `TxK:`
  - Launcher & UI: `Launcher:`, `Settings menus:`
  - macOS platform, packaging & release: `macOS:`
  - Docs & sync: `AGENTS.md:`, `README:`, `CLAUDE.md:`, `PLAN:`, `Upstream sync:`
- **PR titles:** Use the same `<Area>: <summary>` format for PR titles, since GitHub squash-merges use the PR title as the commit subject on `macos`.
- **Enforcement:** Enable the repo's `commit-msg` hook once per clone:
  ```sh
  git config core.hooksPath .githooks
  ```

## Agent skills

### Issue tracker

Issues are tracked in GitHub Issues on `odogono/Tempest-Collection` via the `gh` CLI (never `jedeyesniv-art/Tempest-Collection`). See `docs/agents/issue-tracker.md`.

### Triage labels

Uses the five default triage labels (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`). See `docs/agents/triage-labels.md`.

### Domain docs

Single-context layout (`GLOSSARY.md` and `docs/adr/` at the repo root, created lazily). See `docs/agents/domain.md`.
