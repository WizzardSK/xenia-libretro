/*
 * VulkanPresenter wrapper for libretro - isolates Vulkan headers from libretro.cpp
 */

#include "xenia/ui/vulkan/vulkan_presenter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_instance.h"
#include "xenia/ui/vulkan/vulkan_provider.h"

#include "libretro_vk_presenter.h"

bool libretro_vk_capture_gpu_blit(xe::ui::Presenter* presenter,
                                   const void*& data_out,
                                   uint32_t& width_out,
                                   uint32_t& height_out) {
    if (!presenter) return false;
    auto* vk_presenter =
        dynamic_cast<xe::ui::vulkan::VulkanPresenter*>(presenter);
    if (!vk_presenter) return false;
    return vk_presenter->CaptureGuestOutputGPUBlit(data_out, width_out,
                                                    height_out);
}

// ---- The device shared with RetroArch ------------------------------------

using xe::ui::vulkan::VulkanDevice;
using xe::ui::vulkan::VulkanInstance;
using xe::ui::vulkan::VulkanProvider;

// Kept for as long as RetroArch keeps the device - across game loads, as it
// caches its context - not for one emulator's lifetime.
static std::unique_ptr<VulkanInstance> s_shared_instance;
static std::unique_ptr<VulkanDevice> s_shared_device;

bool libretro_vk_create_shared_device(
    VkInstance instance, VkPhysicalDevice gpu, VkSurfaceKHR surface,
    PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    const char** required_extensions, unsigned required_extension_count,
    const VkPhysicalDeviceFeatures* required_features,
    VkPhysicalDevice& gpu_out, VkDevice& device_out, VkQueue& queue_out,
    uint32_t& queue_family_out) {
    libretro_vk_destroy_shared_device();

    // The instance's version: the one asked for in the application info,
    // capped at what the loader has
    uint32_t api_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
    if (auto enumerate_version = PFN_vkEnumerateInstanceVersion(
            get_instance_proc_addr(nullptr, "vkEnumerateInstanceVersion"))) {
        enumerate_version(&api_version);
    }
    api_version = std::min(api_version,
                           VulkanDevice::kHighestUsedApiMinorVersion);

    s_shared_instance = VulkanInstance::CreateExternal(
        instance, get_instance_proc_addr, api_version);
    if (!s_shared_instance) return false;

    std::vector<VkPhysicalDevice> gpus;
    if (gpu != VK_NULL_HANDLE) {
        gpus.push_back(gpu);
    } else {
        s_shared_instance->EnumeratePhysicalDevices(gpus);
    }

    VulkanDevice::FrontendRequest request;
    request.extensions = required_extensions;
    request.extension_count = required_extension_count;
    request.features = required_features;
    auto get_surface_support = PFN_vkGetPhysicalDeviceSurfaceSupportKHR(
        get_instance_proc_addr(instance,
                               "vkGetPhysicalDeviceSurfaceSupportKHR"));
    for (VkPhysicalDevice candidate : gpus) {
        std::unique_ptr<VulkanDevice> device = VulkanDevice::CreateIfSupported(
            s_shared_instance.get(), candidate, true, false, &request);
        if (!device) continue;
        const uint32_t family = device->queue_family_graphics_compute();
        // RetroArch presents from the queue it gets
        VkBool32 present = VK_TRUE;
        if (surface != VK_NULL_HANDLE && get_surface_support) {
            get_surface_support(candidate, family, surface, &present);
        }
        if (!present) {
            XELOGW("Vulkan: the graphics queue cannot present to RetroArch's "
                   "surface, RetroArch makes its own device");
            continue;
        }
        VkQueue queue = VK_NULL_HANDLE;
        device->functions().vkGetDeviceQueue(
            device->device(), family, device->frontend_queue_index(), &queue);
        gpu_out = candidate;
        device_out = device->device();
        queue_out = queue;
        queue_family_out = family;
        XELOGI("Vulkan: device shared with RetroArch, RetroArch on queue {} "
               "of family {}{}",
               device->frontend_queue_index(), family,
               device->frontend_queue_index() == 0 ? " (shared with Xenia)"
                                                   : "");
        s_shared_device = std::move(device);
        VulkanProvider::SetExternal(s_shared_instance.get(),
                                    s_shared_device.get());
        return true;
    }
    s_shared_instance.reset();
    return false;
}

void libretro_vk_destroy_shared_device() {
    VulkanProvider::SetExternal(nullptr, nullptr);
    // Neither destroys its Vulkan object: RetroArch does
    s_shared_device.reset();
    s_shared_instance.reset();
}

bool libretro_vk_shared_device_active() { return s_shared_device != nullptr; }

