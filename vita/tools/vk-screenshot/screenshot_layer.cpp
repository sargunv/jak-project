// A Vulkan layer that saves frames an app presents, so scripts can screenshot Vita3K's window
// without the host's screen recording permission. vita3k-run.sh loads it into Vita3K through the
// Vulkan loader (Vita3K on macOS otherwise loads MoltenVK directly).
//
// Environment:
//   OG_VK_SCREENSHOT_DIR      where to write screenshot-<present>.bmp (default: the current folder)
//   OG_VK_SCREENSHOT_FRAMES   comma-separated present numbers to save, counting from 1
//   OG_VK_SCREENSHOT_TRIGGER  a file; the next present after it appears is saved, and it is deleted
//
// Only what a screenshot needs is handled: one device at a time, 8-bit RGBA or BGRA swapchains.

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include <sys/stat.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {

void* key(const void* handle) {
  return *(void**)handle;
}

struct Instance {
  VkInstance handle;
  PFN_vkGetInstanceProcAddr gipa;
  PFN_vkDestroyInstance destroy;
  PFN_vkGetPhysicalDeviceMemoryProperties memory_properties;
};

struct Swapchain {
  VkFormat format;
  VkExtent2D extent;
  std::vector<VkImage> images;
};

struct Device {
  VkDevice handle;
  PFN_vkGetDeviceProcAddr gdpa;
  PFN_vkSetDeviceLoaderData set_loader_data;
  VkPhysicalDeviceMemoryProperties memory;
  std::unordered_map<VkQueue, uint32_t> queue_family;
  std::unordered_map<VkSwapchainKHR, Swapchain> swapchains;
  uint64_t presents = 0;
#define DEVICE_FN(name) PFN_vk##name name;
#define DEVICE_FNS(X)                                                                             \
  X(DestroyDevice)                                                                                \
  X(GetDeviceQueue)                                                                               \
  X(GetDeviceQueue2) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR)        \
      X(QueuePresentKHR) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers)     \
          X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) \
              X(QueueSubmit) X(QueueWaitIdle) X(CreateBuffer) X(DestroyBuffer)                    \
                  X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory)                  \
                      X(BindBufferMemory) X(MapMemory) X(UnmapMemory)
  DEVICE_FNS(DEVICE_FN)
};

std::mutex g_lock;
std::unordered_map<void*, Instance> g_instances;
std::unordered_map<void*, Instance*> g_physical_instance;
std::unordered_map<void*, Device> g_devices;
std::vector<uint64_t> g_frames;

void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void log(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  std::fprintf(stderr, "[og-screenshot] ");
  std::vfprintf(stderr, fmt, args);
  std::fprintf(stderr, "\n");
  va_end(args);
}

void parse_frames() {
  const char* env = std::getenv("OG_VK_SCREENSHOT_FRAMES");
  g_frames.clear();
  for (const char* p = env; p && *p;) {
    char* end;
    unsigned long long n = std::strtoull(p, &end, 10);
    if (end == p) {
      break;
    }
    g_frames.push_back(n);
    p = *end == ',' ? end + 1 : end;
  }
}

bool want_capture(uint64_t present) {
  for (uint64_t f : g_frames) {
    if (f == present) {
      return true;
    }
  }
  const char* trigger = std::getenv("OG_VK_SCREENSHOT_TRIGGER");
  struct stat st;
  if (trigger && stat(trigger, &st) == 0) {
    unlink(trigger);
    return true;
  }
  return false;
}

