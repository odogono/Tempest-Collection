// lr_host.cpp - see lr_host.h.
#include "lr_host.h"

#include <SDL3/SDL.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <SDL3/SDL_opengl.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <type_traits>
#include <vector>

// Use the vendored libretro header in virtualjaguar rather than vita3k-libretro (which is an optional clone).
#include "../third_party/virtualjaguar/libretro-common/include/libretro.h"

#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "../third_party/libretro/libretro_vulkan.h"
#include "path_util.h"
#endif

namespace lr {
namespace {

struct Core {
  SDL_SharedObject* dll = nullptr;
  std::string loaded_path;
  bool game_loaded = false;
  void (*set_environment)(retro_environment_t) = nullptr;
  void (*set_video_refresh)(retro_video_refresh_t) = nullptr;
  void (*set_audio_sample)(retro_audio_sample_t) = nullptr;
  void (*set_audio_sample_batch)(retro_audio_sample_batch_t) = nullptr;
  void (*set_input_poll)(retro_input_poll_t) = nullptr;
  void (*set_input_state)(retro_input_state_t) = nullptr;
  void (*init)() = nullptr;
  void (*deinit)() = nullptr;
  void (*get_system_av_info)(retro_system_av_info*) = nullptr;
  bool (*load_game)(const retro_game_info*) = nullptr;
  void (*unload_game)() = nullptr;
  void (*run)() = nullptr;
  size_t (*serialize_size)() = nullptr;
  bool (*serialize)(void*, size_t) = nullptr;
  bool (*unserialize)(const void*, size_t) = nullptr;
} g_core;

retro_system_av_info g_av{};
#if defined(_WIN32) || (defined(__APPLE__) && defined(LR_HOST_VULKAN))
retro_hw_render_callback g_hw{};
bool g_hw_requested = false;
#endif
std::string g_system_dir, g_save_dir;
std::map<std::string, std::string> g_options;
std::map<std::string, std::string> g_option_defaults;   // what the core declared (SET_CORE_OPTIONS*, SET_VARIABLES)

template <typename Def> void RememberDefaults(const Def* d) {
  for (; d && d->key; ++d)
    if (d->default_value) g_option_defaults.try_emplace(d->key, d->default_value);
    else if (d->values[0].value) g_option_defaults.try_emplace(d->key, d->values[0].value);
}
bool g_options_changed = false;
uint16_t g_buttons = 0;
int g_sticks[4] = {};
int g_mouse[2] = {};   // relative mouse movement for the coming frame
struct { bool down; int16_t x, y; } g_touch = {};   // a touch on the picture (RETRO_DEVICE_POINTER, -0x7FFF..0x7FFF)
Frame g_frame;
std::vector<int16_t> g_audio;
std::string g_message;
unsigned g_message_serial = 0;
uint64_t g_new_frames = 0;   // pictures the core handed over (not dupes)
Perf g_perf;                 // the last RunFrame's timings (txk --perf)
bool g_cpu_readback = true;  // GL pictures into g_frame.pixels at once (off: ReadBack / BlitTo)
bool g_gl_frame = false;     // the last picture is in g_fbo
unsigned g_rotation = 0;     // SET_ROTATION

// OpenGL 4.4 core profile HW rendering is Windows-only (for Vita3K / txk). macOS caps OpenGL at 4.1 and MAME (t81)
// is a pure software core; Vulkan/MoltenVK HW render for TxK will be evaluated separately in Issue #7.
#ifdef _WIN32
// GL: a hidden window's 4.4 core context, an FBO with an RGBA8 colour texture as big as the core's largest picture.
SDL_Window* g_glwin = nullptr;
SDL_GLContext g_gl = nullptr;
GLuint g_fbo = 0, g_fbtex = 0;
GLuint g_blit_fbo = 0;   // BlitTo's draw framebuffer (the other context's texture attached)
int g_fbw = 0, g_fbh = 0;

PFNGLGENFRAMEBUFFERSPROC pglGenFramebuffers;
PFNGLBINDFRAMEBUFFERPROC pglBindFramebuffer;
PFNGLFRAMEBUFFERTEXTURE2DPROC pglFramebufferTexture2D;
PFNGLCHECKFRAMEBUFFERSTATUSPROC pglCheckFramebufferStatus;
PFNGLDELETEFRAMEBUFFERSPROC pglDeleteFramebuffers;
void(APIENTRY* pglGenTextures)(GLsizei, GLuint*);
void(APIENTRY* pglBindTexture)(GLenum, GLuint);
void(APIENTRY* pglTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
void(APIENTRY* pglTexParameteri)(GLenum, GLenum, GLint);
void(APIENTRY* pglReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
void(APIENTRY* pglDeleteTextures)(GLsizei, const GLuint*);
void(APIENTRY* pglPixelStorei)(GLenum, GLint);
const GLubyte*(APIENTRY* pglGetString)(GLenum);
void(APIENTRY* pglFinish)();
void(APIENTRY* pglFlush)();
PFNGLBLITFRAMEBUFFERPROC pglBlitFramebuffer;

template <typename T> bool Proc(T& f, const char* name) {
  f = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
  return f != nullptr;
}

bool CreateContext(std::string* err) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  g_glwin = SDL_CreateWindow("lr-gl", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!g_glwin) { *err = std::string("GL window: ") + SDL_GetError(); return false; }
  g_gl = SDL_GL_CreateContext(g_glwin);
  if (!g_gl) { *err = std::string("OpenGL 4.4 core context: ") + SDL_GetError(); return false; }
  SDL_GL_MakeCurrent(g_glwin, g_gl);
  bool ok = Proc(pglGenFramebuffers, "glGenFramebuffers") && Proc(pglBindFramebuffer, "glBindFramebuffer") &&
            Proc(pglFramebufferTexture2D, "glFramebufferTexture2D") &&
            Proc(pglCheckFramebufferStatus, "glCheckFramebufferStatus") &&
            Proc(pglDeleteFramebuffers, "glDeleteFramebuffers") && Proc(pglGenTextures, "glGenTextures") &&
            Proc(pglBindTexture, "glBindTexture") && Proc(pglTexImage2D, "glTexImage2D") &&
            Proc(pglTexParameteri, "glTexParameteri") && Proc(pglReadPixels, "glReadPixels") &&
            Proc(pglDeleteTextures, "glDeleteTextures") && Proc(pglPixelStorei, "glPixelStorei") &&
            Proc(pglGetString, "glGetString") && Proc(pglFinish, "glFinish") && Proc(pglFlush, "glFlush") &&
            Proc(pglBlitFramebuffer, "glBlitFramebuffer");
  if (!ok) { *err = "GL: missing entry points"; return false; }
  std::fprintf(stderr, "lr host: GL %s on %s\n", reinterpret_cast<const char*>(pglGetString(GL_VERSION)),
               reinterpret_cast<const char*>(pglGetString(GL_RENDERER)));
  return true;
}

// The FBO the core draws into, at least w x h (grown when the core reports a bigger picture).
bool SizeFramebuffer(int w, int h) {
  if (w <= g_fbw && h <= g_fbh && g_fbo) return true;
  SDL_GL_MakeCurrent(g_glwin, g_gl);
  if (!g_fbtex) pglGenTextures(1, &g_fbtex);
  pglBindTexture(GL_TEXTURE_2D, g_fbtex);
  pglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  pglBindTexture(GL_TEXTURE_2D, 0);
  if (!g_fbo) pglGenFramebuffers(1, &g_fbo);
  pglBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  pglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fbtex, 0);
  const GLenum st = pglCheckFramebufferStatus(GL_FRAMEBUFFER);
  pglBindFramebuffer(GL_FRAMEBUFFER, 0);
  g_fbw = w;
  g_fbh = h;
  return st == GL_FRAMEBUFFER_COMPLETE;
}

void DestroyContext() {
  if (g_gl) {
    SDL_GL_MakeCurrent(g_glwin, g_gl);
    if (g_fbo) pglDeleteFramebuffers(1, &g_fbo);
    if (g_fbtex) pglDeleteTextures(1, &g_fbtex);
    if (g_blit_fbo) pglDeleteFramebuffers(1, &g_blit_fbo);
    g_fbo = g_fbtex = g_blit_fbo = 0;
    g_gl_frame = false;
    SDL_GL_DestroyContext(g_gl);
    g_gl = nullptr;
  }
  if (g_glwin) SDL_DestroyWindow(g_glwin);
  g_glwin = nullptr;
}

uintptr_t GetFramebuffer() { return g_fbo; }
retro_proc_address_t GetProcAddress_(const char* sym) {
  return reinterpret_cast<retro_proc_address_t>(SDL_GL_GetProcAddress(sym));
}
#endif  // _WIN32

#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
// Direct libMoltenVK.dylib offscreen Vulkan 1.1 host + staging-buffer readback into lr::Frame (ADR 0002).
struct VkHost {
  SDL_SharedObject* lib = nullptr;
  PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
  PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queue_family = 0;

