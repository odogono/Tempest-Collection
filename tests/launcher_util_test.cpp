// launcher_util_test.cpp - unit tests for launcher keyboard modifier guards and macOS Steam shutdown dispatch.
#include "launcher_util.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

SDL_Event KeyEvent(Uint32 type, SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE, bool repeat = false) {
  SDL_Event e{};
  e.type = type;
  e.key.scancode = scancode;
  e.key.mod = mod;
  e.key.repeat = repeat;
  return e;
}

void TestKeyGuards() {
  Expect(!launcher_util::HasCommandModifier(SDL_KMOD_NONE), "no modifier is not a command modifier");
  Expect(!launcher_util::HasCommandModifier(SDL_KMOD_LSHIFT), "LShift is not a command modifier");
  Expect(!launcher_util::HasCommandModifier(SDL_KMOD_RSHIFT), "RShift is not a command modifier");
  Expect(!launcher_util::HasCommandModifier(SDL_KMOD_CAPS), "CapsLock is not a command modifier");
  Expect(!launcher_util::HasCommandModifier(SDL_KMOD_NUM), "NumLock is not a command modifier");

  Expect(launcher_util::HasCommandModifier(SDL_KMOD_LGUI), "LGUI is a command modifier");
  Expect(launcher_util::HasCommandModifier(SDL_KMOD_RGUI), "RGUI is a command modifier");
  Expect(launcher_util::HasCommandModifier(SDL_KMOD_LCTRL), "LCTRL is a command modifier");
  Expect(launcher_util::HasCommandModifier(SDL_KMOD_RCTRL), "RCTRL is a command modifier");
  Expect(launcher_util::HasCommandModifier(SDL_KMOD_LALT), "LALT is a command modifier");
  Expect(launcher_util::HasCommandModifier(SDL_KMOD_RALT), "RALT is a command modifier");

  Expect(launcher_util::IsPlainKeyDown(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_SPACE)),
         "plain Space key down is accepted");
  Expect(!launcher_util::IsPlainKeyDown(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_SPACE, SDL_KMOD_LGUI)),
         "Cmd+Space key down is rejected");
  Expect(!launcher_util::IsPlainKeyDown(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN, SDL_KMOD_LCTRL)),
         "Ctrl+Return key down is rejected");
  Expect(!launcher_util::IsPlainKeyDown(KeyEvent(SDL_EVENT_KEY_UP, SDL_SCANCODE_SPACE)),
         "key up is rejected by IsPlainKeyDown");

  SDL_Event quit{};
  quit.type = SDL_EVENT_QUIT;
  Expect(!launcher_util::IsPlainKeyDown(quit), "non-key event is rejected by IsPlainKeyDown");
  Expect(!launcher_util::IsSteamShortcutKey(quit), "non-key event is rejected by IsSteamShortcutKey");

  Expect(launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S)),
         "plain S triggers Steam shortcut");
  Expect(launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_LSHIFT)),
         "Shift+S triggers Steam shortcut");
  Expect(launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_CAPS)),
         "CapsLock+S triggers Steam shortcut");

  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_LGUI)),
         "LCmd+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_RGUI)),
         "RCmd+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_LCTRL)),
         "LCtrl+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_RCTRL)),
         "RCtrl+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_LALT)),
         "LAlt+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_RALT)),
         "RAlt+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(
             KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, static_cast<SDL_Keymod>(SDL_KMOD_LGUI | SDL_KMOD_LSHIFT))),
         "Cmd+Shift+S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S, SDL_KMOD_NONE, true)),
         "repeated S does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_UP, SDL_SCANCODE_S)),
         "S key up does not trigger Steam shortcut");
  Expect(!launcher_util::IsSteamShortcutKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A)),
         "other key does not trigger Steam shortcut");
}

