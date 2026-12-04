// tempest_launcher_smoke_test.cpp - end-to-end smoke test of the macOS/POSIX launcher binary:
//   1. --select=N --press-start --shot=... with LAUNCHER_DRY_URL=1 on a ready native game (t2k)
//   2. Windows-only title (Space Giraffe) refuses launch cleanly without steam:// or .exe lookups
//   3. Real child process spawn (--autostart=0) forwarding --from-launcher and --userdata=, waiting, and returning
//   4. --steam-button against an isolated LAUNCHER_STEAM_ROOT writing shortcuts.vdf + grid art
//   5. Non-zero and signal child exits report accurate status + fresh run log pointers (and ignore stale logs)
//   6. SIGTERM to the launcher while a child game is running terminates the child cleanly without leaving an orphan
#include <SDL3/SDL.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <signal.h>
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void WriteText(const fs::path& p, const std::string& s) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(s.data(), std::streamsize(s.size()));
}

std::string ReadText(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), {});
}

struct RunResult {
  int exit_code = -1;
  bool timed_out = false;
  std::string stderr_text;
};

SDL_Environment* CreateCleanChildEnv(const std::vector<std::pair<std::string, std::string>>& env) {
  SDL_Environment* child_env = SDL_CreateEnvironment(true);
  // Clear launcher test vars so outer environment cannot leak in.
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_DRY_URL");
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_STEAM_ROOT");
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_STEAM_NOT_RUNNING");
  SDL_UnsetEnvironmentVariable(child_env, "TXK_GAME");
  SDL_UnsetEnvironmentVariable(child_env, "TXK_FIRMWARE");
  for (const auto& [k, v] : env) SDL_SetEnvironmentVariable(child_env, k.c_str(), v.c_str(), true);
  return child_env;
}

RunResult RunProcess(const std::vector<std::string>& argv, const std::vector<std::pair<std::string, std::string>>& env,
                     int timeout_sec = 15) {
  RunResult res;
  SDL_PropertiesID props = SDL_CreateProperties();
  std::vector<const char*> cargs;
  cargs.reserve(argv.size() + 1);
  for (const auto& a : argv) cargs.push_back(a.c_str());
  cargs.push_back(nullptr);
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(cargs.data()));
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);

  SDL_Environment* child_env = CreateCleanChildEnv(env);
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, child_env);

  SDL_Process* proc = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  SDL_DestroyEnvironment(child_env);
  if (!proc) return res;

  SDL_IOStream* out = SDL_GetProcessOutput(proc);
  auto drain = [&] {
    if (!out) return;
    char buf[1024];
    for (;;) {
      const size_t n = SDL_ReadIO(out, buf, sizeof buf);
      if (n > 0) {
        res.stderr_text.append(buf, n);
        continue;
      }
      break;
    }
  };

  int code = -1;
  bool exited = false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
  while (std::chrono::steady_clock::now() < deadline) {
    drain();
    if (SDL_WaitProcess(proc, false, &code)) {
      exited = true;
      break;
    }
    SDL_Delay(20);
  }
  if (!exited) {
    res.timed_out = true;
    SDL_KillProcess(proc, false);
    const auto grace = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < grace) {
      drain();
      if (SDL_WaitProcess(proc, false, &code)) {
        exited = true;
        break;
      }
      SDL_Delay(20);
    }
    if (!exited) {
      SDL_KillProcess(proc, true);
      SDL_WaitProcess(proc, true, &code);
    }
  }
  drain();
  SDL_DestroyProcess(proc);
  res.exit_code = (!res.timed_out && exited) ? code : -1;
  return res;
}