  // Instance entry points
  PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
  PFN_vkCreateInstance CreateInstance = nullptr;
  PFN_vkDestroyInstance DestroyInstance = nullptr;
  PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
  PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
  PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;

  // Device entry points
  PFN_vkDestroyDevice DestroyDevice = nullptr;
  PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
  PFN_vkCreateCommandPool CreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
  PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
  PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
  PFN_vkCreateBuffer CreateBuffer = nullptr;
  PFN_vkDestroyBuffer DestroyBuffer = nullptr;
  PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
  PFN_vkAllocateMemory AllocateMemory = nullptr;
  PFN_vkFreeMemory FreeMemory = nullptr;
  PFN_vkBindBufferMemory BindBufferMemory = nullptr;
  PFN_vkMapMemory MapMemory = nullptr;
  PFN_vkUnmapMemory UnmapMemory = nullptr;
  PFN_vkCreateFence CreateFence = nullptr;
  PFN_vkDestroyFence DestroyFence = nullptr;
  PFN_vkWaitForFences WaitForFences = nullptr;
  PFN_vkResetFences ResetFences = nullptr;
  PFN_vkQueueSubmit QueueSubmit = nullptr;

  // Offscreen readback resources
  VkCommandPool cmd_pool = VK_NULL_HANDLE;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  VkBuffer staging_buf = VK_NULL_HANDLE;
  VkDeviceMemory staging_mem = VK_NULL_HANDLE;
  void* staging_mapped = nullptr;
  size_t staging_cap = 0;

  std::mutex queue_mutex;
  const retro_vulkan_image* current_image = nullptr;
  std::vector<VkSemaphore> wait_semaphores;
  VkSemaphore signal_semaphore = VK_NULL_HANDLE;
  uint32_t sync_index = 0;
  bool core_created_device = false;