bool write_bmp(const std::string& path,
               const uint8_t* pixels,
               uint32_t w,
               uint32_t h,
               uint32_t pitch,
               bool bgra) {
  const uint32_t row = (w * 3 + 3) & ~3u;
  std::vector<uint8_t> out(54 + row * h);
  auto put32 = [&](size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) {
      out[at + i] = (v >> (8 * i)) & 0xff;
    }
  };
  out[0] = 'B';
  out[1] = 'M';
  put32(2, out.size());
  put32(10, 54);
  put32(14, 40);
  put32(18, w);
  put32(22, h);
  out[26] = 1;
  out[28] = 24;
  put32(34, row * h);
  for (uint32_t y = 0; y < h; y++) {
    const uint8_t* src = pixels + (h - 1 - y) * pitch;  // BMP rows start at the bottom
    uint8_t* dst = out.data() + 54 + y * row;
    for (uint32_t x = 0; x < w; x++) {
      const uint8_t* p = src + x * 4;
      dst[x * 3 + 0] = bgra ? p[0] : p[2];
      dst[x * 3 + 1] = p[1];
      dst[x * 3 + 2] = bgra ? p[2] : p[0];
    }
  }
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) {
    return false;
  }
  bool ok = std::fwrite(out.data(), out.size(), 1, f) == 1;
  return std::fclose(f) == 0 && ok;
}

// Copies the image about to be presented into a host-visible buffer and writes it out. Waits on
// the present's semaphores itself, so the present that follows needs none.
void capture(Device& d, VkQueue queue, const VkPresentInfoKHR* info, uint64_t present) {
  auto sc = d.swapchains.find(info->pSwapchains[0]);
  if (sc == d.swapchains.end() || d.queue_family.find(queue) == d.queue_family.end()) {
    log("present %llu: unknown swapchain or queue, not saved", (unsigned long long)present);
    return;
  }
  const Swapchain& s = sc->second;
  const uint32_t index = info->pImageIndices[0];
  bool bgra;
  switch (s.format) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
      bgra = true;
      break;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
      bgra = false;
      break;
    default:
      log("present %llu: swapchain format %d not supported", (unsigned long long)present, s.format);
      return;
  }
  if (index >= s.images.size()) {
    log("present %llu: image %u unknown", (unsigned long long)present, index);
    return;
  }
  const VkImage image = s.images[index];
  const VkDeviceSize size = (VkDeviceSize)s.extent.width * s.extent.height * 4;

  VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = size;
  bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffer;
  if (d.CreateBuffer(d.handle, &bci, nullptr, &buffer) != VK_SUCCESS) {
    return;
  }
  VkMemoryRequirements req;
  d.GetBufferMemoryRequirements(d.handle, buffer, &req);
  uint32_t type = UINT32_MAX;
  const VkMemoryPropertyFlags want =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  for (uint32_t i = 0; i < d.memory.memoryTypeCount; i++) {
    if ((req.memoryTypeBits & (1u << i)) &&
        (d.memory.memoryTypes[i].propertyFlags & want) == want) {
      type = i;
      break;
    }
  }
  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = type;
  VkDeviceMemory memory;
  if (type == UINT32_MAX || d.AllocateMemory(d.handle, &mai, nullptr, &memory) != VK_SUCCESS) {
    d.DestroyBuffer(d.handle, buffer, nullptr);
    return;
  }
  d.BindBufferMemory(d.handle, buffer, memory, 0);

  VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pci.queueFamilyIndex = d.queue_family[queue];
  VkCommandPool pool;
  d.CreateCommandPool(d.handle, &pci, nullptr, &pool);
  VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cai.commandPool = pool;
  cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cai.commandBufferCount = 1;
  VkCommandBuffer cmd;
  d.AllocateCommandBuffers(d.handle, &cai, &cmd);
  d.set_loader_data(d.handle, cmd);

  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  d.BeginCommandBuffer(cmd, &begin);
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {s.extent.width, s.extent.height, 1};
  d.CmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = 0;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  d.EndCommandBuffer(cmd);

  std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount,
                                           VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = info->waitSemaphoreCount;
  submit.pWaitSemaphores = info->pWaitSemaphores;
  submit.pWaitDstStageMask = stages.data();
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &cmd;
  VkResult r = d.QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
  if (r == VK_SUCCESS) {
    d.QueueWaitIdle(queue);
    void* data;
    if (d.MapMemory(d.handle, memory, 0, size, 0, &data) == VK_SUCCESS) {
      const char* dir = std::getenv("OG_VK_SCREENSHOT_DIR");
      std::string path =
          std::string(dir ? dir : ".") + "/screenshot-" + std::to_string(present) + ".bmp";
      bool ok = write_bmp(path, (const uint8_t*)data, s.extent.width, s.extent.height,
                          s.extent.width * 4, bgra);
      log("present %llu: %s %s (%ux%u)", (unsigned long long)present, ok ? "saved" : "FAILED",
          path.c_str(), s.extent.width, s.extent.height);
      d.UnmapMemory(d.handle, memory);
    }
  } else {
    log("present %llu: submit failed (%d)", (unsigned long long)present, r);
  }
  d.DestroyCommandPool(d.handle, pool, nullptr);
  d.DestroyBuffer(d.handle, buffer, nullptr);
  d.FreeMemory(d.handle, memory, nullptr);
}