void TestMacSteamCandidatesAndDispatch() {
  const fs::path home("/Users/tester");
  const auto cands = launcher_util::MacSteamBinaryCandidates(home);
  Expect(cands.size() == 3, "MacSteamBinaryCandidates returns 3 paths when HOME is set");
  if (cands.size() == 3) {
    Expect(cands[0] == fs::path("/Users/tester/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steam_osx"),
           "first candidate is runtime Steam.AppBundle steam_osx");
    Expect(cands[1] == fs::path("/Applications/Steam.app/Contents/MacOS/steam_osx"),
           "second candidate is /Applications/Steam.app steam_osx");
    Expect(cands[2] == fs::path("/Users/tester/Applications/Steam.app/Contents/MacOS/steam_osx"),
           "third candidate is ~/Applications/Steam.app steam_osx");
  }
  for (const auto& c : cands) {
    Expect(c.string().find("osascript") == std::string::npos, "candidates never include osascript");
  }

  const auto no_home_cands = launcher_util::MacSteamBinaryCandidates({});
  Expect(no_home_cands.size() == 1 &&
             no_home_cands[0] == fs::path("/Applications/Steam.app/Contents/MacOS/steam_osx"),
         "empty HOME still probes /Applications/Steam.app steam_osx");

  // 1. All candidates present: stops after first successful spawn.
  {
    std::vector<fs::path> spawned;
    const bool ok = launcher_util::QuitMacSteamWith(
        cands,
        [](const fs::path&) { return true; },
        [&](const fs::path& p) {
          spawned.push_back(p);
          return true;
        });
    Expect(ok, "QuitMacSteamWith succeeds when first candidate spawns");
    Expect(spawned.size() == 1 && spawned[0] == cands[0],
           "QuitMacSteamWith spawns only the runtime bundle candidate first");
  }

  // 2. Runtime bundle missing: falls back to /Applications/Steam.app.
  {
    std::vector<fs::path> spawned;
    const bool ok = launcher_util::QuitMacSteamWith(
        cands,
        [&](const fs::path& p) { return p == cands[1] || p == cands[2]; },
        [&](const fs::path& p) {
          spawned.push_back(p);
          return true;
        });
    Expect(ok, "QuitMacSteamWith succeeds with /Applications fallback");
    Expect(spawned.size() == 1 && spawned[0] == cands[1],
           "QuitMacSteamWith picks /Applications/Steam.app when runtime bundle is missing");
  }

  // 3. Earlier candidate exists but fails to spawn: falls through to next candidate.
  {
    std::vector<fs::path> spawned;
    const bool ok = launcher_util::QuitMacSteamWith(
        cands,
        [](const fs::path&) { return true; },
        [&](const fs::path& p) {
          spawned.push_back(p);
          return p == cands[2];
        });
    Expect(ok, "QuitMacSteamWith succeeds after spawn failure fallthrough");
    Expect(spawned.size() == 3 && spawned[0] == cands[0] && spawned[1] == cands[1] && spawned[2] == cands[2],
           "QuitMacSteamWith tries all candidates in order on spawn failure");
  }

  // 4. No candidates executable: returns false without spawning anything.
  {
    int spawn_calls = 0;
    const bool ok = launcher_util::QuitMacSteamWith(
        cands,
        [](const fs::path&) { return false; },
        [&](const fs::path&) {
          ++spawn_calls;
          return true;
        });
    Expect(!ok, "QuitMacSteamWith returns false when no candidate is executable");
    Expect(spawn_calls == 0, "QuitMacSteamWith does not spawn when no candidate is executable");
  }
}

#ifndef _WIN32
void TestIsExecutableFile() {
  std::error_code ec;
  const fs::path tmp =
      fs::temp_directory_path(ec) / ("tempest_launcher_util_test_" + std::to_string(::getpid()));
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  const fs::path missing = tmp / "missing";
  const fs::path dir = tmp / "subdir";
  const fs::path non_exec = tmp / "non_exec";
  const fs::path exec_file = tmp / "exec_file";
  fs::create_directories(dir, ec);
  {
    std::ofstream f(non_exec);
    f << "#!/bin/sh\n";
  }
  ::chmod(non_exec.c_str(), 0644);
  {
    std::ofstream f(exec_file);
    f << "#!/bin/sh\n";
  }
  ::chmod(exec_file.c_str(), 0755);

  Expect(!launcher_util::IsExecutableFile(missing), "missing file is not executable");
  Expect(!launcher_util::IsExecutableFile(dir), "directory is not an executable regular file");
  Expect(!launcher_util::IsExecutableFile(non_exec), "0644 file is not executable");
  Expect(launcher_util::IsExecutableFile(exec_file), "0755 regular file is executable");

  fs::remove_all(tmp, ec);
}
#endif