  retro_hw_render_context_negotiation_interface_vulkan negotiation{};
  bool has_negotiation = false;
  retro_hw_render_interface_vulkan iface{};
} g_vk;

// Libretro Vulkan contract: set_image is invoked synchronously on the retro_run thread immediately before
// video_cb(RETRO_HW_FRAME_BUFFER_VALID, ...) (verified in Vita3K libretro_vita3k.cpp).
void VkSetImage(void*, const retro_vulkan_image* image, uint32_t num_semaphores, const VkSemaphore* semaphores,
                uint32_t) {
  g_vk.current_image = image;
  g_vk.wait_semaphores.clear();
  if (semaphores && num_semaphores > 0) {
    g_vk.wait_semaphores.reserve(num_semaphores);
    for (uint32_t i = 0; i < num_semaphores; ++i)
      if (semaphores[i] != VK_NULL_HANDLE) g_vk.wait_semaphores.push_back(semaphores[i]);
  }
}
uint32_t VkGetSyncIndex(void*) { return g_vk.sync_index; }
uint32_t VkGetSyncIndexMask(void*) { return 0x3u; }
void VkSetCommandBuffers(void*, uint32_t, const VkCommandBuffer*) {}
void VkWaitSyncIndex(void*) {}
void VkLockQueue(void*) { g_vk.queue_mutex.lock(); }
void VkUnlockQueue(void*) { g_vk.queue_mutex.unlock(); }
void VkSetSignalSemaphore(void*, VkSemaphore semaphore) { g_vk.signal_semaphore = semaphore; }

void VkReleaseStaging() {
  if (!g_vk.device) return;
  if (g_vk.staging_mapped && g_vk.UnmapMemory) {
    g_vk.UnmapMemory(g_vk.device, g_vk.staging_mem);
    g_vk.staging_mapped = nullptr;
  }
  if (g_vk.staging_buf && g_vk.DestroyBuffer) {
    g_vk.DestroyBuffer(g_vk.device, g_vk.staging_buf, nullptr);
    g_vk.staging_buf = VK_NULL_HANDLE;
  }
  if (g_vk.staging_mem && g_vk.FreeMemory) {
    g_vk.FreeMemory(g_vk.device, g_vk.staging_mem, nullptr);
    g_vk.staging_mem = VK_NULL_HANDLE;
  }
  g_vk.staging_cap = 0;
}

uint32_t VkFindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags flags) {
  VkPhysicalDeviceMemoryProperties mp{};
  g_vk.GetPhysicalDeviceMemoryProperties(g_vk.gpu, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
    if ((type_bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & flags) == flags) return i;
  return UINT32_MAX;
}

bool VkEnsureStaging(size_t bytes) {
  if (bytes <= g_vk.staging_cap && g_vk.staging_buf && g_vk.staging_mapped) return true;
  VkReleaseStaging();

  VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = bytes;
  bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (g_vk.CreateBuffer(g_vk.device, &bci, nullptr, &g_vk.staging_buf) != VK_SUCCESS) {
    VkReleaseStaging();
    return false;
  }

  VkMemoryRequirements req{};
  g_vk.GetBufferMemoryRequirements(g_vk.device, g_vk.staging_buf, &req);
  const uint32_t mem_idx =
      VkFindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (mem_idx == UINT32_MAX) {
    VkReleaseStaging();
    return false;
  }

  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = mem_idx;
  if (g_vk.AllocateMemory(g_vk.device, &mai, nullptr, &g_vk.staging_mem) != VK_SUCCESS ||
      g_vk.BindBufferMemory(g_vk.device, g_vk.staging_buf, g_vk.staging_mem, 0) != VK_SUCCESS ||
      g_vk.MapMemory(g_vk.device, g_vk.staging_mem, 0, bytes, 0, &g_vk.staging_mapped) != VK_SUCCESS) {
    VkReleaseStaging();
    return false;
  }
  g_vk.staging_cap = bytes;
  return true;
}

void DestroyVulkanContext() {
  if (g_vk.device) {
    if (g_vk.DeviceWaitIdle) {
      std::lock_guard<std::mutex> lock(g_vk.queue_mutex);
      g_vk.DeviceWaitIdle(g_vk.device);
    }
    VkReleaseStaging();
    if (g_vk.fence && g_vk.DestroyFence) g_vk.DestroyFence(g_vk.device, g_vk.fence, nullptr);
    if (g_vk.cmd_pool && g_vk.DestroyCommandPool) g_vk.DestroyCommandPool(g_vk.device, g_vk.cmd_pool, nullptr);
    if (g_vk.core_created_device && g_vk.has_negotiation && g_vk.negotiation.destroy_device)
      g_vk.negotiation.destroy_device();
    if (g_vk.DestroyDevice) g_vk.DestroyDevice(g_vk.device, nullptr);
  }
  if (g_vk.instance && g_vk.DestroyInstance) g_vk.DestroyInstance(g_vk.instance, nullptr);

  // Keep g_vk.lib loaded until process exit (same reason as the core dylib).
  SDL_SharedObject* lib = g_vk.lib;
  PFN_vkGetInstanceProcAddr gipa = g_vk.get_instance_proc_addr;
  g_vk.current_image = nullptr;
  g_vk.wait_semaphores.clear();
  g_vk.signal_semaphore = VK_NULL_HANDLE;
  g_vk.instance = VK_NULL_HANDLE;
  g_vk.gpu = VK_NULL_HANDLE;
  g_vk.device = VK_NULL_HANDLE;
  g_vk.queue = VK_NULL_HANDLE;
  g_vk.queue_family = 0;
  g_vk.cmd_pool = VK_NULL_HANDLE;
  g_vk.cmd = VK_NULL_HANDLE;
  g_vk.fence = VK_NULL_HANDLE;
  g_vk.staging_buf = VK_NULL_HANDLE;
  g_vk.staging_mem = VK_NULL_HANDLE;
  g_vk.staging_mapped = nullptr;
  g_vk.staging_cap = 0;
  g_vk.sync_index = 0;
  g_vk.core_created_device = false;
  g_vk.has_negotiation = false;
  g_vk.negotiation = {};
  g_vk.iface = {};
  g_vk.lib = lib;
  g_vk.get_instance_proc_addr = gipa;
}

bool CreateVulkanContext(std::string* err) {
  auto fail = [&](const std::string& m) {
    DestroyVulkanContext();
    if (err) *err = m;
    return false;
  };
  if (g_vk.device) return true;

  if (!g_vk.lib) {
    const char* env = std::getenv("LR_MOLTENVK_PATH");
    const char* base_raw = SDL_GetBasePath();
    std::vector<std::string> candidates;
    for (const auto& p : path_util::RuntimeLibraryCandidates(base_raw ? std::filesystem::path(base_raw) : std::filesystem::path{},
                                                             "libMoltenVK.dylib", env ? env : "")) {
      candidates.push_back(p.string());
    }
    candidates.push_back("libMoltenVK.dylib");

    for (const auto& path : candidates) {
      g_vk.lib = SDL_LoadObject(path.c_str());
      if (g_vk.lib) {
        std::fprintf(stderr, "lr host: loaded Vulkan/MoltenVK from %s\n", path.c_str());
        break;
      }
    }
    if (!g_vk.lib) return fail(std::string("Vulkan: failed to load libMoltenVK.dylib: ") + SDL_GetError());
  }

  g_vk.get_instance_proc_addr =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_LoadFunction(g_vk.lib, "vkGetInstanceProcAddr"));
  if (!g_vk.get_instance_proc_addr) return fail("Vulkan: missing vkGetInstanceProcAddr");

  auto global_proc = [&](auto& fn, const char* name) {
    fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(g_vk.get_instance_proc_addr(VK_NULL_HANDLE, name));
    return fn != nullptr;
  };
  if (!global_proc(g_vk.EnumerateInstanceExtensionProperties, "vkEnumerateInstanceExtensionProperties") ||
      !global_proc(g_vk.CreateInstance, "vkCreateInstance"))
    return fail("Vulkan: missing global entry points");

  uint32_t ext_count = 0;
  if (g_vk.EnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr) != VK_SUCCESS)
    return fail("Vulkan: vkEnumerateInstanceExtensionProperties failed");
  std::vector<VkExtensionProperties> avail_inst_exts(ext_count);
  if (ext_count > 0) g_vk.EnumerateInstanceExtensionProperties(nullptr, &ext_count, avail_inst_exts.data());
  auto has_inst_ext = [&](const char* name) {
    for (const auto& e : avail_inst_exts)
      if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
  };

  std::vector<const char*> inst_exts;
  VkInstanceCreateFlags inst_flags = 0;
  if (has_inst_ext("VK_KHR_surface")) inst_exts.push_back("VK_KHR_surface");
  if (has_inst_ext("VK_EXT_metal_surface")) inst_exts.push_back("VK_EXT_metal_surface");
  if (has_inst_ext("VK_KHR_get_physical_device_properties2"))
    inst_exts.push_back("VK_KHR_get_physical_device_properties2");
  if (has_inst_ext("VK_KHR_portability_enumeration")) {
    inst_exts.push_back("VK_KHR_portability_enumeration");
    inst_flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  }

