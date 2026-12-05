// t81_main.cpp - Tempest (Atari, 1981 arcade) on PC: SDL3 front end for MAME's libretro core, built with the Tempest
// driver only (tools/build_mame.sh -> tempest_libretro.dll).
//
//   t81.exe [romset.zip]                  play in a window (romset: tempest.zip next to the program, in game\, or two
//                                         folders up - the repo root for build\t81.exe)
//   --headless --frames=N                 run N frames without a window (default 1200; as fast as the PC can)
//   --shot=F:<file.bmp>                   save the picture after frame F (repeatable)
//   --press=F:<btn>[:len]                 hold a RetroPad button from frame F (default 6 frames; b fire, a zap,
//                                         select coin, start start)
//   --spin=F:x[:len]                      hold the spinner stick at x (-1..1) from frame F (headless)
//   --opt=key=value                       a core option (mame_...) for this run
//   --autoplay=F                          from frame F: fire pulses and spinner sweeps (tests)
//   --set=key=value                       a setting for this run (not saved; e.g. framing=fill)
//   --winsize=WxH                         a window of this size, not fullscreen (tests)
//   --linedump=F0:F1:<file.csv>           (headless) the core's vector lines per frame (T81_LINEDUMP_STEP=n)
//   --savestate=F:<file> / --loadstate=F:<file>   (headless; tests)
//   --wav=<file.wav>                      dump the audio
//   --userdata=<dir>                      save folder (default userdata next to the program)
//   --from-launcher                       started by tempest.exe (the menu's last item says "Return to launcher")
//   --menu[=all]                          open the settings menu at start (all sections open; tests)
//   --winshot=N:<file.bmp>                save the window after N presents, then quit (tests)
//   --frameshot=F:<file.bmp>              save the window after game frame F (repeatable; quits after the last)
// Settings: userdata\t81_settings.txt (fullscreen, vsync, spinner_speed, picture_filter; mame_* keys go to the core).
// Pad (remappable in the menu): A / RT fire, B / RB / X Superzapper, Start = start, Y = coin; fixed: left stick and
// d-pad left / right = the spinner, Back = settings menu (the game pauses while it is open).
// Keys: Left / Right spin, Z fire, X Superzapper, 5 coin, 1 start, F11 fullscreen, Esc = settings menu.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app_icon.h"
#include "controls.h"
#include "fullscreen_util.h"
#include "macos_dock_identity.h"
#include "pads.h"
#include "crt.h"
#include "lr_host.h"
#include "menu.h"
#include "runlog.h"
#include "settings.h"
#include "volume.h"
#include "t81_menu.h"
#include "t81_persist.h"
#include "t81_vectors.h"

namespace fs = std::filesystem;

namespace {

const char* kDefaults = R"(# Tempest (1981 arcade) settings.

# Version (MAME's sets in a merged tempest.zip): tempest (rev 3) or temptube (Tempest Tubes, a 1981 hack of rev 3).
version = tempest
# 1 = start fullscreen (F11 / Cmd+Ctrl+F toggles and saves it).
fullscreen = 1
# 1 = wait for the display when presenting (no tearing).
vsync = 1
# Spinner (left stick / d-pad): how fast the claw goes round at full push.
spinner_speed = 1.0
# Mouse / trackpad spinner sensitivity (0 = off). Left click = fire, right click = Superzapper.
)"
#ifdef __APPLE__
"mouse_speed = 1.0\n"
#else
"mouse_speed = 0.0\n"
#endif
R"(# Picture scaling to the window: smooth (bilinear) or sharp (nearest pixel). Only for MAME's picture.
picture_filter = smooth

# --- Vectors ---
# 1 = t81 draws the vectors itself (beams with glow, sharp at any size); 0 = MAME's picture.
vector_renderer = 1
# arcade = the whole 3:4 monitor; fill = the part the game uses; wide = fill, and in play the web fills the
# height with the score / lives and the high score in the top corners.
framing = fill
# arcade = the cabinet's 3:4 tube (webs a little tall); round = the game's own square units (round webs).
aspect = round
# Beam: width in pixels at 1080 lines, glow strength (0 = none) and size (x the width), brightness, and how much the
# width follows the beam's intensity (0 = all the same).
line_width = 2.5
glow = 1.0
glow_size = 6
brightness = 1.2
width_by_intensity = 1
# How white the beam centre runs (0 = the pure colour).
hot_core = 0.2

