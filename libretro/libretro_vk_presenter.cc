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
#include "xenia/base/clock.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/imgui_guest_notification.h"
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

// An earned achievement as the console shows it: a dark grey pill, a ring of
// four quarters with the earning player's lit green, and in its middle an X
// on silver and a trophy that take turns. Drawn with shapes of our own; the position is
// the standalone's popup's. Timed by the clock, not by the frames drawn, as in
// the video of the console's in issue #5: it opens in half a second, each side
// stays a second, faded into the next one, and it closes after six.
class AchievementPopup final : public xe::ui::ImGuiGuestNotification {
 public:
  AchievementPopup(xe::ui::ImGuiDrawer* drawer, std::string& title,
                   std::string& description, uint8_t position,
                   uint8_t user_index)
      : ImGuiGuestNotification(drawer, title, description, 0, position),
        player_(user_index) {}

  bool IsAnimating() const override { return true; }

  void OnDraw(ImGuiIO& io) override {
    const uint64_t now = xe::Clock::QueryHostUptimeMillis();
    if (!start_) {
      start_ = now;
    }
    const float time = float(now - start_) / 1000.0f;
    if (time >= 6.25f) {
      delete this;
      return;
    }
    const float open = std::min(std::clamp((time - 0.1f) / 0.35f, 0.0f, 1.0f),
                                std::clamp((6.25f - time) / 0.2f, 0.0f, 1.0f));
    const ImVec2 screen = io.DisplaySize;
    const float scale = std::min(screen.x / default_drawing_resolution.x,
                                 screen.y / default_drawing_resolution.y);
    const float font_size = default_font_size * default_notification_text_scale;
    const std::string title(GetTitle()), description(GetDescription());
    ImGui::PushFont(nullptr, font_size);
    const ImVec2 title_size = ImGui::CalcTextSize(title.c_str());
    const ImVec2 text_size = ImGui::CalcTextSize(description.c_str());
    ImGui::PopFont();

    const float height = std::floor(68.0f * scale);
    const float ring = height * 0.41f;
    const float text_x = height * 1.08f;
    const ImVec2 full(std::floor(text_x + std::max(title_size.x, text_size.x) +
                                 height * 0.5f),
                      height);
    const ImVec2 pos =
        CalculateNotificationScreenPosition(screen, full, GetPositionId());
    if (std::isnan(pos.x) || std::isnan(pos.y)) {
      return;
    }
    const ImVec2 size(std::max(height, std::floor(full.x * open)), height);

    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, height * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.5f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(66, 66, 66, 255));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(125, 125, 125, 255));
    ImGui::Begin("Achievement", nullptr, NOTIFY_TOAST_FLAGS);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 center(pos.x + height * 0.5f, pos.y + height * 0.5f);
    DrawRing(list, center, ring, player_);
    // The X first, up to 0.75 s, then a side each second; faded out and in
    // within a tenth of a second of the change
    const float phase = time + 0.25f;
    const float part = phase - std::floor(phase);
    const int alpha =
        int(255.0f * std::min(std::min(part, 1.0f - part) * 10.0f, 1.0f));
    if (int(phase) & 1) {
      DrawTrophy(list, center, ring * 0.54f, alpha);
    } else {
      // The sphere, a black line of a few pixels inside the ring around it
      DrawSilver(list, center, ring * 0.7f, alpha);
      DrawX(list, center, ring * 0.7f, alpha);
    }
    if (open > 0.5f) {
      const float line = title_size.y;
      const float top = pos.y + (height - 2.0f * line) * 0.5f;
      const ImU32 white = IM_COL32(255, 255, 255, 255);
      ImGui::PushFont(nullptr, font_size);
      list->AddText(ImVec2(pos.x + text_x, top), white, title.c_str());
      list->AddText(ImVec2(pos.x + text_x, top + line), white,
                    description.c_str());
      ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(4);
  }

 private:
  // A colour lit from the top left, as the console's: lighter there, darker
  // toward the bottom right
  static ImU32 Shade(const ImVec2& c, float r, const ImVec2& p,
                     const int base[3], int alpha) {
    const float k = std::clamp(
        0.5f - 0.5f * ((p.x - c.x) + (p.y - c.y)) / (r * 1.414f), 0.0f, 1.0f);
    const float f = 0.5f + 0.8f * k;
    const auto v = [&](int x) { return std::min(255, int(x * f)); };
    return IM_COL32(v(base[0]), v(base[1]), v(base[2]), alpha);
  }

  // The X's green: yellow-green at the crossing, bright green near it and
  // dark green at the ends
  static ImU32 ShadeX(const ImVec2& mid, float r, const ImVec2& p, int alpha,
                      float dim = 1.0f) {
    const float dx = p.x - mid.x, dy = p.y - mid.y;
    const float d = std::sqrt(dx * dx + dy * dy) / r;
    static constexpr float kAt[3] = {0.0f, 0.22f, 1.05f};
    static constexpr int kColour[3][3] = {{238, 246, 70}, {150, 222, 40}, {35, 110, 12}};
    const int i = d < kAt[1] ? 0 : 1;
    const float t = std::clamp((d - kAt[i]) / (kAt[i + 1] - kAt[i]), 0.0f, 1.0f);
    const auto mix = [&](int c) {
      return int((kColour[i][c] + (kColour[i + 1][c] - kColour[i][c]) * t) * dim);
    };
    return IM_COL32(mix(0), mix(1), mix(2), alpha);
  }

  // A quad with each corner shaded on its own, so the colour runs across it
  static void QuadShaded(ImDrawList* list, const ImVec2& c, float r,
                         std::initializer_list<ImVec2> q, const int base[3],
                         int alpha) {
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const ImDrawIdx i0 = ImDrawIdx(list->_VtxCurrentIdx);
    list->PrimReserve(6, 4);
    for (const ImVec2& p : q) {
      list->PrimWriteVtx(p, uv, Shade(c, r, p, base, alpha));
    }
    list->PrimWriteIdx(i0);
    list->PrimWriteIdx(ImDrawIdx(i0 + 1));
    list->PrimWriteIdx(ImDrawIdx(i0 + 2));
    list->PrimWriteIdx(i0);
    list->PrimWriteIdx(ImDrawIdx(i0 + 2));
    list->PrimWriteIdx(ImDrawIdx(i0 + 3));
  }

  static void DrawRing(ImDrawList* list, const ImVec2& c, float r,
                       uint8_t player) {
    // Clockwise from the top left: the first, second, fourth and third player
    constexpr uint8_t kPlayers[4] = {0, 1, 3, 2};
    constexpr float kPi = 3.14159265f;
    list->AddCircleFilled(c, r * 1.06f, IM_COL32(16, 16, 16, 255), 64);
    // The gaps between the quarters are straight-sided, as wide at the outer
    // edge as at the inner one: each quarter ends a fixed distance from the
    // line through the middle, not at a fixed angle
    const float outer = r, inner = r * 0.8f;
    const float half_gap = r * 0.16f;
    constexpr int kSteps = 24;
    for (int i = 0; i < 4; ++i) {
      const float from = kPi + i * kPi * 0.5f, to = from + kPi * 0.5f;
      // The earning player's quarter green, the others grey with a hint of green
      static constexpr int kGreen[3] = {140, 212, 50}, kGrey[3] = {136, 146, 130};
      const int* base = kPlayers[i] == player ? kGreen : kGrey;
      const float out_from = from + std::asin(half_gap / outer),
                  out_to = to - std::asin(half_gap / outer);
      const float in_from = from + std::asin(half_gap / inner),
                  in_to = to - std::asin(half_gap / inner);
      ImVec2 prev_out, prev_in;
      for (int k = 0; k <= kSteps; ++k) {
        const float t = float(k) / kSteps;
        const float ao = out_from + (out_to - out_from) * t;
        const float ai = in_from + (in_to - in_from) * t;
        const ImVec2 o(c.x + std::cos(ao) * outer, c.y + std::sin(ao) * outer);
        const ImVec2 n(c.x + std::cos(ai) * inner, c.y + std::sin(ai) * inner);
        if (k) {
          QuadShaded(list, c, r, {prev_out, o, n, prev_in}, base, 255);
        }
        prev_out = o;
        prev_in = n;
      }
    }
  }

  // The sphere behind the X, lit like a pinball: brightest at a spot up and to
  // the left, darker toward the bottom right
  static void DrawSilver(ImDrawList* list, const ImVec2& c, float r,
                         int alpha) {
    const ImVec2 light(c.x - 0.42f * r, c.y - 0.45f * r);
    const auto silver = [&](const ImVec2& p) {
      const float dx = p.x - light.x, dy = p.y - light.y;
      const float k = std::clamp(1.0f - std::sqrt(dx * dx + dy * dy) / (1.6f * r), 0.0f, 1.0f);
      // A shine near the light on top of the gradual darkening
      int v = std::min(255, int(80.0f + 175.0f * std::pow(k, 1.4f) +
                                70.0f * std::pow(k, 6.0f)));
      // and bright again along the rim from the right side down to the
      // bottom right, where a polished ball catches light from behind
      const float x = (p.x - c.x) / r, y = (p.y - c.y) / r;
      const float rim = std::clamp(x * x + y * y, 0.0f, 1.0f);
      const float side = std::clamp((x + 0.1f) * 1.5f, 0.0f, 1.0f) *
                         std::clamp(y * 1.2f + 0.6f, 0.0f, 1.0f);
      v = std::max(v, int(80.0f + 165.0f * side * rim * std::sqrt(rim)));
      return IM_COL32(v, v, std::min(255, v + 5), alpha);
    };
    // Rings of quads, each corner shaded on its own, so the light is round
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    constexpr int kRings = 10, kSteps = 64;
    const auto at = [&](int ring, int step) {
      const float a = 6.2831853f * step / kSteps, d = r * ring / kRings;
      return ImVec2(c.x + std::cos(a) * d, c.y + std::sin(a) * d);
    };
    for (int j = 0; j < kRings; ++j) {
      for (int i = 0; i < kSteps; ++i) {
        const ImDrawIdx i0 = ImDrawIdx(list->_VtxCurrentIdx);
        list->PrimReserve(6, 4);
        for (const ImVec2& p :
             {at(j, i), at(j + 1, i), at(j + 1, i + 1), at(j, i + 1)}) {
          list->PrimWriteVtx(p, uv, silver(p));
        }
        list->PrimWriteIdx(i0);
        list->PrimWriteIdx(ImDrawIdx(i0 + 1));
        list->PrimWriteIdx(ImDrawIdx(i0 + 2));
        list->PrimWriteIdx(i0);
        list->PrimWriteIdx(ImDrawIdx(i0 + 2));
        list->PrimWriteIdx(ImDrawIdx(i0 + 3));
      }
    }
  }

  // The trophy of the second reference picture in issue #5: the cup without
  // its handles as half widths per row, in 48ths of its half height, drawn at
  // 0.88 of that across, and each handle as a thick anti-aliased line through
  // points along its middle: it leaves the cup just under the rim rising, curves
  // over and down the outside, and runs back into the bowl.
  static void DrawTrophy(ImDrawList* list, const ImVec2& c, float r,
                         int alpha) {
    static constexpr float kBody[][2] = {
        {-47.5f, 26.1f}, {-45.5f, 27.3f}, {-43.5f, 27.8f}, {-41.5f, 27.8f}, {-39.5f, 28.3f},
        {-37.5f, 28.5f}, {-35.5f, 28.4f}, {-33.5f, 27.6f}, {-31.5f, 25.9f}, {-29.5f, 24.9f},
        {-27.5f, 24.3f}, {-25.5f, 24.5f}, {-23.5f, 25.3f}, {-21.5f, 26.3f}, {-19.5f, 27},
        {-17.5f, 28.1f}, {-15.5f, 28.8f}, {-13.5f, 29.9f}, {-11.5f, 31}, {-9.5f, 32.4f},
        {-7.5f, 33.6f}, {-5.5f, 34.6f}, {-3.5f, 35.2f}, {-1.5f, 35.1f}, {0.5f, 33.51f},
        {2.5f, 32.03f}, {4.5f, 30.9f}, {6.5f, 29.91f}, {8.5f, 28.83f}, {10.5f, 27.47f},
        {12.5f, 25.7f}, {14.5f, 23.39f}, {16.5f, 20.57f}, {18.5f, 17.71f}, {20.5f, 15.53f},
        {22.5f, 14.56f}, {24.5f, 14.69f}, {26.5f, 15.33f}, {28.5f, 15.96f}, {30.5f, 16.46f},
        {32.5f, 16.91f}, {34.5f, 17.48f}, {36.5f, 18.25f}, {38.5f, 19.19f}, {40.5f, 20.2f},
        {42.5f, 21.14f}, {44.5f, 21.81f}, {46.5f, 22.2f}};
    // The right handle's middle (x, y); the left one is its mirror image
    static constexpr float kArm[][2] = {
        {24, -35.4f}, {30.5f, -38}, {37, -38.6f}, {42, -37.2f}, {45.6f, -34}, {47.5f, -29.6f},
        {48.2f, -25}, {48.1f, -20.5f}, {47, -15.8f}, {45.4f, -12.4f}, {42.6f, -8.6f},
        {38.2f, -5}, {32, -3}};
    constexpr float kArmWidth = 5.5f;  // in 48ths, as the handle's sides were
    const float u = r / 48.0f;
    const auto at = [&](float x, float y) {
      return ImVec2(c.x + x * u * 0.8f, c.y + y * u);
    };
    const ImU32 white = IM_COL32(255, 255, 255, alpha);
    const ImU32 white0 = IM_COL32(255, 255, 255, 0);
    // A Catmull-Rom curve through the rows (or points), so the bowl, the stem
    // and the handles are round rather than cornered
    const auto cr = [](float p0, float p1, float p2, float p3, float t) {
      return 0.5f * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
                     (3 * p1 - p0 - 3 * p2 + p3) * t * t * t);
    };
    const auto smooth = [&](float y) {
      constexpr size_t n = std::size(kBody);
      size_t i = 0;
      while (i + 2 < n && kBody[i + 1][0] < y) ++i;
      const float t = std::clamp((y - kBody[i][0]) / (kBody[i + 1][0] - kBody[i][0]), 0.0f, 1.0f);
      return cr(kBody[i ? i - 1 : 0][1], kBody[i][1], kBody[i + 1][1],
                kBody[i + 2 < n ? i + 2 : n - 1][1], t);
    };
    // Plain quads, not AddQuadFilled: its anti-aliased fringe on every quad
    // showed as thin grey lines across the trophy. The fringe is drawn only
    // along the cup's own edges instead (fringe()), kFringe pixels wide.
    constexpr float kFringe = 1.5f;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const auto quad = [&](const ImVec2& a, const ImVec2& b, const ImVec2& e,
                          const ImVec2& d, ImU32 ca, ImU32 ce) {
      const ImDrawIdx i0 = ImDrawIdx(list->_VtxCurrentIdx);
      list->PrimReserve(6, 4);
      list->PrimWriteVtx(a, uv, ca);
      list->PrimWriteVtx(b, uv, ca);
      list->PrimWriteVtx(e, uv, ce);
      list->PrimWriteVtx(d, uv, ce);
      list->PrimWriteIdx(i0);
      list->PrimWriteIdx(ImDrawIdx(i0 + 1));
      list->PrimWriteIdx(ImDrawIdx(i0 + 2));
      list->PrimWriteIdx(i0);
      list->PrimWriteIdx(ImDrawIdx(i0 + 2));
      list->PrimWriteIdx(ImDrawIdx(i0 + 3));
    };
    // A band outside the cup's edge between rows y and y1 on one side, fading
    // from white to clear. Each row's outward direction comes from the curve
    // around it, so the bands of neighbouring rows share their corners and
    // leave no wedges unsmoothed where the edge turns.
    const auto outward = [&](float side, float y) {
      constexpr float e = 0.25f;
      const ImVec2 a = at(side * smooth(y - e), y - e), b = at(side * smooth(y + e), y + e);
      const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
      return l > 0.0f ? ImVec2(side * dy / l * kFringe, -side * dx / l * kFringe)
                      : ImVec2(side * kFringe, 0.0f);
    };
    const auto fringe = [&](float side, float y, float y1) {
      const ImVec2 a = at(side * smooth(y), y), b = at(side * smooth(y1), y1);
      const ImVec2 na = outward(side, y), nb = outward(side, y1);
      quad(a, b, ImVec2(b.x + nb.x, b.y + nb.y), ImVec2(a.x + na.x, a.y + na.y), white, white0);
    };
    // The top and the bottom, straight across
    const auto cap = [&](float y, float dir) {
      const ImVec2 a = at(-smooth(y), y), b = at(smooth(y), y);
      quad(a, b, ImVec2(b.x, b.y + dir * kFringe), ImVec2(a.x, a.y + dir * kFringe), white, white0);
    };
    constexpr size_t nb = std::size(kBody);
    constexpr float kStep = 0.5f;
    const float y_top = kBody[0][0], y_bottom = kBody[nb - 1][0];
    for (float y = y_top; y < y_bottom; y += kStep) {
      const float y1 = std::min(y + kStep, y_bottom);
      const float w0 = smooth(y), w1 = smooth(y1);
      quad(at(w0, y), at(-w0, y), at(-w1, y1), at(w1, y1), white, white);
      fringe(-1.0f, y, y1);
      fringe(1.0f, y, y1);
    }
    cap(y_top, -1.0f);
    cap(y_bottom, 1.0f);
    // The handles: ImGui's own anti-aliased thick line, with the fringe drawn
    // as geometry rather than from the font texture, and as wide as the cup's
    constexpr size_t na = std::size(kArm);
    constexpr int kSub = 8;
    for (const float side : {-1.0f, 1.0f}) {
      ImVec2 pts[(na - 1) * kSub + 1];
      int n = 0;
      for (size_t i = 0; i + 1 < na; ++i) {
        const auto& p0 = kArm[i ? i - 1 : 0];
        const auto& p1 = kArm[i];
        const auto& p2 = kArm[i + 1];
        const auto& p3 = kArm[i + 2 < na ? i + 2 : na - 1];
        for (int k = 0; k < kSub; ++k) {
          const float t = float(k) / kSub;
          pts[n++] = at(side * cr(p0[0], p1[0], p2[0], p3[0], t), cr(p0[1], p1[1], p2[1], p3[1], t));
        }
      }
      pts[n++] = at(side * kArm[na - 1][0], kArm[na - 1][1]);
      const float fringe_scale = list->_FringeScale;
      list->_FringeScale = fringe_scale * kFringe;
      list->AddPolyline(pts, n, white, kArmWidth * u,
                        ImDrawFlags_AALines | ImDrawFlags_AALineEnds | ImDrawFlags_StrokeCenter);
      list->_FringeScale = fringe_scale;
    }
  }

  static void DrawX(ImDrawList* list, const ImVec2& c, float r, int alpha) {
    // Two bows that cross a third of the way up the sphere, spread wide. Each
    // runs straight from the sphere's edge at the top to the crossing and
    // curves on to the edge at the bottom; wide at the crossing, narrow at the
    // ends. Each step
    // has a point on the bow's middle line too, so the crossing's light stays
    // in the X.
    const ImVec2 m(0.0f, -0.28f);
    const ImVec2 mid(c.x, c.y + m.y * r);
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    for (const float side : {-1.0f, 1.0f}) {
      const ImVec2 a(-0.62f * side, -0.76f), b(0.72f * side, 0.66f);
      const ImVec2 q(m.x + (m.x - a.x) * 0.5f, m.y + (m.y - a.y) * 0.5f);
      constexpr int kSteps = 24;
      ImVec2 prev[3];
      for (int i = 0; i <= 2 * kSteps; ++i) {
        const float s = float(i) / kSteps - 1.0f;
        ImVec2 p, d;
        if (s <= 0.0f) {
          const float t = s + 1.0f;
          p = ImVec2(a.x + (m.x - a.x) * t, a.y + (m.y - a.y) * t);
          d = ImVec2(m.x - a.x, m.y - a.y);
        } else {
          const float t = s, v = 1.0f - s;
          p = ImVec2(v * v * m.x + 2 * v * t * q.x + t * t * b.x,
                     v * v * m.y + 2 * v * t * q.y + t * t * b.y);
          d = ImVec2(2 * v * (q.x - m.x) + 2 * t * (b.x - q.x),
                     2 * v * (q.y - m.y) + 2 * t * (b.y - q.y));
        }
        const float len = std::sqrt(d.x * d.x + d.y * d.y);
        const float w = 1.0f - std::abs(s);
        const float half = 0.055f + 0.185f * w * w;
        const float nx = -d.y / len * half, ny = d.x / len * half;
        const ImVec2 cur[3] = {ImVec2(c.x + (p.x + nx) * r, c.y + (p.y + ny) * r),
                               ImVec2(c.x + (p.x - nx) * r, c.y + (p.y - ny) * r),
                               ImVec2(c.x + p.x * r, c.y + p.y * r)};
        if (i) {
          // The arm's upper edge a darker green than its middle and lower
          // edge, so the arms look rounded: cur[1] is the upper one of the bow
          // from the top left, cur[0] of the one from the top right
          const int upper = side > 0.0f ? 1 : 0;
          const float dim[3] = {upper == 0 ? 0.68f : 1.0f, upper == 1 ? 0.68f : 1.0f, 1.0f};
          const int sides[2][4] = {{0, 0, 2, 2}, {2, 2, 1, 1}};
          int qn = 0;
          for (const auto& quad : {std::array<ImVec2, 4>{prev[0], cur[0], cur[2], prev[2]},
                                   std::array<ImVec2, 4>{prev[2], cur[2], cur[1], prev[1]}}) {
            const ImDrawIdx i0 = ImDrawIdx(list->_VtxCurrentIdx);
            list->PrimReserve(6, 4);
            for (int v = 0; v < 4; ++v) {
              list->PrimWriteVtx(quad[v], uv,
                                 ShadeX(mid, r, quad[v], alpha, dim[sides[qn][v]]));
            }
            ++qn;
            list->PrimWriteIdx(i0);
            list->PrimWriteIdx(ImDrawIdx(i0 + 1));
            list->PrimWriteIdx(ImDrawIdx(i0 + 2));
            list->PrimWriteIdx(i0);
            list->PrimWriteIdx(ImDrawIdx(i0 + 2));
            list->PrimWriteIdx(ImDrawIdx(i0 + 3));
          }
        }
        for (int k = 0; k < 3; ++k) prev[k] = cur[k];
      }
    }
  }

  const uint8_t player_;
  uint64_t start_ = 0;
};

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

void libretro_vk_overlay_console_achievement(const std::string& description,
                                             uint8_t position,
                                             uint8_t user_index) {
  if (!s_overlay) return;
  std::string title = "Achievement unlocked";
  std::string text = description;
  // Deletes itself when it's done
  new AchievementPopup(s_overlay->imgui_drawer.get(), title, text, position,
                       user_index);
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
