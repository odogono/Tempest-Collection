# Upstream Sync Procedure

Upstream lives at `upstream/main` (`jedeyesniv-art/Tempest-Collection`). In this fork (`odogono/Tempest-Collection`):
- `main` is a clean fast-forward mirror of `upstream/main`.
- `macos` carries the macOS port and fork docs (`AGENTS.md`, `GLOSSARY.md`, `docs/agents/`, `docs/adr/`).

## Steps

1. **Fetch and fast-forward `main` + tags:**
   ```sh
   git fetch upstream --tags
   git push origin upstream/main:refs/heads/main
   git push origin --tags
   ```
2. **Branch from `origin/macos` and merge `upstream/main`:**
   ```sh
   git checkout -b chore/sync-upstream-vX.Y.Z origin/macos
   git merge upstream/main
   ```
   - Keep `CLAUDE.md`, `NOTES.md`, and `PLAN.md` aligned with `upstream/main`.
   - Keep Windows/Steam Deck-only features (such as TxK 2015 PC beta) guarded under `#ifdef _WIN32` and documented accurately in `README.md`.
3. **Update `VERSION`:** Bump root `VERSION` to match the synced upstream release (`X.Y.Z`).
4. **Check `third_party/patches/`:**
   - If upstream added a patch that collides with a fork patch number, renumber the fork patch cleanly using `git format-patch` from the patched checkout — never hand-edit patch headers, commit hashes, or `index` lines.
   - Verify patch application (`git am --check`) and rebuild affected cores (`tools/build_mame.sh` / `tools/build_vita3k.sh`) when core patches change.
5. **Verify locally:**
   ```sh
   python3 tools/check_repo_hygiene.py
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j
   ctest --test-dir build --output-on-failure -j
   ```
6. **Open PR targeting `macos` with title `Upstream sync: ...` and merge with a merge commit:**
   - Use **Create a merge commit** (not squash-merge) so `git merge-base upstream/main origin/macos` advances to the synced upstream commit and future syncs do not replay old conflicts.