// ---- intercepted calls ----

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info,
                                              const VkAllocationCallbacks* alloc,
                                              VkInstance* out) {
  auto* link = (VkLayerInstanceCreateInfo*)info->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                   link->function == VK_LAYER_LINK_INFO)) {
    link = (VkLayerInstanceCreateInfo*)link->pNext;
  }
  if (!link) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  auto create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
  VkResult r = create(info, alloc, out);
  if (r != VK_SUCCESS) {
    return r;
  }
  std::lock_guard<std::mutex> lock(g_lock);
  parse_frames();
  Instance inst{
      *out, gipa, (PFN_vkDestroyInstance)gipa(*out, "vkDestroyInstance"),
      (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(*out, "vkGetPhysicalDeviceMemoryProperties")};
  g_instances[key(*out)] = inst;
  return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance,
                                           const VkAllocationCallbacks* alloc) {
  std::lock_guard<std::mutex> lock(g_lock);
  auto it = g_instances.find(key(instance));
  if (it == g_instances.end()) {
    return;
  }
  it->second.destroy(instance, alloc);
  for (auto p = g_physical_instance.begin(); p != g_physical_instance.end();) {
    p = p->second == &it->second ? g_physical_instance.erase(p) : std::next(p);
  }
  g_instances.erase(it);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance instance,
                                                        uint32_t* count,
                                                        VkPhysicalDevice* devices) {
  Instance* inst;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    inst = &g_instances.at(key(instance));
  }
  auto next = (PFN_vkEnumeratePhysicalDevices)inst->gipa(instance, "vkEnumeratePhysicalDevices");
  VkResult r = next(instance, count, devices);
  if (devices && (r == VK_SUCCESS || r == VK_INCOMPLETE)) {
    std::lock_guard<std::mutex> lock(g_lock);
    for (uint32_t i = 0; i < *count; i++) {
      g_physical_instance[key(devices[i])] = inst;
    }
  }
  return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical,
                                            const VkDeviceCreateInfo* info,
                                            const VkAllocationCallbacks* alloc,
                                            VkDevice* out) {
  VkLayerDeviceCreateInfo* link = nullptr;
  PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
  for (auto* p = (VkLayerDeviceCreateInfo*)info->pNext; p; p = (VkLayerDeviceCreateInfo*)p->pNext) {
    if (p->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) {
      continue;
    }
    if (p->function == VK_LAYER_LINK_INFO && !link) {
      link = p;
    } else if (p->function == VK_LOADER_DATA_CALLBACK) {
      set_loader_data = p->u.pfnSetDeviceLoaderData;
    }
  }
  Instance* inst;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_physical_instance.find(key(physical));
    if (!link || it == g_physical_instance.end()) {
      return VK_ERROR_INITIALIZATION_FAILED;
    }
    inst = it->second;
  }
  PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  auto create = (PFN_vkCreateDevice)gipa(inst->handle, "vkCreateDevice");
  VkResult r = create(physical, info, alloc, out);
  if (r != VK_SUCCESS) {
    return r;
  }
  Device d{};
  d.handle = *out;
  d.gdpa = gdpa;
  d.set_loader_data = set_loader_data;
  inst->memory_properties(physical, &d.memory);
#define LOAD(name) d.name = (PFN_vk##name)gdpa(*out, "vk" #name);
  DEVICE_FNS(LOAD)
