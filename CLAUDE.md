# Tempest Collection on PC (started as "Llamasoft on the Jaguar - Tempest 2000")

Owner's project, started 2026-11-08 (same toolchain and spirit as Llamasoft on the ST, C:\LlamatronRecomp). Goal: the
best version of each game - sharp high-res graphics, high frame rates, Xbox-pad stick controls, QoL; all modes
first-class. Since 2026-11-13 a COLLECTION, all six started from one launcher (build\tempest.exe =
TempestCollection.exe): Tempest (1981 arcade, MAME core), Tempest 2000 (Jaguar, Virtual Jaguar core + our native
renderer), Tempest 3000 (Nuon: Frogacuda's native reconstruction + our GPU renderer), Space Giraffe and Tempest 4000
(the player's own PC copies, patched by small helper DLLs), TxK (PS Vita, Vita3K core).

**Details live elsewhere:** NOTES.md = every feature's findings, measurements, test switches and history (moved out
of this file 2026-11-27; search it before re-deriving anything). PLAN.md = the to-do list and plans ("Native T3K:
next", "Collection status and open items", "Ideas from Frogacuda's native T3K"). REMASTER.md = the T2K renderer.

## Rules
- PUBLIC repo: https://github.com/jedeyesniv-art/Tempest-Collection (origin, main; release v1.0.0). PUSH AND RELEASES
  ONLY WHEN THE OWNER ASKS. Commits use the GitHub no-reply email.
- Never in git or a release: game images / ROMs / BIOS / Vita firmware / save states / owner userdata / dist\ / art\
  source pictures. Jeff Minter has blessed work on these games: game-CODE reconstructions (native T3K) may go in the
  repo; game data never. The Nuance core stays built WITHOUT AOT (the AOT modules are translated game code).
  ONE EXCEPTION (owner, 2026-12-04): the RELEASE ships TxK's 2015 PC beta (`TxK VR Demo\`: the free Jan 2015 demo +
  Frogacuda's TxKLauncher, his gift; his repo carries both) - never in git; the release check allows only that folder,
  as installed (demo hash checked, no uninstall.exe / play files). Credit Frogacuda for it; the launcher links his repo.
- Credit native T3K to **Frogacuda** (never his real name), linking https://github.com/Frogacuda/OpenMinotaur.
- Sources are in the main repo: vendored cores (third_party/virtualjaguar, NuanceResurrection; changes committed here);
  MAME + Vita3K are fetched git clones with our commits as third_party/patches/<core>/*.patch - re-export after a
  new commit in them (package_collection.ps1 warns). Never split cores into separate fork repos (owner was criticised).
- Scripted runs ALWAYS use --userdata=logs\... (never the owner's saves). THE LAUNCHER HAS NO --userdata: it always uses
  the userdata\ beside itself - from the play folder only --shot / LAUNCHER_DRY_URL=1, never a real game start
  (2026-12-04: one started the PC beta in the owner's userdata; cleaned up). Owner bug reports with a save state: copy it
  into logs\ first and test from the copy.
- OWNER'S PLAY FOLDER: C:\JohnGames\TempestCollection (hooked to Steam, played most; the owner copies it to the Deck).
  "Refresh / update the play copy" = copy the changed exes / DLLs from build\ (tempest.exe -> TempestCollection.exe)
  with a dated .bak of each replaced file; NEVER touch its userdata; then a quick run from it with --userdata=logs\...
  dist\TempestCollection is only packaging output.
- Defender 2000 moved to C:\LlamatronRecomp (2026-11-22; D2K.md there). Core fixes in virtualjaguar may belong there too.

## Working here (pitfalls that cost time)
- Python edit scripts: write them with the Write tool and run `python -I <file>` (bash heredocs mangle backslashes).
  README.md is not pure UTF-8 (a cp1252 dash): edit it as latin-1 with newline=''.
- From bash give exes forward-slash paths; check file times when a fix "shows no change" (stale screenshots).
- The exes are GUI programs: capture their stdout with PowerShell Start-Process -RedirectStandardOutput (a plain `>`
  gets nothing). Time a single run before starting a batch; put a timeout on every run; give status in long loops, and
  after 2-3 failed guesses build a measurement instead.
- Ask before spawning subagents (token cost). Window-only bugs hide from headless shots (the owner's real screenshots:
  Videos\Captures).

## Layout (details: NOTES.md "Collection, launcher and build")
- src/launcher.cpp (+ launcher_view / launcher_sound / steam_shortcut / t3k_compress): the launcher. Settings in
  userdata\launcher_settings.txt (Back opens its menu).
- src/main.cpp + host.cpp + t2k*.cpp: t2k.exe (libretro host for Virtual Jaguar, remaster renderer, stick hook).
- src/t3k_main.cpp + src/t3k_runtime/ (game/ = T3K's code reconstructed, original addresses in comments;
  native_live_host.h = the frame loop, input, nudge assist) + t3k_native.cpp (GPU renderer) + t3k_menu.cpp: t3k.exe.
- src/lr_host.cpp: libretro host for DLL cores (t81.exe = MAME tempest_libretro.dll, txk.exe = vita3k_libretro.dll).
- src/sg/d3d9_proxy.cpp, src/t4k/xinput_proxy.cpp: the Space Giraffe / Tempest 4000 helpers (32-bit DLLs).
- Shared: src/menu.cpp (every program's settings menu; a game registers its page), pixfont, crt, controls (remapping),
  settings, volume (even loudness), runlog (--from-launcher logs to userdata\logs\<game>.log).
- third_party/: virtualjaguar, NuanceResurrection (vendored), mame-libretro, vita3k-libretro (clones), SDL 3.4.16,
  libsndfile, strawberry (portable Perl + MinGW for the core builds). reference/tempest2k = mwenge's T2K source.
- Game files (never in git): `Tempest 2000 (1994).jag`, Nuance_067\Tempest 3000.nuz (compressed disc; .iso also read),
  tempest.zip (MAME, merged set), game\PCSB00494 (TxK), vita_firmware\.

## Build / test
- `build.bat` (clang + Ninja in the VS 18 env) -> build\ (tempest.exe, t2k.exe, t3k.exe, t81.exe, txk.exe + tests).
  Cores: tools\build_nuance.bat, tools\build_vita3k.bat, tools/build_mame.sh, tools\build_sg_helper.bat,
  tools\build_t4k_helper.bat, tools\build_txkpc_helper.bat (TxK PC beta menu DLL, 32-bit); shaders: tools/build_shaders.py (HLSL -> src/shaders/*.dxil.h).
- `ctest` in build\ (5 T3K tests; t3k_disc_warm needs the .nuz, skips without). SMOKE TEST before packaging: `python -I tools/smoke_test.py [--only ...] [--dist]`
  (~1 min; logs/smoke/sheet.png). Its "t3k play" can read 9.8% lit vs its 10% rule on a normal play picture.
- T2K headless: `build\t2k.exe "Tempest 2000 (1994).jag" --headless --frames=N --shot=F:f.bmp --press=F:btn[:len]
  --userdata=logs\ud` (--set=remaster=0 for full pictures). T3K: no headless mode - `t3k.exe --check
  --fine-check-limit=N` plays a scripted game in a small window (~35 s per 600); --menu=all, --winshot=N:f.bmp.
  Launcher: --select=N --press-start --shot=f.bmp, LAUNCHER_DRY_URL=1 (prints what it would start).
- Packaging: tools\package_collection.ps1 [-SkipBuild] -> dist\TempestCollection (the full play folder, never publish);
  -Release -> dist\release + dist\TempestCollection-<date>.zip (no game files; ends with a check that refuses them).

## Where we are (2026-12-06)
- 2026-12-06 (night): **v1.6.5 released** (latest): sound fixes. T2K: the real-time queue ran dry every few seconds
  (crackle; a Mac / CrossOver player's report) - src/audio_pace.cpp keeps a 30 ms cushion by nudging playback speed
  (owner: "remarkably better"); T3K: same cushion + each music track's opening read decoded ahead in the background
  (the level-start gap; byte-identical, ctest t3k_disc_warm). T2K spawn dots default 2.5 (owner). NOTES.md "T2K sound
  underruns", "T3K level-start sound gap". Play folder t2k.exe + t3k.exe refreshed (.2026-12-06c.bak). Native T2K
  reassessed (25-40 sessions; benefits arrive late): waiting on the owner's Deck capture (NOTES.md "WHERE THE TIME
  GOES"). mwenge's book: memory tempest-vs-tempest-book (samtab sound table pp. 302-305).
- 2026-12-06 (evening): **v1.6.4 released**: T2K bonus round "up/down locks up" report = the original game's height limit (pushing past
  +-40 stops you; arrows / coasting go further). Owner + player then chose a setting: GAME > "Bonus round height"
  Original (default) / Full range (+-120; measured). Also fixed: 7-8 lives pulled the warp pyramids to mid-screen
  in wide windows (HUD corners grouped per row band); the bonus round's ceiling / ground is a ribbon with edges as
  the original again (was a wide repeating layer; REMASTER.md Step 14). Owner tested by hand
  ("works well"); play folder t2k.exe refreshed (.2026-12-06b.bak).
  NOTES.md "T2K bonus round height", "T2K HUD corners".
- 2026-12-06 (afternoon): **v1.6.3 released**: TxK PC beta VR with a PSVR2 via SteamVR (sRGB-only swap
  chains: the launcher retries with Frogacuda's TXK_OPENXR_SRGB=1 and remembers it, userdata\txk_pc_vr.txt) +
  PlayStation pads in VR (helper g_vr_pads; owner tested the DualSense on that path with TXKPC_TEST_VR=1). NOTES.md
  "VR WITH A PSVR2" / "VR PADS". The player's own retest of v1.6.3 not in yet. Maybe tell Frogacuda (issue on his repo).
  Play folder launcher + txkpc helper refreshed (.2026-12-06.bak).
- 2026-12-06: **v1.6.2 released**: T2K spinner / mouse controls with the pad (NOTES.md "T2K spinner /
  mouse"; owner tested with a mouse); T3K NOSDAFLOSSIE (level 129) password no longer stops the game (NOTES.md
  "T3K NOSDAFLOSSIE crash"; owner tested). Play folder t2k.exe + t3k.exe refreshed (.2026-12-06.bak).
- 2026-12-05: **v1.6.1 released**: T3K sound no longer stays late after a freeze (queued audio capped at
  100 ms; a player at levels 70-80; NOTES.md "T3K audio late after a freeze"); TxK PC beta player name + level select
  only levels reached. Space Giraffe report (#17, Windows 11, fresh install): likely the DirectX 9 first-run setup
  (d3dx9_40.dll) hidden behind the launcher - waiting on the player; the launch option is Deck-only. Play folder
  t3k.exe refreshed.
- 2026-12-04 (evening): **v1.6.0 released**: **keyboard bindings in every collection game** (CONTROLS >
  Keyboard; controls:: keys + test switch CONTROLS_TEST_KEYS; NOTES.md "Keyboard bindings"); TxK PC beta camera (NOTES.md
  "TXK PC BETA CAMERA" .. "HOLD"): PS Vita camera (the demo's -0.2 eye offset out), FOV 35-80 (default 40, owner's) also
  on the d-pad in play, claw kept 5% from the edges (soft, gliding), HUD 10% from the edges at any FOV, hold = the
  game's LT (its LB is a second Start). Owner tests camera feel on level 5 by hand. Play folder refreshed.
- 2026-12-04: **v1.5.0 released**: **TxK 2015 PC beta** (Frogacuda's gift, SHIPPED in the release; NOTES.md
  "TxK 2015 PC beta" and after): the Jan 2015 TxK VR demo + his TxKLauncher in `TxK VR Demo\` (gitignored), UP / DOWN
  on TxK (PC BETA; PC BETA VR with an OpenXR runtime - untested). Our helper (src\txkpc, xinput1_3.dll): menu on Back
  (its Back on LB), bindings, volume, save states with music (arena.h), camera follow, PlayStation pads, Steam Input
  (import -> internal function), Deck (Wine AppDefaults DllOverrides). Own tile art (txk_pc.png), credit line + X opens
  his repo. Also: T81 spinner only reversed in play, Tempest Tubes on the launcher tile; SG / T4K own copies under
  Proton via registry. Play folder refreshed. Untested: VR, a state loaded after a reboot.
- 2026-12-03: **v1.4.2 released**: TxK performance (surface sync off, GPU present, --perf; NOTES.md "TxK
  performance"), no shader notice, Vulkan held; arcade Tempest spinner direction; T3K pad buttons in Mouse mode,
  Aspect ratio Auto (default) + 16:10; held-button lag report not reproduced (T3K_HOLD_BUTTONS). Play folder
  refreshed (5 exes, .2026-12-03.bak).
- 2026-12-02: **v1.4.1 released**: TxK fixes from a player's v1.4.0 report (NOTES.md "TxK prompts follow
  the bindings; junk score rows"): prompts follow bindings + PlayStation names L1 / L2 / R2, core patch 0007 (no junk
  ranking rows), save repair + rename on name change, no default name. Play folder refreshed (txk.exe +
  vita3k_libretro.dll, .bak kept). Wait for the player's report.
- 2026-12-01: **v1.4.0 released**: T3K save states at 120 Hz (archive v2; NOTES.md "T3K save states at 120
  Hz"), remembered furthest level + Start level setting, Invulnerable cheat, the bonus round ending at once fixed; T2K
  bonus round "Excellent" shown, enemy spawn dots setting, renderer audit (NOTES.md "AUDIT 2026-12-01"); TxK button
  prompts toggle + player name. Play folder refreshed + cleaned (no .bak left). Next big idea: VLM-1 mode (PLAN.md).
- 2026-11-30: **v1.3.3 released**: skips macOS "._" files beside the game files (a player's Deck: T2K red
  screen; NOTES.md "macOS ._ files") + T3K mouse / trackpad with the pad; play folder refreshed. Wait for his report.
- 2026-11-29: **v1.3.2 released** (v1.3.1 earlier the same day): T3K Camera view "Close" (LB; NOTES.md "T3K camera
  view"), owner: "love it"; play folder refreshed. Next camera step: Follow (PLAN.md "Native T3K: next").
- 2026-11-28: **v1.3.0 released** (native T3K on main, pushed). Native T3K = Frogacuda's reconstruction (initial 2026-11-25,
  stable checkpoint 2026-11-26, final revision R3 2026-11-27; as received = local branches frog-stable / frog-r3). R3
  fixed the leftover web and the bonus rounds (owner tested). His work is finished; T3K is ours from here.
- Done 2026-11-27: T3K nudge assist (a tap = one lane, hold 0.08 s to sweep; owner: "perfect"); the launcher runs
  Space Giraffe / Tempest 4000 copies from outside Steam (Amazon / GOG; untested with a real copy - wait for reports).
- Next (PLAN.md "Native T3K: next"): general performance; the Deck still to update.