  VkApplicationInfo default_app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  default_app.pApplicationName = "TempestCollection";
  default_app.pEngineName = "lr_host";
  default_app.apiVersion = VK_MAKE_API_VERSION(0, 1, 1, 0);
  const VkApplicationInfo* app_info =
      (g_vk.has_negotiation && g_vk.negotiation.get_application_info) ? g_vk.negotiation.get_application_info() : nullptr;
  if (!app_info) app_info = &default_app;

  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.flags = inst_flags;
  ici.pApplicationInfo = app_info;
  ici.enabledExtensionCount = uint32_t(inst_exts.size());
  ici.ppEnabledExtensionNames = inst_exts.data();
  const VkResult vr = g_vk.CreateInstance(&ici, nullptr, &g_vk.instance);
  if (vr != VK_SUCCESS) return fail("Vulkan: vkCreateInstance failed (" + std::to_string(vr) + ")");

  auto inst_proc = [&](auto& fn, const char* name) {
    fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(g_vk.get_instance_proc_addr(g_vk.instance, name));
    return fn != nullptr;
  };
  if (!inst_proc(g_vk.DestroyInstance, "vkDestroyInstance") ||
      !inst_proc(g_vk.EnumeratePhysicalDevices, "vkEnumeratePhysicalDevices") ||
      !inst_proc(g_vk.EnumerateDeviceExtensionProperties, "vkEnumerateDeviceExtensionProperties") ||
      !inst_proc(g_vk.GetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties") ||
      !inst_proc(g_vk.GetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties") ||
      !inst_proc(g_vk.get_device_proc_addr, "vkGetDeviceProcAddr"))
    return fail("Vulkan: missing instance entry points");

  uint32_t gpu_count = 0;
  if (g_vk.EnumeratePhysicalDevices(g_vk.instance, &gpu_count, nullptr) != VK_SUCCESS || gpu_count == 0)
    return fail("Vulkan: no physical devices found");
  std::vector<VkPhysicalDevice> gpus(gpu_count);
  if (g_vk.EnumeratePhysicalDevices(g_vk.instance, &gpu_count, gpus.data()) != VK_SUCCESS || gpu_count == 0)
    return fail("Vulkan: vkEnumeratePhysicalDevices failed");
  g_vk.gpu = gpus[0];

  VkPhysicalDeviceProperties props{};
  g_vk.GetPhysicalDeviceProperties(g_vk.gpu, &props);
  std::fprintf(stderr, "lr host: Vulkan GPU: %s (API %u.%u.%u)\n", props.deviceName,
               VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
               VK_API_VERSION_PATCH(props.apiVersion));

  uint32_t dev_ext_count = 0;
  g_vk.EnumerateDeviceExtensionProperties(g_vk.gpu, nullptr, &dev_ext_count, nullptr);
  std::vector<VkExtensionProperties> avail_dev_exts(dev_ext_count);
  if (dev_ext_count > 0)
    g_vk.EnumerateDeviceExtensionProperties(g_vk.gpu, nullptr, &dev_ext_count, avail_dev_exts.data());
  std::vector<const char*> req_dev_exts;
  for (const auto& e : avail_dev_exts)
    if (std::strcmp(e.extensionName, "VK_KHR_portability_subset") == 0) {
      req_dev_exts.push_back("VK_KHR_portability_subset");
      break;
    }

  if (!g_vk.has_negotiation || !g_vk.negotiation.create_device)
    return fail("Vulkan: core did not provide create_device negotiation callback");

  retro_vulkan_context ctx{};
  if (!g_vk.negotiation.create_device(&ctx, g_vk.instance, g_vk.gpu, VK_NULL_HANDLE, g_vk.get_instance_proc_addr,
                                      req_dev_exts.data(), unsigned(req_dev_exts.size()), nullptr, 0, nullptr))
    return fail("Vulkan: core create_device failed");

  g_vk.core_created_device = true;
  g_vk.gpu = ctx.gpu;
  g_vk.device = ctx.device;
  g_vk.queue = ctx.queue;
  g_vk.queue_family = ctx.queue_family_index;

  auto dev_proc = [&](auto& fn, const char* name) {
    fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(g_vk.get_device_proc_addr(g_vk.device, name));
    return fn != nullptr;
  };
  const bool ok = dev_proc(g_vk.DestroyDevice, "vkDestroyDevice") &&
                  dev_proc(g_vk.DeviceWaitIdle, "vkDeviceWaitIdle") &&
                  dev_proc(g_vk.CreateCommandPool, "vkCreateCommandPool") &&
                  dev_proc(g_vk.DestroyCommandPool, "vkDestroyCommandPool") &&
                  dev_proc(g_vk.AllocateCommandBuffers, "vkAllocateCommandBuffers") &&
                  dev_proc(g_vk.ResetCommandBuffer, "vkResetCommandBuffer") &&
                  dev_proc(g_vk.BeginCommandBuffer, "vkBeginCommandBuffer") &&
                  dev_proc(g_vk.EndCommandBuffer, "vkEndCommandBuffer") &&
                  dev_proc(g_vk.CmdPipelineBarrier, "vkCmdPipelineBarrier") &&
                  dev_proc(g_vk.CmdCopyImageToBuffer, "vkCmdCopyImageToBuffer") &&
                  dev_proc(g_vk.CreateBuffer, "vkCreateBuffer") &&
                  dev_proc(g_vk.DestroyBuffer, "vkDestroyBuffer") &&
                  dev_proc(g_vk.GetBufferMemoryRequirements, "vkGetBufferMemoryRequirements") &&
                  dev_proc(g_vk.AllocateMemory, "vkAllocateMemory") &&
                  dev_proc(g_vk.FreeMemory, "vkFreeMemory") &&
                  dev_proc(g_vk.BindBufferMemory, "vkBindBufferMemory") &&
                  dev_proc(g_vk.MapMemory, "vkMapMemory") &&
                  dev_proc(g_vk.UnmapMemory, "vkUnmapMemory") &&
                  dev_proc(g_vk.CreateFence, "vkCreateFence") &&
                  dev_proc(g_vk.DestroyFence, "vkDestroyFence") &&
                  dev_proc(g_vk.WaitForFences, "vkWaitForFences") &&
                  dev_proc(g_vk.ResetFences, "vkResetFences") &&
                  dev_proc(g_vk.QueueSubmit, "vkQueueSubmit");
  if (!ok) return fail("Vulkan: missing device entry points");

  VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pci.queueFamilyIndex = g_vk.queue_family;
  if (g_vk.CreateCommandPool(g_vk.device, &pci, nullptr, &g_vk.cmd_pool) != VK_SUCCESS)
    return fail("Vulkan: vkCreateCommandPool failed");

  VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cbai.commandPool = g_vk.cmd_pool;
  cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cbai.commandBufferCount = 1;
  if (g_vk.AllocateCommandBuffers(g_vk.device, &cbai, &g_vk.cmd) != VK_SUCCESS)
    return fail("Vulkan: vkAllocateCommandBuffers failed");

  VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (g_vk.CreateFence(g_vk.device, &fci, nullptr, &g_vk.fence) != VK_SUCCESS)
    return fail("Vulkan: vkCreateFence failed");

  g_vk.iface = {};
  g_vk.iface.interface_type = RETRO_HW_RENDER_INTERFACE_VULKAN;
  g_vk.iface.interface_version = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
  g_vk.iface.handle = &g_vk;
  g_vk.iface.instance = g_vk.instance;
  g_vk.iface.gpu = g_vk.gpu;
  g_vk.iface.device = g_vk.device;
  g_vk.iface.get_device_proc_addr = g_vk.get_device_proc_addr;
  g_vk.iface.get_instance_proc_addr = g_vk.get_instance_proc_addr;
  g_vk.iface.queue = g_vk.queue;
  g_vk.iface.queue_index = g_vk.queue_family;
  g_vk.iface.set_image = VkSetImage;
  g_vk.iface.get_sync_index = VkGetSyncIndex;
  g_vk.iface.get_sync_index_mask = VkGetSyncIndexMask;
  g_vk.iface.set_command_buffers = VkSetCommandBuffers;
  g_vk.iface.wait_sync_index = VkWaitSyncIndex;
  g_vk.iface.lock_queue = VkLockQueue;
  g_vk.iface.unlock_queue = VkUnlockQueue;
  g_vk.iface.set_signal_semaphore = VkSetSignalSemaphore;
  return true;
}

void ReadbackVulkanFrame(unsigned w, unsigned h) {
  auto clear_sems = [] {
    g_vk.wait_semaphores.clear();
    g_vk.signal_semaphore = VK_NULL_HANDLE;
  };
  if (!g_vk.device || !g_vk.current_image || !g_vk.current_image->create_info.image) {
    clear_sems();
    return;
  }
  const size_t bytes = size_t(w) * h * 4;
  if (!VkEnsureStaging(bytes)) {
    std::fprintf(stderr, "lr host: Vulkan staging allocation failed (%ux%u)\n", w, h);
    clear_sems();
    return;
  }

  const VkImage img = g_vk.current_image->create_info.image;
  const VkImageLayout orig_layout = g_vk.current_image->image_layout;

  if (g_vk.ResetCommandBuffer(g_vk.cmd, 0) != VK_SUCCESS) {
    clear_sems();
    return;
  }
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (g_vk.BeginCommandBuffer(g_vk.cmd, &bi) != VK_SUCCESS) {
    clear_sems();
    return;
  }

  VkImageMemoryBarrier b1{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b1.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b1.oldLayout = orig_layout;
  b1.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b1.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b1.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b1.image = img;
  b1.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  g_vk.CmdPipelineBarrier(
      g_vk.cmd,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b1);

  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {w, h, 1};
  g_vk.CmdCopyImageToBuffer(g_vk.cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_vk.staging_buf, 1, &region);

  // Make transfer writes into the staging buffer visible to subsequent host reads after the fence wait.
  VkBufferMemoryBarrier buf_barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  buf_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  buf_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  buf_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.buffer = g_vk.staging_buf;
  buf_barrier.offset = 0;
  buf_barrier.size = bytes;

  VkImageMemoryBarrier b2 = b1;
  b2.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b2.newLayout = orig_layout;
  g_vk.CmdPipelineBarrier(g_vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                          &buf_barrier, 1, &b2);

  if (g_vk.EndCommandBuffer(g_vk.cmd) != VK_SUCCESS) {
    clear_sems();
    return;
  }

  std::vector<VkPipelineStageFlags> wait_stages(g_vk.wait_semaphores.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  if (!g_vk.wait_semaphores.empty()) {
    si.waitSemaphoreCount = uint32_t(g_vk.wait_semaphores.size());
    si.pWaitSemaphores = g_vk.wait_semaphores.data();
    si.pWaitDstStageMask = wait_stages.data();
  }
  si.commandBufferCount = 1;
  si.pCommandBuffers = &g_vk.cmd;
  if (g_vk.signal_semaphore != VK_NULL_HANDLE) {
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &g_vk.signal_semaphore;
  }

  VkResult submit_res = VK_SUCCESS;
  {
    std::lock_guard<std::mutex> lock(g_vk.queue_mutex);
    submit_res = g_vk.QueueSubmit(g_vk.queue, 1, &si, g_vk.fence);
  }
  clear_sems();
  if (submit_res != VK_SUCCESS) {
    std::fprintf(stderr, "lr host: vkQueueSubmit failed (%d)\n", int(submit_res));
    return;
  }
  const uint64_t t0 = SDL_GetTicksNS();
  const VkResult wait_res = g_vk.WaitForFences(g_vk.device, 1, &g_vk.fence, VK_TRUE, UINT64_MAX);
  const uint64_t t1 = SDL_GetTicksNS();
  g_vk.ResetFences(g_vk.device, 1, &g_vk.fence);
  if (wait_res != VK_SUCCESS) {
    std::fprintf(stderr, "lr host: vkWaitForFences failed (%d)\n", int(wait_res));
    return;
  }

  ++g_new_frames;
  g_frame.width = w;
  g_frame.height = h;
  g_frame.pixels.resize(size_t(w) * h);
  const auto* src = static_cast<const uint8_t*>(g_vk.staging_mapped);
  const VkFormat fmt = g_vk.current_image->create_info.format;
  const bool bgra = (fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB);
  const bool flip = g_hw.bottom_left_origin;
  if (bgra) {
    for (unsigned y = 0; y < h; ++y) {
      const unsigned sy = flip ? (h - 1 - y) : y;
      std::memcpy(&g_frame.pixels[size_t(y) * w], src + size_t(sy) * w * 4, size_t(w) * 4);
    }
  } else {
    for (unsigned y = 0; y < h; ++y) {
      const unsigned sy = flip ? (h - 1 - y) : y;
      const uint8_t* row = src + size_t(sy) * w * 4;
      uint32_t* dst = &g_frame.pixels[size_t(y) * w];
      for (unsigned x = 0; x < w; ++x) {
        const size_t o = size_t(x) * 4;
        dst[x] = 0xFF000000u | (uint32_t(row[o]) << 16) | (uint32_t(row[o + 1]) << 8) | uint32_t(row[o + 2]);
      }
    }
  }
  const uint64_t t2 = SDL_GetTicksNS();
  g_perf.gpu_wait_ns += t1 - t0;
  g_perf.copy_ns += t2 - t1;
  g_perf.read_back = true;
  g_vk.sync_index = (g_vk.sync_index + 1) & 1u;
}
#endif  // __APPLE__ && LR_HOST_VULKAN

void LogCb(enum retro_log_level level, const char* fmt, ...) {
  static const bool debug = std::getenv("LR_LOG_DEBUG") != nullptr;   // LR_LOG_DEBUG=1: the core's debug lines too
  if (level < RETRO_LOG_INFO && !debug) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
}

void Message(const char* msg) {
  if (!msg) return;
  g_message = msg;
  ++g_message_serial;
  std::fprintf(stderr, "lr message: %s\n", msg);
}

bool EnvCb(unsigned cmd, void* data) {
  switch (cmd) {   // (the constants carry RETRO_ENVIRONMENT_EXPERIMENTAL where theirs do)
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      static_cast<retro_log_callback*>(data)->log = LogCb;
      return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      return *static_cast<const retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      *static_cast<const char**>(data) = g_system_dir.c_str();
      return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      *static_cast<const char**>(data) = g_save_dir.c_str();
      return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
#ifdef _WIN32
      *static_cast<unsigned*>(data) = RETRO_HW_CONTEXT_OPENGL_CORE;
      return true;
#elif defined(__APPLE__) && defined(LR_HOST_VULKAN)
      *static_cast<unsigned*>(data) = RETRO_HW_CONTEXT_VULKAN;
      return true;
#else
      return false;
#endif
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
#ifdef _WIN32
      auto* hw = static_cast<retro_hw_render_callback*>(data);
      if (hw->context_type != RETRO_HW_CONTEXT_OPENGL_CORE) return false;
      if (!g_gl) {
        std::string err;
        if (!CreateContext(&err)) {
          std::fprintf(stderr, "lr host: %s\n", err.c_str());
          return false;
        }
      }
      hw->get_current_framebuffer = GetFramebuffer;
      hw->get_proc_address = GetProcAddress_;
      g_hw = *hw;
      g_hw_requested = true;
      return true;
#elif defined(__APPLE__) && defined(LR_HOST_VULKAN)
      auto* hw = static_cast<retro_hw_render_callback*>(data);
      if (hw->context_type != RETRO_HW_CONTEXT_VULKAN) return false;
      g_hw = *hw;
      g_hw_requested = true;
      return true;
#else
      return false;
#endif
    }
#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
    case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT: {
      auto* sup = static_cast<retro_hw_render_context_negotiation_interface*>(data);
      sup->interface_type = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN;
      sup->interface_version = 1;
      return true;
    }
    case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE: {
      const auto* neg = static_cast<const retro_hw_render_context_negotiation_interface*>(data);
      if (!neg || neg->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN) return false;
      // Only copy v1 fields (matching the interface_version = 1 we advertise) so v1-only cores never read out of bounds.
      const auto* v = static_cast<const retro_hw_render_context_negotiation_interface_vulkan*>(data);
      g_vk.negotiation = {};
      g_vk.negotiation.interface_type = v->interface_type;
      g_vk.negotiation.interface_version = v->interface_version;
      g_vk.negotiation.get_application_info = v->get_application_info;
      g_vk.negotiation.create_device = v->create_device;
      g_vk.negotiation.destroy_device = v->destroy_device;
      g_vk.has_negotiation = true;
      return true;
    }
    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE: {
      if (!g_vk.device) return false;
      *static_cast<const retro_hw_render_interface**>(data) =
          reinterpret_cast<const retro_hw_render_interface*>(&g_vk.iface);
      return true;
    }
#endif
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
      auto* v = static_cast<retro_variable*>(data);
      const std::string key = v->key ? v->key : "";
      auto it = g_options.find(key);
      if (it == g_options.end()) it = g_option_defaults.find(key);   // the default the core declared
      if (it == g_option_defaults.end()) return false;
      v->value = it->second.c_str();
      return true;
    }
    // The cores' option declarations: their defaults are what GET_VARIABLE answers for options we don't set (as
    // RetroArch does; MAME takes a missing answer as an empty value).
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      if (data) RememberDefaults(static_cast<const retro_core_options_v2*>(data)->definitions);
      return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
      if (data && static_cast<const retro_core_options_v2_intl*>(data)->us)
        RememberDefaults(static_cast<const retro_core_options_v2_intl*>(data)->us->definitions);
      return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
      if (data) RememberDefaults(static_cast<const retro_core_option_definition*>(data));
      return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
      if (data) RememberDefaults(static_cast<const retro_core_options_intl*>(data)->us);
      return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:   // "Description; first|second|...": the first value is the default
      for (auto* v = static_cast<const retro_variable*>(data); v && v->key; ++v) {
        std::string vals = v->value ? v->value : "";
        const size_t semi = vals.find("; ");
        vals = semi == std::string::npos ? vals : vals.substr(semi + 2);
        g_option_defaults.try_emplace(v->key, vals.substr(0, vals.find('|')));
      }
      return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      *static_cast<bool*>(data) = g_options_changed;
      g_options_changed = false;
      return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      *static_cast<unsigned*>(data) = 2;
      return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
      *static_cast<unsigned*>(data) = RETRO_LANGUAGE_ENGLISH;
      return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *static_cast<bool*>(data) = true;
      return true;
    case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
      *static_cast<int*>(data) = 3;   // video and audio
      return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
      if (data) *static_cast<bool*>(data) = true;
      return true;
    case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
      *static_cast<unsigned*>(data) = 1;
      return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE:
      Message(static_cast<const retro_message*>(data)->msg);
      return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
      Message(static_cast<const retro_message_ext*>(data)->msg);
      return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: {
      const auto* g = static_cast<const retro_game_geometry*>(data);
      g_av.geometry.base_width = g->base_width;
      g_av.geometry.base_height = g->base_height;
      g_av.geometry.aspect_ratio = g->aspect_ratio;
      return true;
    }
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      g_av = *static_cast<const retro_system_av_info*>(data);
#ifdef _WIN32
      if (g_gl) SizeFramebuffer(int(g_av.geometry.max_width), int(g_av.geometry.max_height));
#endif
      return true;
    case RETRO_ENVIRONMENT_SET_ROTATION:
      g_rotation = *static_cast<const unsigned*>(data) & 3;
      return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
    case RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO:
    case RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE:
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
    case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
      return true;
    default: {
      static std::set<unsigned> told;   // what the core asked for that we don't give (once each)
      if (told.insert(cmd).second)
        std::fprintf(stderr, "lr host: environment %u%s not handled\n", cmd & 0xFFFF,
                     (cmd & RETRO_ENVIRONMENT_EXPERIMENTAL) ? " (experimental)" : "");
      return false;
    }
  }
}

#ifdef _WIN32
// The GL picture in g_fbo (g_frame.width x height) into g_frame.pixels.
void ReadBackGL() {
  const unsigned w = g_frame.width, h = g_frame.height;
  g_frame.pixels.resize(size_t(w) * h);
  // BGRA bytes = XRGB8888 words; bottom-left origin, so flip the rows.
  static std::vector<uint32_t> tmp;
  tmp.resize(size_t(w) * h);
  const uint64_t t0 = SDL_GetTicksNS();
  if (g_perf.on) pglFinish();   // (measured apart: the wait for the GPU, then the copy itself)
  const uint64_t t1 = SDL_GetTicksNS();
  pglBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  pglPixelStorei(GL_PACK_ALIGNMENT, 4);
  pglReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, tmp.data());
  pglBindFramebuffer(GL_FRAMEBUFFER, 0);
  const bool flip = g_hw.bottom_left_origin;
  for (unsigned y = 0; y < h; ++y)
    std::memcpy(&g_frame.pixels[size_t(y) * w], &tmp[size_t(flip ? h - 1 - y : y) * w], size_t(w) * 4);
  const uint64_t t2 = SDL_GetTicksNS();
  g_perf.gpu_wait_ns += t1 - t0;
  g_perf.copy_ns += t2 - t1;
  g_perf.read_back = true;
}
#endif

void VideoCb(const void* data, unsigned w, unsigned h, size_t pitch) {
  if (!data || !w || !h) return;  // dupe: keep the last picture
  if (data == RETRO_HW_FRAME_BUFFER_VALID) {
#ifdef _WIN32
    ++g_new_frames;
    g_frame.width = w;
    g_frame.height = h;
    g_gl_frame = true;
    if (g_cpu_readback) ReadBackGL();
#elif defined(__APPLE__) && defined(LR_HOST_VULKAN)
    ReadbackVulkanFrame(w, h);
#endif
    return;
  }
  ++g_new_frames;
  g_gl_frame = false;
  g_frame.width = w;
  g_frame.height = h;
  g_frame.pixels.resize(size_t(w) * h);
  for (unsigned y = 0; y < h; ++y)
    std::memcpy(&g_frame.pixels[size_t(y) * w], static_cast<const uint8_t*>(data) + y * pitch, size_t(w) * 4);
}

void AudioCb(int16_t l, int16_t r) {
  g_audio.push_back(l);
  g_audio.push_back(r);
}
size_t AudioBatchCb(const int16_t* d, size_t frames) {
  g_audio.insert(g_audio.end(), d, d + frames * 2);
  return frames;
}
void InputPollCb() {}
int16_t InputStateCb(unsigned port, unsigned device, unsigned index, unsigned id) {
  if (port != 0) return 0;
  if (device == RETRO_DEVICE_JOYPAD) {
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return int16_t(g_buttons);
    return id < 16 ? (g_buttons >> id) & 1 : 0;
  }
  if (device == RETRO_DEVICE_MOUSE) {
    if (id == RETRO_DEVICE_ID_MOUSE_X) return int16_t(g_mouse[0]);
    if (id == RETRO_DEVICE_ID_MOUSE_Y) return int16_t(g_mouse[1]);
    return 0;
  }
  if (device == RETRO_DEVICE_POINTER) {   // one touch (index 0): the Vita's front touchscreen in the Vita3K core
    if (index != 0 || !g_touch.down) return 0;
    if (id == RETRO_DEVICE_ID_POINTER_PRESSED || id == RETRO_DEVICE_ID_POINTER_COUNT) return 1;
    if (id == RETRO_DEVICE_ID_POINTER_X) return g_touch.x;
    if (id == RETRO_DEVICE_ID_POINTER_Y) return g_touch.y;
    return 0;
  }
  if (device == RETRO_DEVICE_ANALOG && index <= RETRO_DEVICE_INDEX_ANALOG_RIGHT && id <= RETRO_DEVICE_ID_ANALOG_Y)
    return int16_t(g_sticks[index * 2 + id]);
  return 0;
}

template <typename T> bool Sym(T& f, const char* name) {
  f = reinterpret_cast<T>(SDL_LoadFunction(g_core.dll, name));
  return f != nullptr;
}

}  // namespace