void TestRevealTargetsAndOpenDirectory() {
  const fs::path game_dir("/tmp/active/game");
  const fs::path fw_dir("/tmp/active/vita_firmware");
  const fs::path pkg_dir("/tmp/portable/game");
  const fs::path vit_dir("/tmp/vitamin/game");

  // TxK ready: no reveal target.
  Expect(launcher_util::ResolveTxkRevealTarget(true, true, {}, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::None, {}},
         "ready TxK has no reveal target");

  // Missing game only -> active game dir.
  Expect(launcher_util::ResolveTxkRevealTarget(false, true, {}, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::GameFolder, game_dir},
         "TxK missing game reveals active game folder");

  // Missing firmware only -> active firmware dir.
  Expect(launcher_util::ResolveTxkRevealTarget(true, false, {}, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::FirmwareFolder, fw_dir},
         "TxK missing Vita Firmware reveals active firmware folder");

  // Missing both game and firmware -> guided step 1 reveals active game dir.
  Expect(launcher_util::ResolveTxkRevealTarget(false, false, {}, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::GameFolder, game_dir},
         "TxK missing both game and firmware reveals game folder first");

  // PSN Package missing licence -> reveals package's own parent dir.
  Expect(launcher_util::ResolveTxkRevealTarget(false, false, pkg_dir, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::GameFolder, pkg_dir},
         "TxK licence needed reveals .pkg parent folder");

  // Vitamin dump -> reveals dump's parent dir (or active_game_dir fallback if empty).
  Expect(launcher_util::ResolveTxkRevealTarget(false, true, {}, vit_dir, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::GameFolder, vit_dir},
         "TxK Vitamin dump reveals dump parent folder");
  Expect(launcher_util::ResolveTxkRevealTarget(false, true, {}, {}, game_dir, fw_dir) ==
             launcher_util::RevealTarget{launcher_util::RevealKind::GameFolder, game_dir},
         "TxK Vitamin dump with empty parent falls back to active game folder");

  Expect(std::string(launcher_util::RevealActionHint(launcher_util::RevealKind::GameFolder)) == "OPEN GAME FOLDER",
         "game folder reveal action hint");
  Expect(std::string(launcher_util::RevealActionHint(launcher_util::RevealKind::FirmwareFolder)) ==
             "OPEN FIRMWARE FOLDER",
         "firmware folder reveal action hint");
  Expect(std::string(launcher_util::RevealActionHint(launcher_util::RevealKind::None)).empty(),
         "no reveal action hint for None");
  Expect(!launcher_util::OpeningFolderMessage(launcher_util::RevealKind::GameFolder).empty(),
         "opening game folder message is non-empty");
  Expect(launcher_util::OpenFolderErrorMessage(launcher_util::RevealKind::FirmwareFolder, "denied") ==
             "Could not open Vita firmware folder: denied",
         "error message formats firmware folder failure");

  // EnsureAndOpenDirectory creates missing directories before invoking callback.
  std::error_code ec;
  const fs::path tmp =
      fs::temp_directory_path(ec) / ("tempest_launcher_util_open_" + std::to_string(SDL_GetTicksNS()));
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  {
    const fs::path nested = tmp / "new_parent" / "game";
    fs::path opened;
    std::string err;
    const bool ok = launcher_util::EnsureAndOpenDirectory(
        nested,
        [&](const fs::path& target, std::string*) {
          opened = target;
          return true;
        },
        &err);
    Expect(ok, "EnsureAndOpenDirectory succeeds for missing nested dir");
    Expect(fs::is_directory(nested, ec), "EnsureAndOpenDirectory created missing nested dir");
    Expect(opened == nested, "EnsureAndOpenDirectory passed created dir to opener");
  }

  {
    int calls = 0;
    std::string err;
    const bool ok = launcher_util::EnsureAndOpenDirectory(
        fs::path{},
        [&](const fs::path&, std::string*) {
          ++calls;
          return true;
        },
        &err);
    Expect(!ok && calls == 0 && !err.empty(), "EnsureAndOpenDirectory rejects empty path without calling opener");
  }

  {
    const fs::path regular_file = tmp / "not_a_dir";
    {
      std::ofstream f(regular_file);
      f << "x";
    }
    int calls = 0;
    std::string err;
    const bool ok = launcher_util::EnsureAndOpenDirectory(
        regular_file,
        [&](const fs::path&, std::string*) {
          ++calls;
          return true;
        },
        &err);
    Expect(!ok && calls == 0 && !err.empty(), "EnsureAndOpenDirectory rejects regular file without calling opener");
  }

  {
    const fs::path ok_dir = tmp / "existing";
    fs::create_directories(ok_dir, ec);
    std::string err;
    const bool ok = launcher_util::EnsureAndOpenDirectory(
        ok_dir,
        [](const fs::path&, std::string* open_err) {
          if (open_err) *open_err = "spawn failed";
          return false;
        },
        &err);
    Expect(!ok && err == "spawn failed", "EnsureAndOpenDirectory propagates opener failure and message");
  }

  fs::remove_all(tmp, ec);
}

