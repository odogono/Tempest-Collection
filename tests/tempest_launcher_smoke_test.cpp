// tempest_launcher_smoke_test.cpp - end-to-end smoke test of the macOS/POSIX launcher binary:
//   1. --select=N --press-start --shot=... with LAUNCHER_DRY_URL=1 on a ready native game (t2k)
//   2. Windows-only title (Space Giraffe) refuses launch cleanly without steam:// or .exe lookups
//   3. Real child process spawn (--autostart=0) forwarding --from-launcher and --userdata=, waiting, and returning
//   4. --steam-button against an isolated LAUNCHER_STEAM_ROOT writing shortcuts.vdf + grid art
#include <SDL3/SDL.h>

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
  std::string stderr_text;
};

RunResult RunProcess(const std::vector<std::string>& argv, const std::vector<std::pair<std::string, std::string>>& env) {
  RunResult res;
  SDL_PropertiesID props = SDL_CreateProperties();
  std::vector<const char*> cargs;
  cargs.reserve(argv.size() + 1);
  for (const auto& a : argv) cargs.push_back(a.c_str());
  cargs.push_back(nullptr);
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(cargs.data()));
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);

  SDL_Environment* child_env = SDL_CreateEnvironment(true);
  // Clear launcher test vars so outer environment cannot leak in.
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_DRY_URL");
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_STEAM_ROOT");
  SDL_UnsetEnvironmentVariable(child_env, "LAUNCHER_STEAM_NOT_RUNNING");
  for (const auto& [k, v] : env) SDL_SetEnvironmentVariable(child_env, k.c_str(), v.c_str(), true);
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, child_env);

  SDL_Process* proc = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  SDL_DestroyEnvironment(child_env);
  if (!proc) return res;

  size_t sz = 0;
  int code = -1;
  if (void* out = SDL_ReadProcess(proc, &sz, &code)) {
    res.stderr_text.assign(static_cast<const char*>(out), sz);
    SDL_free(out);
  }
  SDL_DestroyProcess(proc);
  res.exit_code = code;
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

  if (g_failures != 0) {
    std::fprintf(stderr, "tempest_launcher_smoke_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::fprintf(stdout, "tempest_launcher_smoke_test: passed (dry-run, Windows-only, child spawn, Steam shortcut)\n");
  return 0;
#endif
}