void SetOption(const std::string& key, const std::string& value) {
  auto it = g_options.find(key);
  if (it != g_options.end() && it->second == value) return;
  g_options[key] = value;
  g_options_changed = true;
}

void* CoreProc(const char* name) {
  return g_core.dll ? reinterpret_cast<void*>(SDL_LoadFunction(g_core.dll, name)) : nullptr;
}

void Reset() {
  if (!g_core.dll || !g_core.game_loaded) return;
#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
  // Reset destroys and recreates core presentation images; drop any stale pointer/semaphores before retro_reset.
  g_vk.current_image = nullptr;
  g_vk.wait_semaphores.clear();
  g_vk.signal_semaphore = VK_NULL_HANDLE;
#endif
  using Fn = void (*)();
  if (auto f = reinterpret_cast<Fn>(SDL_LoadFunction(g_core.dll, "retro_reset"))) f();
}

bool Load(const std::string& core_dll, const std::string& game, const std::string& system_dir,
          const std::string& save_dir, std::string* err) {
  // Reuse the already-loaded shared object handle on version-switch reloads (we intentionally never SDL_UnloadObject
  // before exit because core background threads / statics may outlive retro_deinit).
  if (!g_core.dll || g_core.loaded_path != core_dll) {
    SDL_SharedObject* obj = SDL_LoadObject(core_dll.c_str());
    if (!obj) {
      if (err) *err = "can't load " + core_dll + ": " + SDL_GetError();
      return false;
    }
    g_core.dll = obj;
    g_core.loaded_path = core_dll;
  }
  bool ok = Sym(g_core.set_environment, "retro_set_environment") &&
            Sym(g_core.set_video_refresh, "retro_set_video_refresh") &&
            Sym(g_core.set_audio_sample, "retro_set_audio_sample") &&
            Sym(g_core.set_audio_sample_batch, "retro_set_audio_sample_batch") &&
            Sym(g_core.set_input_poll, "retro_set_input_poll") && Sym(g_core.set_input_state, "retro_set_input_state") &&
            Sym(g_core.init, "retro_init") && Sym(g_core.deinit, "retro_deinit") &&
            Sym(g_core.get_system_av_info, "retro_get_system_av_info") && Sym(g_core.load_game, "retro_load_game") &&
            Sym(g_core.unload_game, "retro_unload_game") && Sym(g_core.run, "retro_run");
  if (!ok) {
    if (err) *err = core_dll + ": missing libretro entry points";
    return false;
  }
  Sym(g_core.serialize_size, "retro_serialize_size");
  Sym(g_core.serialize, "retro_serialize");
  Sym(g_core.unserialize, "retro_unserialize");
  g_system_dir = system_dir;
  g_save_dir = save_dir;
  g_option_defaults.clear();
  g_options_changed = false;
  g_frame = {};
  g_audio.clear();
  g_new_frames = 0;
  g_rotation = 0;
#if defined(_WIN32) || (defined(__APPLE__) && defined(LR_HOST_VULKAN))
  g_hw = {};
  g_hw_requested = false;
#endif
#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
  g_vk.current_image = nullptr;
  g_vk.wait_semaphores.clear();
  g_vk.signal_semaphore = VK_NULL_HANDLE;
  g_vk.has_negotiation = false;
  g_vk.negotiation = {};
#endif

  g_core.set_environment(EnvCb);
  g_core.set_video_refresh(VideoCb);
  g_core.set_audio_sample(AudioCb);
  g_core.set_audio_sample_batch(AudioBatchCb);
  g_core.set_input_poll(InputPollCb);
  g_core.set_input_state(InputStateCb);
  g_core.init();
  retro_game_info gi{};
  gi.path = game.c_str();
  if (!g_core.load_game(&gi)) {
    g_core.deinit();
    if (err) *err = "core refused " + game;
    return false;
  }
  g_core.game_loaded = true;
  g_core.get_system_av_info(&g_av);
#ifdef _WIN32
  if (g_hw_requested) {
    if (!SizeFramebuffer(int(g_av.geometry.max_width), int(g_av.geometry.max_height))) {
      g_core.game_loaded = false;
      g_core.unload_game();
      g_core.deinit();
      DestroyContext();
      if (err) *err = "GL: framebuffer incomplete";
      return false;
    }
    SDL_GL_MakeCurrent(g_glwin, g_gl);
    if (g_hw.context_reset) g_hw.context_reset();
  }
#elif defined(__APPLE__) && defined(LR_HOST_VULKAN)
  if (g_hw_requested) {
    if (!CreateVulkanContext(err)) {
      g_core.game_loaded = false;
      g_core.unload_game();
      g_core.deinit();
      return false;
    }
    if (g_hw.context_reset) g_hw.context_reset();
  }
#endif
  return true;
}