# --- Core options (MAME): any mame_* key here is handed to the core ---
# MAME rotates the vertical monitor itself, draws the vectors at this resolution (sharp lines at full screen size),
# and reads the spinner from relative mouse movement (which the stick drives).
mame_rotation_mode = internal
mame_alternate_renderer = enabled
mame_altres = 1920x1440
mame_mouse_enable = enabled
# Arcade cabinet (no software lists): prevents MAME from misreading a parent folder named "tempest/" as a console system.
mame_softlists_enable = disabled
)";

struct Shot { int frame; std::string path; };
struct Press { int frame; int btn; int len; };
struct Spin { int frame; float x; int len; };

int BtnByName(const std::string& n) {
  static const char* names[] = {"b", "y", "select", "start", "up", "down", "left", "right",
                                "a", "x", "l", "r", "l2", "r2", "l3", "r3"};
  for (int i = 0; i < 16; ++i)
    if (n == names[i]) return i;
  return -1;
}

bool WriteBmp(const std::string& path, const lr::Frame& f) {
  if (f.width == 0) return false;
  std::ofstream o(path, std::ios::binary);
  if (!o) return false;
  uint32_t w = f.width, h = f.height, size = 54 + w * h * 4;
  uint8_t hdr[54] = {'B', 'M'};
  auto put32 = [&](int at, uint32_t v) { std::memcpy(hdr + at, &v, 4); };
  put32(2, size); put32(10, 54); put32(14, 40); put32(18, w); put32(22, uint32_t(-int32_t(h)));
  hdr[26] = 1; hdr[28] = 32;
  o.write(reinterpret_cast<char*>(hdr), 54);
  o.write(reinterpret_cast<const char*>(f.pixels.data()), std::streamsize(w) * h * 4);
  return true;
}

bool WriteWav(const std::string& path, const std::vector<int16_t>& s, uint32_t rate) {
  std::ofstream o(path, std::ios::binary);
  if (!o) return false;
  uint32_t data = uint32_t(s.size() * 2), v;
  uint16_t v16;
  o.write("RIFF", 4); v = 36 + data; o.write((char*)&v, 4); o.write("WAVEfmt ", 8);
  v = 16; o.write((char*)&v, 4); v16 = 1; o.write((char*)&v16, 2); v16 = 2; o.write((char*)&v16, 2);
  o.write((char*)&rate, 4); v = rate * 4; o.write((char*)&v, 4); v16 = 4; o.write((char*)&v16, 2);
  v16 = 16; o.write((char*)&v16, 2); o.write("data", 4); o.write((char*)&data, 4);
  o.write(reinterpret_cast<const char*>(s.data()), data);
  return true;
}

// The versions (MAME's sets in a merged tempest.zip: the parent rev 3 and its clones). MAME takes the set from the file
// name it is given and looks for the ROMs in that folder, the clones' inside the parent's zip, so a version is
// "<folder of tempest.zip>\<set>.zip" even though only tempest.zip exists. Setting `version`; the menu's GAME.
// Switching reloads the game in the same core DLL (verified: the new set runs exactly as from a fresh start).
// Offered (owner 2026-11-17): rev 3 and Tempest Tubes only. (Rev 3 on the old boards, tempest3, is the same program as
// the main set; rev 2 differs from rev 3 in 2 bytes; rev 1 / 1R are rev 2 before its score-cheat fix.)
const char* const kVersions[] = {"tempest", "temptube"};
std::string g_set = "tempest";   // the set running now (save states are per set)

std::string VersionSetting() {
  const std::string v = settings::Str("version", "tempest");
  for (const char* k : kVersions)
    if (v == k) return v;
  return "tempest";
}
// Negate the spinner in play, but not on the game's own choosing screens where clockwise is already right
// (QSTATE RAM 0x0000; Atari's ALCOMN.MAC: CREQRAT 0x16 = RATE YOURSELF, CGETINI 0x12 = high-score initials).
bool SpinnerReverseInGame() {
  using RamFn = const uint8_t* (*)(uint32_t);   // (our MAME core patch: the main CPU's memory)
  const auto ram = reinterpret_cast<RamFn>(lr::CoreProc("llama_mame_ram"));   // (each time: a version change reloads)
  const uint8_t* qstate = ram ? ram(0x0000) : nullptr;
  return !(qstate && (*qstate == 0x16 || *qstate == 0x12));
}

uint16_t ReadPad(SDL_Gamepad* pad, const bool* keys) {
  (void)keys;   // (keys: bound in the menu, controls::Held reports them)
  return t81_menu::PadButtons(controls::Held(pad));
}

fs::path StatePath(const fs::path& dir) {
  return t81_persist::StatePath(dir, g_set, int(settings::Num("state_slot", 1)));
}

