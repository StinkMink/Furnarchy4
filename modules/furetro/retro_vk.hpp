// Vulkan hardware rendering for libretro cores - 64-bit helper only.
// The instance and device are made here (or by the core, through its negotiation interface); the core records its command buffers and hands them over
// with the finished image, this file submits them, copies the image into host memory and converts it to 0x00RRGGBB.
#pragma once
#if defined(_WIN64)
#include "retro_d3d.hpp"  // HwBackend, convert_row

#define VK_NO_PROTOTYPES 1
#include "helper64/vulkan/vulkan_core.h"
#define FURETRO_HAVE_VK 1

namespace mapview::vkx {

// ---- libretro_vulkan.h, as far as we use it
struct RetroImage { VkImageView image_view; VkImageLayout image_layout; VkImageViewCreateInfo create_info; };
struct RetroContext { VkPhysicalDevice gpu; VkDevice device; VkQueue queue; std::uint32_t queue_family_index; VkQueue presentation_queue; std::uint32_t presentation_queue_family_index; };
using CreateInstanceWrapper = VkInstance (*)(void* opaque, const VkInstanceCreateInfo*);
using CreateDeviceWrapper = VkDevice (*)(VkPhysicalDevice, void* opaque, const VkDeviceCreateInfo*);
struct Negotiation {  // retro_hw_render_context_negotiation_interface_vulkan
  int interface_type; unsigned interface_version;
  const VkApplicationInfo* (*get_application_info)();
  bool (*create_device)(RetroContext*, VkInstance, VkPhysicalDevice, VkSurfaceKHR, PFN_vkGetInstanceProcAddr, const char**, unsigned, const char**, unsigned, const VkPhysicalDeviceFeatures*);
  void (*destroy_device)();
  VkInstance (*create_instance)(PFN_vkGetInstanceProcAddr, const VkApplicationInfo*, CreateInstanceWrapper, void*);
  bool (*create_device2)(RetroContext*, VkInstance, VkPhysicalDevice, VkSurfaceKHR, PFN_vkGetInstanceProcAddr, CreateDeviceWrapper, void*);
};
struct Iface {  // retro_hw_render_interface_vulkan
  int type; unsigned version; void* handle; VkInstance instance; VkPhysicalDevice gpu; VkDevice device; PFN_vkGetDeviceProcAddr gdpa; PFN_vkGetInstanceProcAddr gipa;
  VkQueue queue; unsigned queue_index;
  void (*set_image)(void*, const RetroImage*, std::uint32_t, const VkSemaphore*, std::uint32_t);
  std::uint32_t (*get_sync_index)(void*); std::uint32_t (*get_sync_index_mask)(void*);
  void (*set_command_buffers)(void*, std::uint32_t, const VkCommandBuffer*);
  void (*wait_sync_index)(void*); void (*lock_queue)(void*); void (*unlock_queue)(void*); void (*set_signal_semaphore)(void*, VkSemaphore);
};

class Vulkan final : public HwBackend {
 public:
  bool load(std::string& err) {
    lib_ = furn::sys::load_system_library("vulkan-1.dll");
    if (!lib_) { err = "vulkan-1.dll is not available (no Vulkan driver installed)"; return false; }
    gipa_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(lib_, "vkGetInstanceProcAddr")));
    if (!gipa_) { err = "vkGetInstanceProcAddr is missing from vulkan-1.dll"; return false; }
    return true;
  }
  [[nodiscard]] const char* name() const override { return "Vulkan"; }
  void* iface() override { return &iface_; }
  [[nodiscard]] unsigned negotiation_version() const override { return 2; }
  void negotiate_ptr(const void* p) override { neg_ = static_cast<const Negotiation*>(p); }

  /// Makes the instance, picks a GPU, makes the device (through the core when it offers to) and fills in the interface.
  bool setup(int, int, std::string& err) override {
    auto gi = [&](VkInstance i, const char* n) { return gipa_(i, n); };
    auto create_instance = reinterpret_cast<PFN_vkCreateInstance>(gi(nullptr, "vkCreateInstance"));
    if (!create_instance) { err = "vkCreateInstance not found"; return false; }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Furetro"; app.apiVersion = VK_API_VERSION_1_1;
    if (neg_ && neg_->get_application_info) if (const VkApplicationInfo* a = neg_->get_application_info()) app = *a;
    cur_ = this;
    if (neg_ && neg_->interface_version >= 2 && neg_->create_instance) {
      inst_ = neg_->create_instance(gipa_, &app, [](void*, const VkInstanceCreateInfo* ci) -> VkInstance {
        auto ci_fn = reinterpret_cast<PFN_vkCreateInstance>(cur_->gipa_(nullptr, "vkCreateInstance"));
        VkInstance i = VK_NULL_HANDLE;
        if (!ci_fn || ci_fn(ci, nullptr, &i) != VK_SUCCESS) return VK_NULL_HANDLE;
        return i;
      }, this);
    } else {
      VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
      ci.pApplicationInfo = &app;
      if (create_instance(&ci, nullptr, &inst_) != VK_SUCCESS) inst_ = VK_NULL_HANDLE;
    }
    if (!inst_) { err = "could not create a Vulkan instance"; return false; }
    auto enum_gpus = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gi(inst_, "vkEnumeratePhysicalDevices"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gi(inst_, "vkGetPhysicalDeviceProperties"));
    auto get_qf = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(gi(inst_, "vkGetPhysicalDeviceQueueFamilyProperties"));
    auto get_mem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(gi(inst_, "vkGetPhysicalDeviceMemoryProperties"));
    create_device_ = reinterpret_cast<PFN_vkCreateDevice>(gi(inst_, "vkCreateDevice"));
    gdpa_ = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gi(inst_, "vkGetDeviceProcAddr"));
    if (!enum_gpus || !get_props || !get_qf || !get_mem || !create_device_ || !gdpa_) { err = "the Vulkan instance functions could not be loaded"; return false; }
    std::uint32_t n = 0;
    enum_gpus(inst_, &n, nullptr);
    if (!n) { err = "no Vulkan-capable GPU found"; return false; }
    std::vector<VkPhysicalDevice> gpus(n);
    enum_gpus(inst_, &n, gpus.data());
    gpu_ = gpus[0];
    for (auto g : gpus) { VkPhysicalDeviceProperties p{}; get_props(g, &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { gpu_ = g; break; } }
    get_mem(gpu_, &mem_);
    RetroContext ctx{};
    if (neg_ && neg_->interface_version >= 2 && neg_->create_device2) {
      if (!neg_->create_device2(&ctx, inst_, gpu_, VK_NULL_HANDLE, gipa_, [](VkPhysicalDevice g, void*, const VkDeviceCreateInfo* ci) -> VkDevice {
            VkDevice d = VK_NULL_HANDLE;
            if (cur_->create_device_(g, ci, nullptr, &d) != VK_SUCCESS) return VK_NULL_HANDLE;
            return d;
          }, this)) { err = "the core's create_device2 failed"; return false; }
    } else if (neg_ && neg_->create_device) {
      if (!neg_->create_device(&ctx, inst_, gpu_, VK_NULL_HANDLE, gipa_, nullptr, 0, nullptr, 0, nullptr)) { err = "the core's create_device failed"; return false; }
    } else {
      std::uint32_t qn = 0;
      get_qf(gpu_, &qn, nullptr);
      std::vector<VkQueueFamilyProperties> qf(qn);
      get_qf(gpu_, &qn, qf.data());
      std::uint32_t fam = ~0u;
      for (std::uint32_t i = 0; i < qn; ++i) if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { fam = i; break; }
      if (fam == ~0u) { err = "no graphics queue family"; return false; }
      const float prio = 1.f;
      VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
      qi.queueFamilyIndex = fam; qi.queueCount = 1; qi.pQueuePriorities = &prio;
      VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
      di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
      VkDevice dev = VK_NULL_HANDLE;
      if (create_device_(gpu_, &di, nullptr, &dev) != VK_SUCCESS) { err = "vkCreateDevice failed"; return false; }
      ctx.gpu = gpu_; ctx.device = dev; ctx.queue_family_index = fam; ctx.presentation_queue_family_index = fam;
      auto gq = reinterpret_cast<PFN_vkGetDeviceQueue>(gdpa_(dev, "vkGetDeviceQueue"));
      gq(dev, fam, 0, &ctx.queue);
      ctx.presentation_queue = ctx.queue;
    }
    cur_ = nullptr;
    if (!ctx.device || !ctx.queue) { err = "the Vulkan device or queue was not created"; return false; }
    dev_ = ctx.device; queue_ = ctx.queue; family_ = ctx.queue_family_index; gpu_ = ctx.gpu ? ctx.gpu : gpu_;
#define F4_VKD(n) n##_ = reinterpret_cast<PFN_##n>(gdpa_(dev_, #n)); if (!n##_) { err = "missing device function " #n; return false; }
    F4_VKD(vkQueueSubmit) F4_VKD(vkDeviceWaitIdle) F4_VKD(vkCreateCommandPool) F4_VKD(vkAllocateCommandBuffers) F4_VKD(vkBeginCommandBuffer)
    F4_VKD(vkEndCommandBuffer) F4_VKD(vkResetCommandBuffer) F4_VKD(vkCmdPipelineBarrier) F4_VKD(vkCmdCopyImageToBuffer) F4_VKD(vkCreateBuffer)
    F4_VKD(vkDestroyBuffer) F4_VKD(vkGetBufferMemoryRequirements) F4_VKD(vkAllocateMemory) F4_VKD(vkFreeMemory) F4_VKD(vkBindBufferMemory)
    F4_VKD(vkMapMemory) F4_VKD(vkUnmapMemory) F4_VKD(vkCreateFence) F4_VKD(vkWaitForFences) F4_VKD(vkResetFences)
#undef F4_VKD
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = family_;
    if (vkCreateCommandPool_(dev_, &pi, nullptr, &pool_) != VK_SUCCESS) { err = "could not create a command pool"; return false; }
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool_; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers_(dev_, &ai, &cmd_) != VK_SUCCESS) { err = "could not allocate a command buffer"; return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence_(dev_, &fi, nullptr, &fence_) != VK_SUCCESS) { err = "could not create a fence"; return false; }

    iface_ = {};
    iface_.type = 0; iface_.version = 5; iface_.handle = this; iface_.instance = inst_; iface_.gpu = gpu_; iface_.device = dev_;
    iface_.gdpa = gdpa_; iface_.gipa = gipa_; iface_.queue = queue_; iface_.queue_index = family_;
    iface_.set_image = [](void* h, const RetroImage* im, std::uint32_t ns, const VkSemaphore* s, std::uint32_t) {
      auto* v = static_cast<Vulkan*>(h);
      v->has_image_ = im != nullptr;
      if (im) v->image_ = *im;
      v->wait_.assign(s, s + (s ? ns : 0));
    };
    iface_.get_sync_index = [](void*) -> std::uint32_t { return 0; };
    iface_.get_sync_index_mask = [](void*) -> std::uint32_t { return 1; };
    iface_.set_command_buffers = [](void* h, std::uint32_t n, const VkCommandBuffer* c) { auto* v = static_cast<Vulkan*>(h); v->cmds_.assign(c, c + (c ? n : 0)); };
    iface_.wait_sync_index = [](void*) {};  // every frame is read back and waited for before the next begins
    iface_.lock_queue = [](void*) {};
    iface_.unlock_queue = [](void*) {};
    iface_.set_signal_semaphore = [](void* h, VkSemaphore s) { static_cast<Vulkan*>(h)->signal_ = s; };
    return true;
  }

  bool read_frame(int w, int h, std::vector<std::uint32_t>& out) override {
    if (!has_image_) return fail("the core set no image");
    const VkFormat f = image_.create_info.format;
    unsigned dx = 0;
    switch (f) {
      case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: dx = 87; break;
      case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: dx = 28; break;
      case VK_FORMAT_A2B10G10R10_UNORM_PACK32: dx = 24; break;
      case VK_FORMAT_R16G16B16A16_SFLOAT: dx = 10; break;
      default: return fail("unsupported image format " + std::to_string(static_cast<int>(f)));
    }
    const std::size_t bpp = dx == 10 ? 8 : 4;
    if (w <= 0 || h <= 0) return fail("empty frame");
    const VkDeviceSize need = static_cast<VkDeviceSize>(w) * h * bpp;
    if (!buf_ || need > buf_size_ && !make_buffer(need)) return fail("could not create the read-back buffer");
    // 1) the core's own work, waiting on what it asked us to wait on
    std::vector<VkPipelineStageFlags> stages(wait_.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    if (!cmds_.empty() || !wait_.empty()) {
      VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      si.waitSemaphoreCount = static_cast<std::uint32_t>(wait_.size()); si.pWaitSemaphores = wait_.data(); si.pWaitDstStageMask = stages.data();
      si.commandBufferCount = static_cast<std::uint32_t>(cmds_.size()); si.pCommandBuffers = cmds_.data();
      if (vkQueueSubmit_(queue_, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return fail("vkQueueSubmit of the core's commands failed");
    }
    // 2) our copy: image -> buffer
    vkResetCommandBuffer_(cmd_, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer_(cmd_, &bi);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = image_.image_layout; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image_.create_info.image;
    b.subresourceRange = image_.create_info.subresourceRange;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.subresourceRange.levelCount = 1; b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier_(cmd_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, b.subresourceRange.baseMipLevel, b.subresourceRange.baseArrayLayer, 1};
    c.imageExtent = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
    vkCmdCopyImageToBuffer_(cmd_, b.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf_, 1, &c);
    std::swap(b.oldLayout, b.newLayout);  // put it back as the core left it
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier_(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    vkEndCommandBuffer_(cmd_);
    VkSubmitInfo s2{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    s2.commandBufferCount = 1; s2.pCommandBuffers = &cmd_;
    if (signal_) { s2.signalSemaphoreCount = 1; s2.pSignalSemaphores = &signal_; }
    vkResetFences_(dev_, 1, &fence_);
    if (vkQueueSubmit_(queue_, 1, &s2, fence_) != VK_SUCCESS) return fail("vkQueueSubmit of the read-back failed");
    const VkResult wr = vkWaitForFences_(dev_, 1, &fence_, VK_TRUE, 5'000'000'000ull);
    cmds_.clear(); wait_.clear(); signal_ = VK_NULL_HANDLE;
    if (wr != VK_SUCCESS) return fail("waiting for the GPU timed out");
    void* p = nullptr;
    if (vkMapMemory_(dev_, mem_buf_, 0, need, 0, &p) != VK_SUCCESS || !p) return fail("could not map the read-back buffer");
    out.resize(static_cast<std::size_t>(w) * h);
    bool ok = true;
    for (int y = 0; y < h && ok; ++y) ok = d3dx::convert_row(dx, static_cast<const std::uint8_t*>(p) + static_cast<std::size_t>(y) * w * bpp, w, &out[static_cast<std::size_t>(y) * w]);
    vkUnmapMemory_(dev_, mem_buf_);
    return ok ? true : fail("could not convert the image");
  }
  ~Vulkan() override {
    if (dev_ && vkDeviceWaitIdle_) vkDeviceWaitIdle_(dev_);
    if (neg_ && neg_->destroy_device) neg_->destroy_device();  // the core destroys the device it made; the instance is left to the process
  }

 private:
  bool fail(const std::string& why) { err_ = why; ++bad_; return false; }
  bool make_buffer(VkDeviceSize need) {
    if (buf_) { vkDeviceWaitIdle_(dev_); vkDestroyBuffer_(dev_, buf_, nullptr); vkFreeMemory_(dev_, mem_buf_, nullptr); buf_ = VK_NULL_HANDLE; mem_buf_ = VK_NULL_HANDLE; }
    need = std::max<VkDeviceSize>(need, 1u << 20);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = need; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer_(dev_, &bi, nullptr, &buf_) != VK_SUCCESS) { buf_ = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements mr{};
    vkGetBufferMemoryRequirements_(dev_, buf_, &mr);
    std::uint32_t type = ~0u;
    for (std::uint32_t i = 0; i < mem_.memoryTypeCount; ++i)
      if ((mr.memoryTypeBits & (1u << i)) && (mem_.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { type = i; break; }
    if (type == ~0u) return false;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size; ai.memoryTypeIndex = type;
    if (vkAllocateMemory_(dev_, &ai, nullptr, &mem_buf_) != VK_SUCCESS) return false;
    vkBindBufferMemory_(dev_, buf_, mem_buf_, 0);
    buf_size_ = need;
    return true;
  }

  static inline Vulkan* cur_ = nullptr;  // for the C callbacks the core calls while the instance/device are being made
  HMODULE lib_ = nullptr;
  PFN_vkGetInstanceProcAddr gipa_ = nullptr;
  PFN_vkGetDeviceProcAddr gdpa_ = nullptr;
  PFN_vkCreateDevice create_device_ = nullptr;
  const Negotiation* neg_ = nullptr;
  VkInstance inst_ = VK_NULL_HANDLE;
  VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
  VkDevice dev_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  std::uint32_t family_ = 0;
  VkPhysicalDeviceMemoryProperties mem_{};
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  VkFence fence_ = VK_NULL_HANDLE;
  VkBuffer buf_ = VK_NULL_HANDLE;
  VkDeviceMemory mem_buf_ = VK_NULL_HANDLE;
  VkDeviceSize buf_size_ = 0;
  RetroImage image_{};
  bool has_image_ = false;
  std::vector<VkSemaphore> wait_;
  std::vector<VkCommandBuffer> cmds_;
  VkSemaphore signal_ = VK_NULL_HANDLE;
  Iface iface_{};
#define F4_VKP(n) PFN_##n n##_ = nullptr;
  F4_VKP(vkQueueSubmit) F4_VKP(vkDeviceWaitIdle) F4_VKP(vkCreateCommandPool) F4_VKP(vkAllocateCommandBuffers) F4_VKP(vkBeginCommandBuffer)
  F4_VKP(vkEndCommandBuffer) F4_VKP(vkResetCommandBuffer) F4_VKP(vkCmdPipelineBarrier) F4_VKP(vkCmdCopyImageToBuffer) F4_VKP(vkCreateBuffer)
  F4_VKP(vkDestroyBuffer) F4_VKP(vkGetBufferMemoryRequirements) F4_VKP(vkAllocateMemory) F4_VKP(vkFreeMemory) F4_VKP(vkBindBufferMemory)
  F4_VKP(vkMapMemory) F4_VKP(vkUnmapMemory) F4_VKP(vkCreateFence) F4_VKP(vkWaitForFences) F4_VKP(vkResetFences)
#undef F4_VKP
};

inline std::unique_ptr<HwBackend> make_vulkan(std::string& err) { auto b = std::make_unique<Vulkan>(); if (!b->load(err)) return nullptr; return b; }

}  // namespace mapview::vkx
#endif  // _WIN64