void libretro_vk_set_shared_queue_lock(void (*lock)(void* user),
                                       void (*unlock)(void* user),
                                       void* user) {
    if (!s_shared_device || s_shared_device->frontend_queue_index() != 0)
        return;
    auto& queue = *s_shared_device->queue_families()
                       [s_shared_device->queue_family_graphics_compute()]
                           .queues[0];
    std::lock_guard<std::recursive_mutex> guard(queue.mutex);
    queue.external_lock = lock;
    queue.external_unlock = unlock;
    queue.external_lock_user = user;
}

bool libretro_vk_blit_guest_output(
    xe::ui::Presenter* presenter,
    const std::function<VkImage(uint32_t width, uint32_t height)>& target_for,
    uint32_t& width_out, uint32_t& height_out) {
    auto* vk_presenter =
        dynamic_cast<xe::ui::vulkan::VulkanPresenter*>(presenter);
    return vk_presenter &&
           vk_presenter->BlitGuestOutputToImage(target_for, width_out,
                                                height_out);
}

// ---- Notifications drawn into the frame ----------------------------------
//
// The standalone's achievement popup is an ImGui window its ImGuiDrawer draws
// over the game in the window's paint. The core has no window: it keeps a
// window that is never shown, only for the drawer's size and its UI thread
// (RetroArch's), and draws the drawer over each frame's image right after the
// guest output is blitted into it.

#include <chrono>
#include <map>

#include "xenia/ui/graphics_provider.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/surface.h"
#include "xenia/ui/window.h"
#include "xenia/ui/windowed_app_context.h"

namespace {

class OverlayAppContext final : public xe::ui::WindowedAppContext {
 public:
  ~OverlayAppContext() { ExecutePendingFunctionsFromUIThread(); }

 protected:
  void NotifyUILoopOfPendingFunctions() override {}
  void PlatformQuitFromUIThread() override {}
};

class OverlayWindow final : public xe::ui::Window {
 public:
  explicit OverlayWindow(xe::ui::WindowedAppContext& app_context)
      : Window(app_context, "", 1280, 720) {}
  ~OverlayWindow() { EnterDestructor(); }

  void SetSize(uint32_t width, uint32_t height) {
    WindowDestructionReceiver destruction_receiver(this);
    OnActualSizeUpdate(width, height, destruction_receiver);
  }

 protected:
  bool OpenImpl() override {
    SetSize(1280, 720);
    return true;
  }
  void RequestCloseImpl() override {}
  void RequestPaintImpl() override {}
  // Never painted to: no surface
  std::unique_ptr<xe::ui::Surface> CreateSurfaceImpl(
      xe::ui::Surface::TypeFlags allowed_types) override {
    return nullptr;
  }
};

struct OverlayTarget {
  VkImageView view = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0;
};

struct Overlay {
  xe::ui::vulkan::VulkanPresenter* presenter = nullptr;
  const VulkanDevice* device = nullptr;
  std::unique_ptr<OverlayAppContext> app_context;
  std::unique_ptr<OverlayWindow> window;
  std::unique_ptr<xe::ui::ImmediateDrawer> immediate_drawer;
  std::unique_ptr<xe::ui::ImGuiDrawer> imgui_drawer;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  std::map<VkImage, OverlayTarget> targets;
};

std::unique_ptr<Overlay> s_overlay;

void overlay_destroy_target(OverlayTarget& target) {
  const VulkanDevice::Functions& dfn = s_overlay->device->functions();
  const VkDevice device = s_overlay->device->device();
  if (target.framebuffer != VK_NULL_HANDLE)
    dfn.vkDestroyFramebuffer(device, target.framebuffer, nullptr);
  if (target.view != VK_NULL_HANDLE)
    dfn.vkDestroyImageView(device, target.view, nullptr);
  target = {};
}

bool overlay_draw(VkCommandBuffer cmd, VkImage image, uint32_t width,
                  uint32_t height, uint64_t submission_current,
                  uint64_t submission_completed) {
  Overlay& o = *s_overlay;
  if (!o.presenter || !o.imgui_drawer->HasAnythingToDraw()) return false;
  const VulkanDevice::Functions& dfn = o.device->functions();
  const VkDevice device = o.device->device();

  OverlayTarget& target = o.targets[image];
  if (target.width != width || target.height != height) {
    overlay_destroy_target(target);
    VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (dfn.vkCreateImageView(device, &view_info, nullptr, &target.view) !=
        VK_SUCCESS) {
      target = {};
      return false;
    }
    VkFramebufferCreateInfo fb_info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb_info.renderPass = o.render_pass;
    fb_info.attachmentCount = 1;
    fb_info.pAttachments = &target.view;
    fb_info.width = width;
    fb_info.height = height;
    fb_info.layers = 1;
    if (dfn.vkCreateFramebuffer(device, &fb_info, nullptr,
                                &target.framebuffer) != VK_SUCCESS) {
      overlay_destroy_target(target);
      return false;
    }
    target.width = width;
    target.height = height;
  }

  VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &barrier);