std::string SlotInfo(const fs::path& dir) {
  return t81_persist::SlotInfo(dir, g_set, int(settings::Num("state_slot", 1)));
}

bool SaveStateFile(const fs::path& path) {
  std::vector<uint8_t> st;
  if (!lr::SaveState(st)) return false;
  std::string err;
  if (!t81_persist::SaveStateBytes(path, st.data(), st.size(), &err)) {
    std::fprintf(stderr, "state: save %s failed: %s\n", path.string().c_str(), err.c_str());
    return false;
  }
  return true;
}

bool LoadStateFile(const fs::path& path) {
  std::vector<uint8_t> st;
  return t81_persist::LoadStateBytes(path, st) && lr::LoadState(st);
}

}  // namespace

int main(int argc, char** argv) {
  std::string romset, core_arg, wav, userdata, winshot_file;
  bool headless = false, from_launcher = false;
  int frames = -1, menu_test = 0, winshot_at = -1, win_w = 0, win_h = 0;
  std::vector<Shot> shots, savestates, loadstates, frameshots;
  std::vector<Press> presses;
  std::vector<Spin> spins;
  std::vector<std::pair<std::string, std::string>> opts, sets;
  int linedump0 = -1, linedump1 = -1, linedump_step = 1, autoplay = -1;
  std::string linedump;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto val = [&](const char* p) { return a.substr(std::strlen(p)); };
    auto frame_file = [&](const char* p) {
      const std::string v = val(p);
      return Shot{std::atoi(v.substr(0, v.find(':')).c_str()), v.substr(v.find(':') + 1)};
    };
    if (a == "--headless") headless = true;
    else if (a == "--from-launcher") from_launcher = true;
    else if (a == "--menu" || a == "--menu=all") menu_test = a == "--menu" ? 1 : 2;
    else if (a.rfind("--frames=", 0) == 0) frames = std::atoi(val("--frames=").c_str());
    else if (a.rfind("--core=", 0) == 0) core_arg = val("--core=");
    else if (a.rfind("--wav=", 0) == 0) wav = val("--wav=");
    else if (a.rfind("--userdata=", 0) == 0) userdata = val("--userdata=");
    else if (a.rfind("--winsize=", 0) == 0) std::sscanf(val("--winsize=").c_str(), "%dx%d", &win_w, &win_h);
    else if (a.rfind("--frameshot=", 0) == 0) frameshots.push_back(frame_file("--frameshot="));
    else if (a.rfind("--winshot=", 0) == 0) { auto s = frame_file("--winshot="); winshot_at = s.frame; winshot_file = s.path; }
    else if (a.rfind("--shot=", 0) == 0) shots.push_back(frame_file("--shot="));
    else if (a.rfind("--savestate=", 0) == 0) savestates.push_back(frame_file("--savestate="));
    else if (a.rfind("--loadstate=", 0) == 0) loadstates.push_back(frame_file("--loadstate="));
    else if (a.rfind("--linedump=", 0) == 0) {
      char path[512] = {};
      std::sscanf(val("--linedump=").c_str(), "%d:%d:%511s", &linedump0, &linedump1, path);
      if (const char* st = std::getenv("T81_LINEDUMP_STEP")) linedump_step = std::max(1, std::atoi(st));
      linedump = fs::absolute(path).string();
    } else if (a.rfind("--opt=", 0) == 0) {
      const std::string v = val("--opt=");
      const size_t eq = v.find('=');
      if (eq != std::string::npos) opts.push_back({v.substr(0, eq), v.substr(eq + 1)});
    } else if (a.rfind("--autoplay=", 0) == 0) {
      autoplay = std::atoi(val("--autoplay=").c_str());
    } else if (a.rfind("--set=", 0) == 0) {
      const std::string v = val("--set=");
      const size_t eq = v.find('=');
      if (eq != std::string::npos) sets.push_back({v.substr(0, eq), v.substr(eq + 1)});
    } else if (a.rfind("--spin=", 0) == 0) {
      Spin s{0, 0.f, 6};
      std::sscanf(val("--spin=").c_str(), "%d:%f:%d", &s.frame, &s.x, &s.len);
      spins.push_back(s);
    } else if (a.rfind("--press=", 0) == 0) {
      auto v = val("--press=");
      auto c1 = v.find(':'), c2 = v.find(':', c1 + 1);
      int btn = BtnByName(v.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1));
      if (btn < 0) { std::fprintf(stderr, "unknown button in %s\n", a.c_str()); return 1; }
      presses.push_back({std::atoi(v.substr(0, c1).c_str()), btn,
                         c2 == std::string::npos ? 6 : std::atoi(v.substr(c2 + 1).c_str())});
    } else if (a.rfind("--", 0) == 0) { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    else romset = a;
  }
  if (!romset.empty()) romset = fs::absolute(romset).string();
  if (!core_arg.empty()) core_arg = fs::absolute(core_arg).string();
  if (!wav.empty()) wav = fs::absolute(wav).string();
  if (!winshot_file.empty()) winshot_file = fs::absolute(winshot_file).string();
  for (auto* v : {&shots, &savestates, &loadstates, &frameshots})
    for (auto& s : *v) s.path = fs::absolute(s.path).string();

  fullscreen_util::ConfigureMacFullscreenHints();
  macos_dock::ConfigureChildBeforeInit(from_launcher);
  if (!SDL_Init(SDL_INIT_VIDEO | (headless ? 0 : SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))) {
    std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  if (!headless) macos_dock::ConfigureChildAfterInit();
  const path_util::AppPaths app = path_util::ResolveCurrentAppPaths(SDL_GetBasePath());
  const fs::path& base = app.resources_dir;
  const bool userdata_given = !userdata.empty();
  const fs::path udir = userdata_given ? fs::absolute(userdata) : app.userdata_dir;
  std::error_code dir_ec;
  fs::create_directories(udir, dir_ec);
  if (from_launcher) runlog::Start(udir, "t81");   // no console: userdata\logs\t81.log
  settings::SetDefaultText(kDefaults);
  settings::Load((udir / "t81_settings.txt").string());
  for (auto& [k, v] : sets) settings::Set(k, v);
  volume::Init(udir, "t81");
  t81_menu::Install(from_launcher);
  menu::SetSlotInfo([&] { return SlotInfo(udir); });
  // a clone's own file named on the command line (temptube.zip): that set, no version setting; tempest.zip: as found
  const bool romset_given = !romset.empty() && fs::path(romset).stem().string() != "tempest";
  const char* rom_env = std::getenv("T81_ROMSET");
  romset = t81_persist::FindRomset(romset, base, fs::current_path(), rom_env ? rom_env : "", app.exe_path);
  if (romset.empty()) {
    const std::string msg = "Put the MAME romset tempest.zip in the game folder:\n    " +
                            path_util::PathUtf8(app.default_game_dir);
    std::fprintf(stderr, "%s\n", msg.c_str());
    if (!headless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Tempest", msg.c_str(), nullptr);
    return 1;
  }
  // Core options: the mame_* keys of the settings (defaults included), then --opt.
  for (const char* k : {"mame_rotation_mode", "mame_alternate_renderer", "mame_altres", "mame_mouse_enable",
                        "mame_softlists_enable"})
    lr::SetOption(k, settings::Str(k, ""));
  {
    std::ifstream f(udir / "t81_settings.txt");
    std::string line;
    while (std::getline(f, line)) {
      line = line.substr(0, line.find('#'));
      auto eq = line.find('=');
      if (eq == std::string::npos) continue;
      std::string k = line.substr(0, eq);
      k.erase(0, k.find_first_not_of(" \t"));
      k.erase(k.find_last_not_of(" \t\r") + 1);
      if (k.rfind("mame_", 0) == 0) lr::SetOption(k, settings::Str(k, ""));
    }
  }
  // With our beams MAME's picture is only a fallback: let it rasterise small (CPU time on the Deck).
  auto altres = [] {
    return settings::Num("vector_renderer", 1) != 0 ? std::string("640x480") : settings::Str("mame_altres", "1920x1440");
  };
  lr::SetOption("mame_altres", altres());
  for (auto& [k, v] : opts) lr::SetOption(k, v);

  std::string err;
  const fs::path system_dir = t81_persist::ResolveSystemDir(base, udir, userdata_given);
  const char* core_env = std::getenv("T81_CORE");
  const std::string core_dll = t81_persist::ResolveCorePath(core_arg, base, core_env ? core_env : "");
  std::string version_note;   // a toast for the window: a version whose ROMs are missing
  g_set = romset_given ? fs::path(romset).stem().string() : VersionSetting();
  if (!romset_given && g_set != "tempest" && !t81_persist::VersionPresent(romset, g_set)) {   // its ROMs aren't there
    version_note = "That version's ROMs are missing - playing the main set";
    g_set = "tempest";
  }
  const bool loaded = lr::Load(core_dll, romset_given ? romset : t81_persist::VersionPath(romset, g_set),
                               system_dir.string(), udir.string(), &err);
  if (!loaded) {
    std::fprintf(stderr, "load: %s\n", err.c_str());
    if (!headless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Tempest", err.c_str(), nullptr);
    return 1;
  }
  std::fprintf(stderr, "version %s; loaded %s: %.3f fps, %.0f Hz audio, aspect %.3f, rotation %u\n", g_set.c_str(),
               romset.c_str(), lr::Fps(),
               lr::SampleRate(), lr::AspectRatio(), lr::Rotation());

  // Our own vector drawing needs the core's line export (third_party/mame-libretro, branch llamasoft-mame).
  auto lines_fn = reinterpret_cast<t81_vectors::LinesFn>(lr::CoreProc("llama_mame_lines"));
  if (!lines_fn) lr::SetOption("mame_altres", settings::Str("mame_altres", "1920x1440"));
  auto scripted = [&](int f) {
    uint16_t b = 0;
    if (autoplay >= 0 && f >= autoplay && f % 10 < 5) b |= uint16_t(1u << lr::B);   // fire pulses
    for (auto& p : presses)
      if (f >= p.frame && f < p.frame + p.len) b |= uint16_t(1u << p.btn);
    return b;
  };
  t81_persist::Spinner spinner;
  std::vector<int16_t> wav_samples;
  if (headless) {
    if (frames < 0) frames = 1200;
    const uint64_t t0 = SDL_GetTicksNS();
    FILE* dump = linedump.empty() ? nullptr : std::fopen(linedump.c_str(), "w");
    if (dump) std::fprintf(dump, "frame,i,x0,y0,x1,y1,width,a,r,g,b\n");
    for (int f = 0; f < frames; ++f) {
      lr::SetButtons(scripted(f));
      float sx = 0;
      for (auto& s : spins)
        if (f >= s.frame && f < s.frame + s.len) sx = s.x;
      if (autoplay >= 0 && f >= autoplay) sx = (f / 90) % 2 ? 0.7f : -0.7f;   // sweep the rim both ways
      lr::SetMouse(
          spinner.Step(sx, false, false, settings::Num("spinner_speed", 1.0), 0.f, 0.0, SpinnerReverseInGame()), 0);
      for (auto& s : loadstates)
        if (s.frame == f && !LoadStateFile(s.path)) std::fprintf(stderr, "loadstate %s failed\n", s.path.c_str());
      lr::RunFrame();
      if (static const char* rd = std::getenv("T81_RAMDUMP"); rd && f % std::max(1, std::atoi(rd)) == 0) {   // (research)
        using RamFn = const uint8_t* (*)(uint32_t);   // (our core patch: the main CPU's memory)
        auto rf = reinterpret_cast<RamFn>(lr::CoreProc("llama_mame_ram"));
        const uint8_t* ram = rf ? rf(0) : nullptr;
        const size_t n = ram ? 0x800 : 0;
        std::fprintf(stderr, "ram f%d size %zu:", f, n);
        for (size_t i = 0; ram && i < 32 && i < n; ++i) std::fprintf(stderr, " %02x", ram[i]);
        std::fprintf(stderr, "\n");
      }
      auto& au = lr::Audio();
      if (!wav.empty()) wav_samples.insert(wav_samples.end(), au.begin(), au.end());
      au.clear();
      if (dump && lines_fn && f >= linedump0 && f <= linedump1 && (f - linedump0) % linedump_step == 0) {
        int n = 0;
        float tw = 0, th = 0;
        const float* l = lines_fn(&n, &tw, &th);
        for (int i = 0; i < n; ++i, l += 9)
          std::fprintf(dump, "%d,%d,%.5f,%.5f,%.5f,%.5f,%.2f,%.3f,%.3f,%.3f,%.3f\n", f, i, l[0], l[1], l[2], l[3], l[4],
                       l[5], l[6], l[7], l[8]);
      }
      for (auto& s : savestates)
        if (s.frame == f && !SaveStateFile(s.path)) std::fprintf(stderr, "savestate %s failed\n", s.path.c_str());
      for (auto& s : shots)
        if (s.frame == f && !WriteBmp(s.path, lr::LastFrame())) std::fprintf(stderr, "shot %s failed\n", s.path.c_str());
      if ((f + 1) % 600 == 0)
        std::fprintf(stderr, "frame %d: %.1f s, picture %ux%u\n", f + 1, (SDL_GetTicksNS() - t0) / 1e9,
                     lr::LastFrame().width, lr::LastFrame().height);
    }
    if (dump) std::fclose(dump);
    if (!wav.empty()) WriteWav(wav, wav_samples, uint32_t(lr::SampleRate()));
    lr::Unload();
    SDL_Quit();
    return 0;
  }

  SDL_Window* win = SDL_CreateWindow("Tempest", win_w > 0 ? win_w : 1080, win_h > 0 ? win_h : 1080,
                                     SDL_WINDOW_RESIZABLE | (win_w > 0 ? 0 : SDL_WINDOW_HIGH_PIXEL_DENSITY));
  app_icon::SetAppWindowIcon(win, app);
  // The GPU renderer (it runs the CRT shaders; crt.h falls back to SDL's default renderer)
  SDL_Renderer* ren = win ? crt::CreateRenderer(win) : nullptr;
  if (!ren) { std::fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  crt::SetModeDefault(0, 2);   // T81: CRT+ and CRT++, off unless chosen
  if (!crt::Init(ren)) std::fprintf(stderr, "crt: unavailable on renderer %s\n", SDL_GetRendererName(ren));
  SDL_Texture* crt_scene = nullptr;   // the picture before the CRT shader (window-sized)
  if (settings::Num("fullscreen", 1) != 0 && win_w <= 0) SDL_SetWindowFullscreen(win, true);
  macos_dock::ScopedChildWindow dock_window(win);
  SDL_SetRenderVSync(ren, settings::Num("vsync", 1) != 0 ? 1 : 0);
  SDL_HideCursor();
  SDL_Texture* tex = nullptr;
  unsigned tw = 0, th = 0;
  SDL_AudioSpec spec{SDL_AUDIO_S16, 2, int(lr::SampleRate())};
  SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
  if (audio) SDL_ResumeAudioStreamDevice(audio);
  SDL_Gamepad* pad = nullptr;
  bool running = true;
  const double frame_ns = 1e9 / lr::Fps();
  uint64_t next = SDL_GetTicksNS();
  int frame = 0, presents = 0;
  bool prev_back = false;
  bool menu_was_open = false;
  const bool automated_shots = (winshot_at >= 0 || !frameshots.empty() || menu_test != 0);
  bool win_focused = (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS) != 0;
  bool rel_mouse_on = false;
  float pending_mouse_dx = 0.f;
  if (!version_note.empty()) menu::Toast(version_note, SDL_GetTicksNS());
  // A new version chosen in the menu: reload when the menu closes (stepping through the list costs nothing).
  auto switch_version = [&](uint64_t now) {
    if (romset_given) return;
    const std::string want = VersionSetting();
    if (want == g_set) return;
    if (!t81_persist::VersionPresent(romset, want)) {
      settings::Save("version", g_set);
      menu::Toast("That version's ROMs are missing", now);
      return;
    }
    lr::Unload();
    std::string e;
    if (lr::Load(core_dll, t81_persist::VersionPath(romset, want), system_dir.string(), udir.string(), &e)) {
      g_set = want;
      menu::Toast(t81_menu::VersionName(want), now);
    } else {
      std::fprintf(stderr, "load %s: %s\n", want.c_str(), e.c_str());
    }
    lines_fn = reinterpret_cast<t81_vectors::LinesFn>(lr::CoreProc("llama_mame_lines"));
    lr::Audio().clear();
  };
  uint32_t prev_held = 0;
  auto set_fullscreen = [&](bool on) {
    SDL_SetWindowFullscreen(win, on);
    settings::Save("fullscreen", on ? "1" : "0");
  };
  while (running) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT) {
        macos_dock::OnChildQuit();
        running = false;
      }
      else if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE && !menu::IsOpen()) menu::Open();
      else if (fullscreen_util::IsFullscreenToggleKey(e))
        set_fullscreen(!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
      else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) { win_focused = true; SDL_HideCursor(); }
      else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) { win_focused = false; SDL_ShowCursor(); }
      else pads::HandleEvent(e);   // controllers: every one open, see pads.h
    }
    pad = pads::Current();
    const uint64_t now = SDL_GetTicksNS();
    // Settings menu (Back / Esc): no frames run while it is open.
    {
      const bool back = pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK);
      const uint32_t held = controls::Held(pad), pressed = held & ~prev_held;
      prev_held = held;
      if (!menu::IsOpen() && back && !prev_back) menu::Open();
      prev_back = back;
      if (menu::IsOpen()) {
        menu::Nav nav = menu::ReadNav(pad, SDL_GetKeyboardState(nullptr));
        for (int b = 0; b < controls::kButtonCount; ++b)
          if (pressed >> b & 1) { nav.new_button = b; break; }
        switch (menu::Update(nav, now)) {
          case menu::kQuit: running = false; break;
          case menu::kToggleFullscreen: set_fullscreen(!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)); break;
          case t81_menu::kReset:
            lr::Reset();
            menu::Toast("Restarting the game", now);
            break;
          case menu::kSaveState:
            menu::Toast(SaveStateFile(StatePath(udir)) ? "State saved (" + SlotInfo(udir) + ")" : "Save failed", now);
            break;
          case menu::kLoadState:
            menu::Toast(LoadStateFile(StatePath(udir)) ? "State loaded (" + SlotInfo(udir) + ")"
                                                       : "No state in this slot", now);
            lr::Audio().clear();
            break;
          default: break;
        }
        lr::SetOption("mame_altres", lines_fn ? altres() : settings::Str("mame_altres", "1920x1440"));
        next = now;   // paused: no catching up afterwards
      }
    }
    if (menu_was_open && !menu::IsOpen()) switch_version(now);
    if (static const char* st = std::getenv("T81_SWITCH_TEST"); st) {   // tests: <set>:<present> = chosen + menu closed
      static bool done = false;
      const char* c = std::strchr(st, ':');
      if (!done && c && presents >= std::atoi(c + 1)) {
        done = true;
        settings::Set("version", std::string(st, c));
        switch_version(now);
      }
    }
    menu_was_open = menu::IsOpen();