void Unload() {
  if (!g_core.dll || !g_core.game_loaded) return;
  g_core.game_loaded = false;
#ifdef _WIN32
  if (g_gl) SDL_GL_MakeCurrent(g_glwin, g_gl);
#endif
  g_core.unload_game();
#if defined(_WIN32) || (defined(__APPLE__) && defined(LR_HOST_VULKAN))
  if (g_hw_requested && g_hw.context_destroy) g_hw.context_destroy();
#endif
#if defined(__APPLE__) && defined(LR_HOST_VULKAN)
  // Libretro Vulkan teardown order: context_destroy -> negotiation.destroy_device -> vkDestroyDevice before retro_deinit.
  DestroyVulkanContext();
#endif
  g_core.deinit();
#ifdef _WIN32
  DestroyContext();
#endif
  // The core's threads / statics may outlive deinit: leave the shared library loaded until exit.
}

void SetButtons(uint16_t buttons) { g_buttons = buttons; }
void SetTouch(bool down, float x, float y) {
  auto to = [](float v) { return int16_t(std::lround((std::clamp(v, 0.f, 1.f) * 2.f - 1.f) * 0x7FFF)); };
  g_touch = {down, to(x), to(y)};
}

void SetMouse(int dx, int dy) {
  g_mouse[0] = dx;
  g_mouse[1] = dy;
}