void TestFocusRescanGuardsAndStatusDiff() {
  Expect(launcher_util::ShouldRescanOnFocusGain(false, false, false), "rescan allowed when launcher is idle");
  Expect(!launcher_util::ShouldRescanOnFocusGain(true, false, false), "rescan skipped while child process is active");
  Expect(!launcher_util::ShouldRescanOnFocusGain(false, true, false), "rescan skipped during T3K prompt or job");
  Expect(!launcher_util::ShouldRescanOnFocusGain(false, false, true), "rescan skipped during launch warp");

  const std::vector<launcher_util::GameStatusSnapshot> before = {
      {"t81", "game files needed", false, launcher_util::RevealKind::GameFolder, "/g"},
      {"txk", "game files needed", false, launcher_util::RevealKind::GameFolder, "/g"},
  };
  Expect(!launcher_util::GameStatusesChanged(before, before), "identical snapshots report no change");

  // Dropping ROM makes t81 ready.
  auto after_ready = before;
  after_ready[0].status.clear();
  after_ready[0].reveal_kind = launcher_util::RevealKind::None;
  after_ready[0].reveal_dir.clear();
  Expect(launcher_util::GameStatusesChanged(before, after_ready), "readiness transition reports change");

  // Dropping TxK game while Vita Firmware is still missing keeps status string identical but changes reveal kind.
  auto after_txk_step1 = before;
  after_txk_step1[1].reveal_kind = launcher_util::RevealKind::FirmwareFolder;
  after_txk_step1[1].reveal_dir = "/fw";
  Expect(launcher_util::GameStatusesChanged(before, after_txk_step1),
         "TxK step-1 transition (game -> firmware reveal) reports change");

  // hide_missing unhiding a newly ready game changes entry list length.
  std::vector<launcher_util::GameStatusSnapshot> shorter = {before[0]};
  Expect(launcher_util::GameStatusesChanged(before, shorter), "changed visible entry count reports change");
}

}  // namespace

int main() {
  TestKeyGuards();
  TestMacSteamCandidatesAndDispatch();
#ifndef _WIN32
  TestIsExecutableFile();
#endif
  TestRevealTargetsAndOpenDirectory();
  TestFocusRescanGuardsAndStatusDiff();

  if (g_failures > 0) {
    std::fprintf(stderr, "launcher_util_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("launcher_util_test: ok\n");
  return 0;
}