#ifdef __APPLE__
    constexpr double kDefaultMouseSpeed = 1.0;
#else
    constexpr double kDefaultMouseSpeed = 0.0;
#endif
    const double mouse_speed = std::clamp(settings::Num("mouse_speed", kDefaultMouseSpeed), 0.0, 4.0);
    const bool want_rel_mouse = !automated_shots && win_focused && !menu::IsOpen() && mouse_speed > 0.0;
    if (want_rel_mouse != rel_mouse_on) {
      SDL_SetWindowRelativeMouseMode(win, want_rel_mouse);
      rel_mouse_on = want_rel_mouse;
      float drop_x = 0.f, drop_y = 0.f;
      SDL_GetRelativeMouseState(&drop_x, &drop_y);
      pending_mouse_dx = 0.f;
      spinner.Reset();
    }
    float mx = 0.f, my = 0.f;
    const SDL_MouseButtonFlags mouse_btns = SDL_GetRelativeMouseState(&mx, &my);
    if (want_rel_mouse) pending_mouse_dx += mx;
    else pending_mouse_dx = 0.f;
    int todo = 0;
    if (!menu::IsOpen()) {
      while (now >= next && todo < 4) { next += uint64_t(frame_ns); ++todo; }
      if (now > next + uint64_t(frame_ns * 8)) next = now;
    }
    for (int k = 0; k < todo; ++k) {
      const bool* keys = SDL_GetKeyboardState(nullptr);
      uint16_t btns = ReadPad(pad, keys) | scripted(frame);
      if (want_rel_mouse) {
        if (mouse_btns & SDL_BUTTON_LMASK) btns |= uint16_t(1u << lr::B);
        if (mouse_btns & SDL_BUTTON_RMASK) btns |= uint16_t(1u << lr::A);
      }
      lr::SetButtons(btns);
      float sx = pad ? SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.f : 0.f;
      if (autoplay >= 0 && frame >= autoplay) sx = (frame / 90) % 2 ? 0.7f : -0.7f;
      const bool left = controls::DirHeld(controls::kLeft) ||
                        (pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT));
      const bool right = controls::DirHeld(controls::kRight) ||
                         (pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT));
      const float mdx = (k == 0) ? pending_mouse_dx : 0.f;
      if (k == 0) pending_mouse_dx = 0.f;
      lr::SetMouse(spinner.Step(std::clamp(sx, -1.f, 1.f), left, right, settings::Num("spinner_speed", 1.0), mdx,
                                want_rel_mouse ? mouse_speed : 0.0, SpinnerReverseInGame()),
                   0);
      for (auto& s : loadstates)
        if (s.frame == frame && !LoadStateFile(s.path)) std::fprintf(stderr, "loadstate %s failed\n", s.path.c_str());
      lr::RunFrame();
      if (lines_fn) {
        t81_vectors::Frame vf;
        vf.lines = lines_fn(&vf.count, nullptr, nullptr);
        t81_vectors::NewFrame(vf);
      }
      ++frame;
      auto& au = lr::Audio();
      if (audio && !au.empty()) {
        if (SDL_GetAudioStreamQueued(audio) > int(lr::SampleRate()) * 4 / 10) SDL_ClearAudioStream(audio);
        volume::Put(audio, au.data(), au.size());
      }
      au.clear();
      for (auto& s : shots)
        if (s.frame == frame - 1) WriteBmp(s.path, lr::LastFrame());
      if (frames >= 0 && frame >= frames) running = false;
    }
    // Our vectors (default) or MAME's rasterised picture (vector_renderer 0, or a core without the line export).
    const bool own_vectors = lines_fn && settings::Num("vector_renderer", 1) != 0;
    const lr::Frame& f = lr::LastFrame();
    if (f.width && !own_vectors) {
      if (!tex || tw != f.width || th != f.height) {
        if (tex) SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, int(f.width), int(f.height));
        tw = f.width;
        th = f.height;
      }
      SDL_UpdateTexture(tex, nullptr, f.pixels.data(), int(f.width * 4));
      SDL_SetTextureScaleMode(tex, settings::Str("picture_filter", "smooth") == "sharp" ? SDL_SCALEMODE_NEAREST
                                                                                         : SDL_SCALEMODE_LINEAR);
    }
    int ww = 0, wh = 0;
    SDL_GetRenderOutputSize(ren, &ww, &wh);
    if (ww <= 0 || wh <= 0) {
      SDL_Delay(16);
      continue;
    }
    // CRT (setting crt): the picture is drawn into a window-sized texture, then through the CRT shader. The scanlines
    // and mask follow 480 lines (a vector monitor has none of its own; MAME's raster of it is 480 lines high).
    crt::LoadSettings();
    const bool use_crt = crt::Mode() > 0 && ww > 0 && wh > 0;
    if (use_crt) {
      float sw = 0, sh = 0;
      if (crt_scene) SDL_GetTextureSize(crt_scene, &sw, &sh);
      if (!crt_scene || int(sw) != ww || int(sh) != wh) {
        if (crt_scene) SDL_DestroyTexture(crt_scene);
        crt_scene = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, ww, wh);
        if (crt_scene) SDL_SetTextureScaleMode(crt_scene, SDL_SCALEMODE_LINEAR);
      }
      if (crt_scene) SDL_SetRenderTarget(ren, crt_scene);
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    const uint64_t draw_now = SDL_GetTicksNS();
    static uint64_t last_draw = draw_now;
    if (own_vectors) {
      t81_vectors::Draw(ren, ww, wh, float(draw_now - last_draw) / 1e9f);
    } else if (tex) {   // the core's aspect (the picture's own when it gives none), as big as fits
      const float aspect = lr::AspectRatio() > 0 ? float(lr::AspectRatio()) : float(tw) / float(th);
      float h = float(wh), w = h * aspect;
      if (w > ww) { w = float(ww); h = w / aspect; }
      SDL_FRect dst{(ww - w) / 2, (wh - h) / 2, w, h};
      SDL_RenderTexture(ren, tex, nullptr, &dst);
    }
    last_draw = draw_now;
    if (use_crt && crt_scene) {
      SDL_SetRenderTarget(ren, nullptr);
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderClear(ren);
      crt::DrawPicture(ren, crt_scene, SDL_FRect{0, 0, float(ww), float(wh)}, 480.f * ww / wh, 480.f);
    }
    if (menu::Shown()) menu::Draw(ren, ww, wh);
    menu::DrawToast(ren, ww, wh, SDL_GetTicksNS());
    if (menu_test && presents == 0) menu::Open(menu_test == 2);
    for (auto& s : frameshots)
      if (s.frame >= 0 && frame > s.frame) {   // the first present after game frame F
        if (SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr)) {
          SDL_SaveBMP(sf, s.path.c_str());
          SDL_DestroySurface(sf);
        }
        s.frame = -1;
        if (std::all_of(frameshots.begin(), frameshots.end(), [](const Shot& x) { return x.frame < 0; })) running = false;
      }
    if (winshot_at >= 0 && presents == winshot_at) {
      if (SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr)) {
        if (!SDL_SaveBMP(sf, winshot_file.c_str())) std::fprintf(stderr, "winshot: %s\n", SDL_GetError());
        SDL_DestroySurface(sf);
      }
      running = false;
    }
    ++presents;
    SDL_RenderPresent(ren);
  }
  if (audio) SDL_DestroyAudioStream(audio);
  if (tex) SDL_DestroyTexture(tex);
  lr::Unload();
  t81_vectors::Shutdown();
  if (crt_scene) SDL_DestroyTexture(crt_scene);
  crt::Shutdown();
  SDL_DestroyRenderer(ren);
  dock_window.Reset();
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