void SetSticks(int lx, int ly, int rx, int ry) {
  g_sticks[0] = lx; g_sticks[1] = ly; g_sticks[2] = rx; g_sticks[3] = ry;
}

void RunFrame() {
#ifdef _WIN32
  if (g_gl) SDL_GL_MakeCurrent(g_glwin, g_gl);
#endif
  g_perf.gpu_wait_ns = g_perf.copy_ns = 0;
  g_perf.read_back = false;
  const uint64_t t0 = SDL_GetTicksNS();
  g_core.run();
  g_perf.run_ns = SDL_GetTicksNS() - t0;
}

Perf& FramePerf() { return g_perf; }

void SetCpuReadback(bool on) { g_cpu_readback = on; }

#ifdef _WIN32
bool HasGLFrame() { return g_gl && g_gl_frame; }

bool ReadBack() {
  if (!HasGLFrame()) return !g_frame.pixels.empty();
  SDL_GL_MakeCurrent(g_glwin, g_gl);
  ReadBackGL();
  return true;
}

bool BlitTo(unsigned gl_texture) {
  if (!HasGLFrame() || !gl_texture) return false;
  SDL_GL_MakeCurrent(g_glwin, g_gl);
  if (!g_blit_fbo) pglGenFramebuffers(1, &g_blit_fbo);
  const GLint w = GLint(g_frame.width), h = GLint(g_frame.height);
  pglBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_blit_fbo);
  // Attached every time: the other context may have deleted a texture and made a new one under the same name.
  pglFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl_texture, 0);
  pglBindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo);
  const bool flip = g_hw.bottom_left_origin;   // the texture wants the top row first
  pglBlitFramebuffer(0, 0, w, h, 0, flip ? h : 0, w, flip ? 0 : h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  pglBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  pglBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  pglFlush();   // before the other context samples the texture
  return true;
}