bool ValidLitBmp(const fs::path& p) {
  SDL_Surface* s = SDL_LoadBMP(p.string().c_str());
  if (!s) return false;
  SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(s);
  if (!rgba) return false;
  int lit = 0;
  const int total = rgba->w * rgba->h;
  for (int y = 0; y < rgba->h; ++y) {
    const uint8_t* row = static_cast<const uint8_t*>(rgba->pixels) + y * rgba->pitch;
    for (int x = 0; x < rgba->w; ++x) {
      if (row[x * 4] > 16 || row[x * 4 + 1] > 16 || row[x * 4 + 2] > 16) ++lit;
    }
  }
  SDL_DestroySurface(rgba);
  return total > 0 && (double(lit) / double(total)) > 0.02;
}

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tempest_launcher_smoke_" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <tempest-bin> <repo-root>\n", argv[0]);
    return 2;
  }
#ifdef _WIN32
  std::fprintf(stdout, "tempest_launcher_smoke_test: skipping POSIX shell stub test on Windows\n");
  return 77;
#else
  const fs::path launcher_src(argv[1]);
  const fs::path repo_root(argv[2]);
  TempDir tmp;

  // Stage a self-contained folder with a copy of `tempest` so SDL_GetBasePath() points inside tmp.
  const fs::path stage = tmp.path / "stage";
  fs::create_directories(stage / "game");
  const fs::path staged_launcher = stage / "tempest";
  fs::copy_file(launcher_src, staged_launcher);
  chmod(staged_launcher.c_str(), 0755);

  if (fs::exists(repo_root / "art" / "panels"))
    fs::create_directory_symlink(repo_root / "art" / "panels", stage / "art");
  if (fs::exists(repo_root / "art" / "steam"))
    fs::create_directory_symlink(repo_root / "art" / "steam", stage / "steam_art");

  // Create stub t81 and t2k executables + dummy game files so both are "ready".
  const fs::path child_args_file = tmp.path / "child_args.txt";
  const fs::path stub_t81 = stage / "t81";
  WriteText(stub_t81, "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"" + child_args_file.string() + "\"\nexit 0\n");
  chmod(stub_t81.c_str(), 0755);
  WriteText(stage / "game" / "tempest.zip", "dummy");

  const fs::path stub_t2k = stage / "t2k";
  WriteText(stub_t2k, "#!/bin/sh\nexit 0\n");
  chmod(stub_t2k.c_str(), 0755);
  WriteText(stage / "game" / "Tempest 2000.jag", "dummy");

  // 1. --select=1 (t2k) --press-start --shot=... with LAUNCHER_DRY_URL=1
  const fs::path ud_dry = tmp.path / "ud_dry";
  const fs::path shot_t2k = tmp.path / "shot_t2k.bmp";
  const RunResult dry_t2k = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_dry.string(), "--winsize=640x360", "--select=1", "--press-start",
       "--shot=" + shot_t2k.string()},
      {{"LAUNCHER_DRY_URL", "1"}});
  if (dry_t2k.exit_code != 0 &&
      (dry_t2k.stderr_text.find("window:") != std::string::npos ||
       dry_t2k.stderr_text.find("SDL_Init:") != std::string::npos)) {
    std::fprintf(stdout, "tempest_launcher_smoke_test: skipping in headless display environment (%s)\n",
                 dry_t2k.stderr_text.c_str());
    return 77;
  }
  Check(dry_t2k.exit_code == 0, "dry-run --select=1 --press-start --shot exits 0");
  Check(dry_t2k.stderr_text.find("launcher: would run ") != std::string::npos &&
            dry_t2k.stderr_text.find("--from-launcher") != std::string::npos,
        "dry-run logs would run <t2k> --from-launcher");
  Check(fs::exists(shot_t2k) && ValidLitBmp(shot_t2k), "dry-run saves a lit BMP screenshot");
  Check(fs::exists(ud_dry / "launcher_settings.txt"), "--userdata isolates launcher_settings.txt");

  // 2. --select=3 (Space Giraffe, Windows only) --press-start --shot=... refuses launch cleanly
  const fs::path shot_sg = tmp.path / "shot_sg.bmp";
  const RunResult dry_sg = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_dry.string(), "--winsize=640x360", "--select=3", "--press-start",
       "--shot=" + shot_sg.string()},
      {{"LAUNCHER_DRY_URL", "1"}});
  Check(dry_sg.exit_code == 0, "Windows-only Space Giraffe --press-start exits 0");
  Check(dry_sg.stderr_text.find("steam://") == std::string::npos, "Windows-only Space Giraffe does not invoke steam://");
  Check(dry_sg.stderr_text.find("would run") == std::string::npos, "Windows-only Space Giraffe does not spawn a process");
  Check(dry_sg.stderr_text.find("would open folder") == std::string::npos,
        "Windows-only Space Giraffe does not reveal a folder");
  Check(fs::exists(shot_sg) && ValidLitBmp(shot_sg), "Space Giraffe screen renders cleanly");

  // 3. Real child spawn (--autostart=0 -> t81 stub), argument forwarding, wait, and clean return
  const fs::path ud_child = tmp.path / "ud_child";
  const fs::path shot_child = tmp.path / "shot_child.bmp";
  const RunResult child_run = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_child.string(), "--winsize=640x360", "--autostart=0",
       "--shot=" + shot_child.string()},
      {});
  Check(child_run.exit_code == 0, "real child --autostart=0 exits 0 after child returns");
  const std::string got_args = ReadText(child_args_file);
  Check(got_args.find("--from-launcher") != std::string::npos, "child received --from-launcher");
  Check(got_args.find("--userdata=" + ud_child.string()) != std::string::npos, "child received forwarded --userdata");
  Check(child_run.stderr_text.find("exited (code 0), launcher to the front") != std::string::npos,
        "launcher logged child exit and focus return");
  Check(fs::exists(shot_child) && ValidLitBmp(shot_child), "launcher rendered cleanly after child exit");

  // 4. --steam-button against isolated LAUNCHER_STEAM_ROOT writes shortcuts.vdf + grid art
  const fs::path steam_root = tmp.path / "fake_steam";
  const fs::path steam_cfg = steam_root / "userdata" / "424242" / "config";
  WriteText(steam_cfg / "localconfig.vdf", "\"UserLocalConfigStore\" {}");
  const fs::path shot_steam = tmp.path / "shot_steam.bmp";
  const RunResult steam_run = RunProcess(
      {staged_launcher.string(), "--userdata=" + (tmp.path / "ud_steam").string(), "--winsize=640x360",
       "--steam-button", "--shot=" + shot_steam.string()},
      {{"LAUNCHER_STEAM_ROOT", steam_root.string()}, {"LAUNCHER_STEAM_NOT_RUNNING", "1"}});
  Check(steam_run.exit_code == 0, "--steam-button exits 0");
  Check(steam_run.stderr_text.find("added to Steam as Tempest Collection") != std::string::npos,
        "--steam-button reports added to Steam");
  Check(fs::exists(steam_cfg / "shortcuts.vdf"), "--steam-button created shortcuts.vdf in macOS userdata layout");
  int grid_files = 0;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(steam_cfg / "grid", ec)) {
    if (e.is_regular_file()) ++grid_files;
  }
  Check(grid_files == 4, "--steam-button wrote all 4 Steam grid art images");

  // 5a. Non-zero child exit with a fresh run log (portable default userdata -> userdata/logs/t81.log)
  const fs::path shot_fail_log = tmp.path / "shot_fail_log.bmp";
  WriteText(stub_t81,
            "#!/bin/sh\n"
            "mkdir -p \"" +
                (stage / "userdata" / "logs").string() +
                "\"\n"
                "printf 'boom\\n' > \"" +
                (stage / "userdata" / "logs" / "t81.log").string() +
                "\"\n"
                "exit 42\n");
  chmod(stub_t81.c_str(), 0755);
  const RunResult fail_with_log = RunProcess(
      {staged_launcher.string(), "--winsize=640x360", "--autostart=0", "--shot=" + shot_fail_log.string()}, {});
  Check(fail_with_log.exit_code == 0, "non-zero child exit with fresh log returns cleanly to launcher");
  Check(fail_with_log.stderr_text.find("t81 exited with code 42 - see userdata/logs/t81.log") != std::string::npos,
        "non-zero child exit with fresh log points to userdata/logs/t81.log");
  Check(fs::exists(shot_fail_log) && ValidLitBmp(shot_fail_log),
        "launcher rendered non-zero exit message cleanly");

  // 5b. Non-zero child exit with a fresh run log under $HOME -> ~-shortened path
  const fs::path ud_home = tmp.path / "ud_home";
  const fs::path shot_fail_home = tmp.path / "shot_fail_home.bmp";
  WriteText(stub_t81,
            "#!/bin/sh\n"
            "mkdir -p \"" +
                (ud_home / "logs").string() +
                "\"\n"
                "printf 'boom\\n' > \"" +
                (ud_home / "logs" / "t81.log").string() +
                "\"\n"
                "exit 42\n");
  chmod(stub_t81.c_str(), 0755);
  const RunResult fail_home_log = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_home.string(), "--winsize=640x360", "--autostart=0",
       "--shot=" + shot_fail_home.string()},
      {{"HOME", tmp.path.string()}});
  Check(fail_home_log.exit_code == 0, "non-zero child exit with $HOME log returns cleanly to launcher");
  Check(fail_home_log.stderr_text.find("t81 exited with code 42 - see ~/ud_home/logs/t81.log") != std::string::npos,
        "non-zero child exit shortens $HOME prefix to ~ in log hint");
  Check(fs::exists(shot_fail_home) && ValidLitBmp(shot_fail_home),
        "launcher rendered ~-shortened log hint cleanly");

  // 5c. Non-zero child exit with a pre-existing stale log does not point to the stale log
  const fs::path ud_stale = tmp.path / "ud_stale";
  WriteText(ud_stale / "logs" / "t81.log", "old run log\n");
  WriteText(stub_t81, "#!/bin/sh\nexit 7\n");
  chmod(stub_t81.c_str(), 0755);
  const fs::path shot_stale = tmp.path / "shot_stale.bmp";
  const RunResult fail_stale_log = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_stale.string(), "--winsize=640x360", "--autostart=0",
       "--shot=" + shot_stale.string()},
      {});
  Check(fail_stale_log.exit_code == 0, "non-zero child exit with stale log returns cleanly to launcher");
  Check(fail_stale_log.stderr_text.find("t81 exited with code 7 (no run log written)") != std::string::npos,
        "stale log is not attributed to a child that wrote no run log");

  // 5d. Signal-terminated child (SIGKILL, e.g. entitlement crash) reports signal number
  const fs::path ud_sig = tmp.path / "ud_sig";
  WriteText(stub_t81, "#!/bin/sh\nkill -KILL $$\n");
  chmod(stub_t81.c_str(), 0755);
  const fs::path shot_sig = tmp.path / "shot_sig.bmp";
  const RunResult fail_sig = RunProcess(
      {staged_launcher.string(), "--userdata=" + ud_sig.string(), "--winsize=640x360", "--autostart=0",
       "--shot=" + shot_sig.string()},
      {});
  Check(fail_sig.exit_code == 0, "signal-terminated child returns cleanly to launcher");
  Check(fail_sig.stderr_text.find("t81 terminated by signal 9 (no run log written)") != std::string::npos,
        "signal-terminated child reports signal number and missing run log");

  // 6. Sending SIGTERM (SDL_EVENT_QUIT) to the launcher while a child is active terminates the child cleanly
  const fs::path child_pid_file = tmp.path / "child_pid.txt";
  const fs::path child_term_file = tmp.path / "child_term.txt";
  WriteText(stub_t81,
            "#!/bin/sh\n"
            "sleep 30 &\n"
            "spid=$!\n"
            "trap 'printf got-term > \"" +
                child_term_file.string() +
                "\"; kill $spid 2>/dev/null; exit 0' TERM\n"
                "printf '%d\\n' $$ > \"" +
                child_pid_file.string() +
                "\"\n"
                "wait $spid\n");
  chmod(stub_t81.c_str(), 0755);
  {
    const fs::path ud_quit = tmp.path / "ud_quit";
    const std::vector<std::string> argv_quit = {staged_launcher.string(), "--userdata=" + ud_quit.string(),
                                                "--winsize=640x360", "--autostart=0"};
    std::vector<const char*> cargs;
    for (const auto& a : argv_quit) cargs.push_back(a.c_str());
    cargs.push_back(nullptr);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(cargs.data()));
    SDL_Environment* child_env = CreateCleanChildEnv({});
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, child_env);
    SDL_Process* launcher_proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(child_env);
    Check(launcher_proc != nullptr, "spawned launcher for quit-cleanup test");
    pid_t child_pid = 0;
    if (launcher_proc) {
      const auto pid_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < pid_deadline) {
        const std::string txt = ReadText(child_pid_file);
        if (!txt.empty() && txt.find('\n') != std::string::npos) {
          child_pid = static_cast<pid_t>(std::strtol(txt.c_str(), nullptr, 10));
          if (child_pid > 0) break;
        }
        SDL_Delay(25);
      }
      Check(child_pid > 0 && ::kill(child_pid, 0) == 0, "child stub started and is running before launcher quit");
      Check(SDL_KillProcess(launcher_proc, false), "sent SIGTERM to launcher while child was running");
      bool launcher_exited = false;
      const auto exit_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < exit_deadline) {
        if (SDL_WaitProcess(launcher_proc, false, nullptr)) {
          launcher_exited = true;
          break;
        }
        SDL_Delay(25);
      }
      if (!launcher_exited) {
        SDL_KillProcess(launcher_proc, true);
        SDL_WaitProcess(launcher_proc, true, nullptr);
      }
      SDL_DestroyProcess(launcher_proc);
      Check(launcher_exited, "launcher exited promptly on SIGTERM while child was active");
      if (child_pid > 0) {
        bool child_gone = false;
        const auto gone_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < gone_deadline) {
          if (::kill(child_pid, 0) != 0 && errno == ESRCH) {
            child_gone = true;
            break;
          }
          SDL_Delay(25);
        }
        if (!child_gone) ::kill(child_pid, SIGKILL);
        Check(child_gone, "child process was terminated cleanly and not left orphaned");
        Check(ReadText(child_term_file) == "got-term", "child received graceful SIGTERM before exit");
      }
    }
  }

  // 7. Folder reveal via direct A/Enter on missing-file entries and Settings --menu-action=open-*-dir (LAUNCHER_DRY_URL=1)
  {
    const fs::path stub_t3k = stage / "t3k";
    WriteText(stub_t3k, "#!/bin/sh\nexit 0\n");
    chmod(stub_t3k.c_str(), 0755);

    const fs::path stub_txk = stage / "txk";
    WriteText(stub_txk, "#!/bin/sh\nexit 0\n");
    chmod(stub_txk.c_str(), 0755);

    const fs::path ud_reveal = tmp.path / "ud_reveal";
    const fs::path expected_game = stage / "game";
    const fs::path expected_fw = stage / "vita_firmware";
    auto logged_open_folder_matches = [&](const std::string& stderr_text, const fs::path& expected) {
      const std::string prefix = "launcher: would open folder ";
      const size_t pos = stderr_text.find(prefix);
      if (pos == std::string::npos) return false;
      const size_t start = pos + prefix.size();
      const size_t end = stderr_text.find_first_of("\r\n", start);
      const std::string got = stderr_text.substr(start, end == std::string::npos ? std::string::npos : end - start);
      std::error_code eq_ec;
      return fs::equivalent(fs::path(got), expected, eq_ec) && !eq_ec;
    };

    // 7a. Direct A/Enter on missing-files T3K (--select=2) reveals active game folder.
    const fs::path shot_t3k_reveal = tmp.path / "shot_t3k_reveal.bmp";
    const RunResult t3k_reveal = RunProcess(
        {staged_launcher.string(), "--userdata=" + ud_reveal.string(), "--winsize=640x360", "--select=2",
         "--press-start", "--shot=" + shot_t3k_reveal.string()},
        {{"LAUNCHER_DRY_URL", "1"}});
    Check(t3k_reveal.exit_code == 0, "missing-files T3K --press-start exits 0");
    Check(logged_open_folder_matches(t3k_reveal.stderr_text, expected_game),
          "missing-files T3K reveals active game folder");
    Check(fs::exists(shot_t3k_reveal) && ValidLitBmp(shot_t3k_reveal), "missing-files T3K reveal renders cleanly");

    // 7b. Settings action open-game-dir reveals active game folder.
    const fs::path shot_menu_game = tmp.path / "shot_menu_game.bmp";
    const RunResult menu_game = RunProcess(
        {staged_launcher.string(), "--userdata=" + ud_reveal.string(), "--winsize=640x360",
         "--menu-action=open-game-dir", "--shot=" + shot_menu_game.string()},
        {{"LAUNCHER_DRY_URL", "1"}});
    Check(menu_game.exit_code == 0, "--menu-action=open-game-dir exits 0");
    Check(logged_open_folder_matches(menu_game.stderr_text, expected_game),
          "--menu-action=open-game-dir reveals active game folder");

    // 7c. Settings action open-firmware-dir auto-creates and reveals active vita_firmware folder.
    fs::remove_all(stage / "vita_firmware", ec);
    const fs::path shot_menu_fw = tmp.path / "shot_menu_fw.bmp";
    const RunResult menu_fw = RunProcess(
        {staged_launcher.string(), "--userdata=" + ud_reveal.string(), "--winsize=640x360",
         "--menu-action=open-firmware-dir", "--shot=" + shot_menu_fw.string()},
        {{"LAUNCHER_DRY_URL", "1"}});
    Check(menu_fw.exit_code == 0, "--menu-action=open-firmware-dir exits 0");
    Check(fs::is_directory(stage / "vita_firmware", ec), "--menu-action=open-firmware-dir created vita_firmware dir");
    Check(logged_open_folder_matches(menu_fw.stderr_text, expected_fw),
          "--menu-action=open-firmware-dir reveals active vita_firmware folder");

    // 7d. TxK with unpacked game present but Vita Firmware missing reveals active vita_firmware folder on A/Enter.
    WriteText(stage / "game" / "PCSB00494" / "eboot.bin", "dummy");
    WriteText(stage / "game" / "PCSB00494" / "sce_sys" / "param.sfo", "dummy");
    const fs::path shot_txk_fw = tmp.path / "shot_txk_fw.bmp";
    const RunResult txk_fw = RunProcess(
        {staged_launcher.string(), "--userdata=" + ud_reveal.string(), "--winsize=640x360", "--select=4",
         "--press-start", "--shot=" + shot_txk_fw.string()},
        {{"LAUNCHER_DRY_URL", "1"}});
    Check(txk_fw.exit_code == 0, "TxK missing-firmware --press-start exits 0");
    Check(logged_open_folder_matches(txk_fw.stderr_text, expected_fw),
          "TxK missing only Vita Firmware reveals active vita_firmware folder");
  }

  if (g_failures != 0) {
    std::fprintf(stderr, "tempest_launcher_smoke_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::fprintf(stdout,
               "tempest_launcher_smoke_test: passed (dry-run, Windows-only, child spawn, Steam shortcut, exit log hints, quit cleanup, folder reveal)\n");
  return 0;
#endif
}