#undef LOAD
  std::lock_guard<std::mutex> lock(g_lock);
  g_devices[key(*out)] = std::move(d);
  return r;
}

Device* device_of(const void* handle) {
  auto it = g_devices.find(key(handle));
  return it == g_devices.end() ? nullptr : &it->second;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  if (d) {
    d->DestroyDevice(device, alloc);
    g_devices.erase(key(device));
  }
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice device,
                                          uint32_t family,
                                          uint32_t index,
                                          VkQueue* queue) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  d->GetDeviceQueue(device, family, index, queue);
  d->queue_family[*queue] = family;
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice device,
                                           const VkDeviceQueueInfo2* info,
                                           VkQueue* queue) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  d->GetDeviceQueue2(device, info, queue);
  d->queue_family[*queue] = info->queueFamilyIndex;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device,
                                                  const VkSwapchainCreateInfoKHR* info,
                                                  const VkAllocationCallbacks* alloc,
                                                  VkSwapchainKHR* out) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  VkSwapchainCreateInfoKHR copy = *info;
  copy.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  VkResult r = d->CreateSwapchainKHR(device, &copy, alloc, out);
  if (r == VK_SUCCESS) {
    d->swapchains[*out] = Swapchain{info->imageFormat, info->imageExtent, {}};
  }
  return r;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice device,
                                               VkSwapchainKHR swapchain,
                                               const VkAllocationCallbacks* alloc) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  d->swapchains.erase(swapchain);
  d->DestroySwapchainKHR(device, swapchain, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice device,
                                                     VkSwapchainKHR swapchain,
                                                     uint32_t* count,
                                                     VkImage* images) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  VkResult r = d->GetSwapchainImagesKHR(device, swapchain, count, images);
  if (images && (r == VK_SUCCESS || r == VK_INCOMPLETE)) {
    d->swapchains[swapchain].images.assign(images, images + *count);
  }
  return r;
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(queue);
  const uint64_t present = ++d->presents;
  if (info->swapchainCount > 0 && want_capture(present)) {
    capture(*d, queue, info, present);
    VkPresentInfoKHR copy = *info;
    copy.waitSemaphoreCount = 0;  // capture() waited on them
    copy.pWaitSemaphores = nullptr;
    return d->QueuePresentKHR(queue, &copy);
  }
  return d->QueuePresentKHR(queue, info);
}

PFN_vkVoidFunction intercept(const char* name);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name) {
  if (PFN_vkVoidFunction f = intercept(name)) {
    return f;
  }
  std::lock_guard<std::mutex> lock(g_lock);
  Device* d = device_of(device);
  return d ? d->gdpa(device, name) : nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance,
                                                             const char* name) {
  if (PFN_vkVoidFunction f = intercept(name)) {
    return f;
  }
  if (!instance) {
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(g_lock);
  auto it = g_instances.find(key(instance));
  return it == g_instances.end() ? nullptr : it->second.gipa(instance, name);
}

PFN_vkVoidFunction intercept(const char* name) {
#define ENTRY(fn)                       \
  if (std::strcmp(name, "vk" #fn) == 0) \
    return (PFN_vkVoidFunction) & fn;
  ENTRY(GetInstanceProcAddr)
  ENTRY(GetDeviceProcAddr)
  ENTRY(CreateInstance)
  ENTRY(DestroyInstance)
  ENTRY(EnumeratePhysicalDevices)
  ENTRY(CreateDevice)
  ENTRY(DestroyDevice)
  ENTRY(GetDeviceQueue)
  ENTRY(GetDeviceQueue2)
  ENTRY(CreateSwapchainKHR)
  ENTRY(DestroySwapchainKHR)
  ENTRY(GetSwapchainImagesKHR)
  ENTRY(QueuePresentKHR)
#undef ENTRY
  return nullptr;
}

}  // namespace

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
VkLayer_opengoal_screenshot_GetInstanceProcAddr(VkInstance instance, const char* name) {
  return GetInstanceProcAddr(instance, name);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
VkLayer_opengoal_screenshot_GetDeviceProcAddr(VkDevice device, const char* name) {
  return GetDeviceProcAddr(device, name);
}