bool MakeContextCurrent() { return g_gl && SDL_GL_MakeCurrent(g_glwin, g_gl); }
#else
bool HasGLFrame() { return false; }
bool ReadBack() { return !g_frame.pixels.empty(); }
bool BlitTo(unsigned) { return false; }
bool MakeContextCurrent() { return false; }
#endif

const Frame& LastFrame() { return g_frame; }
uint64_t NewFrames() { return g_new_frames; }
double Fps() { return g_av.timing.fps; }
double SampleRate() { return g_av.timing.sample_rate; }
double AspectRatio() { return g_av.geometry.aspect_ratio > 0 ? g_av.geometry.aspect_ratio : 0.0; }
unsigned Rotation() { return g_rotation; }

bool SaveState(std::vector<uint8_t>& out) {
  if (!g_core.serialize_size || !g_core.serialize) return false;
  const size_t n = g_core.serialize_size();
  if (!n) return false;
  out.resize(n);
  return g_core.serialize(out.data(), n);
}

bool LoadState(const std::vector<uint8_t>& in) {
  if (!g_core.unserialize || in.empty()) return false;
  return g_core.unserialize(in.data(), in.size());
}
std::vector<int16_t>& Audio() { return g_audio; }
const std::string& LastMessage(unsigned* serial) {
  if (serial) *serial = g_message_serial;
  return g_message;
}

}  // namespace lr