  VkRenderPassBeginInfo rp_begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  rp_begin.renderPass = o.render_pass;
  rp_begin.framebuffer = target.framebuffer;
  rp_begin.renderArea.extent = {width, height};
  dfn.vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);
  o.window->SetSize(width, height);
  xe::ui::vulkan::VulkanUIDrawContext draw_context(
      *o.presenter, width, height, cmd, submission_current,
      submission_completed, o.render_pass, VK_FORMAT_R8G8B8A8_UNORM);
  o.imgui_drawer->Draw(draw_context);
  dfn.vkCmdEndRenderPass(cmd);
  return true;
}

}  // namespace

bool libretro_vk_overlay_create() {
  if (s_overlay) return true;
  auto o = std::make_unique<Overlay>();
  // Created on RetroArch's thread, which is then the UI thread: upstream's
  // calls into it from the guest's threads run in libretro_vk_overlay_run_ui
  o->app_context = std::make_unique<OverlayAppContext>();
  o->window = std::make_unique<OverlayWindow>(*o->app_context);
  o->window->Open();
  o->imgui_drawer = std::make_unique<xe::ui::ImGuiDrawer>(o->window.get(), 0);
  s_overlay = std::move(o);
  return true;
}

xe::ui::Window* libretro_vk_overlay_window() {
  return s_overlay ? s_overlay->window.get() : nullptr;
}

xe::ui::ImGuiDrawer* libretro_vk_overlay_drawer() {
  return s_overlay ? s_overlay->imgui_drawer.get() : nullptr;
}

bool libretro_vk_overlay_attach(xe::ui::Presenter* presenter,
                                xe::ui::GraphicsProvider* provider) {
  if (!s_overlay) return false;
  if (s_overlay->presenter) return true;
  auto* vk_presenter = dynamic_cast<xe::ui::vulkan::VulkanPresenter*>(presenter);
  auto* vk_provider = dynamic_cast<VulkanProvider*>(provider);
  if (!vk_presenter || !vk_provider) return false;
  Overlay& o = *s_overlay;
  o.device = vk_provider->vulkan_device();
  const VulkanDevice::Functions& dfn = o.device->functions();

  VkAttachmentDescription attachment = {};
  attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass = {};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_ref;
  VkRenderPassCreateInfo rp_info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  rp_info.attachmentCount = 1;
  rp_info.pAttachments = &attachment;
  rp_info.subpassCount = 1;
  rp_info.pSubpasses = &subpass;
  if (dfn.vkCreateRenderPass(o.device->device(), &rp_info, nullptr,
                             &o.render_pass) != VK_SUCCESS) {
    o.render_pass = VK_NULL_HANDLE;
    return false;
  }
  o.immediate_drawer = provider->CreateImmediateDrawer();
  if (!o.immediate_drawer) {
    dfn.vkDestroyRenderPass(o.device->device(), o.render_pass, nullptr);
    o.render_pass = VK_NULL_HANDLE;
    return false;
  }
  // The immediate drawer finds the presenter's UI submissions and setup
  // command buffer through its own presenter, as in the standalone's window
  o.immediate_drawer->SetPresenter(vk_presenter);
  o.imgui_drawer->SetPresenterAndImmediateDrawer(vk_presenter,
                                                 o.immediate_drawer.get());
  o.presenter = vk_presenter;
  vk_presenter->SetBlitOverlay(overlay_draw);
  return true;
}

void libretro_vk_overlay_run_ui() {
  if (s_overlay) s_overlay->app_context->ExecutePendingFunctionsFromUIThread();
}

void libretro_vk_overlay_forget_image(VkImage image) {
  if (!s_overlay || !s_overlay->device) return;
  auto it = s_overlay->targets.find(image);
  if (it == s_overlay->targets.end()) return;
  overlay_destroy_target(it->second);
  s_overlay->targets.erase(it);
}

void libretro_vk_overlay_detach() {
  if (!s_overlay || !s_overlay->presenter) return;
  Overlay& o = *s_overlay;
  o.presenter->SetBlitOverlay(nullptr);
  for (auto& target : o.targets) overlay_destroy_target(target.second);
  o.targets.clear();
  o.imgui_drawer->SetPresenterAndImmediateDrawer(nullptr, nullptr);
  o.immediate_drawer->SetPresenter(nullptr);
  o.immediate_drawer.reset();
  o.device->functions().vkDestroyRenderPass(o.device->device(), o.render_pass,
                                            nullptr);
  o.render_pass = VK_NULL_HANDLE;
  o.presenter = nullptr;
}

void libretro_vk_overlay_destroy() {
  if (!s_overlay) return;
  libretro_vk_overlay_detach();
  s_overlay->imgui_drawer->ClearDialogs();
  s_overlay->imgui_drawer->ClearNotifications();
  s_overlay->app_context->ExecutePendingFunctionsFromUIThread();
  s_overlay->imgui_drawer.reset();
  s_overlay->window.reset();
  s_overlay->app_context.reset();
  s_overlay.reset();
}
