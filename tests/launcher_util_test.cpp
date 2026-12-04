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

}  // namespace

int main() {
  TestKeyGuards();
  TestMacSteamCandidatesAndDispatch();
#ifndef _WIN32
  TestIsExecutableFile();
#endif

  if (g_failures > 0) {
    std::fprintf(stderr, "launcher_util_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("launcher_util_test: ok\n");
  return 0;
}
