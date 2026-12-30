// Phosphor Vulkan layer.
//
// The layer sits between a game and the driver. On every present it copies the finished frame, runs the signal
// pass (the frame on the original grid, into the signal texture) and the CRT pass (the signal texture into the
// same swapchain image), and hands the image on.
// It only loads for games added in the Phosphor app: the app lists their exe paths in a Vulkan loader settings
// file, so the loader adds the layer to those games and to nothing else. The app changes settings live
// through a shared-memory control block (see control.h).

#define VK_NO_PROTOTYPES
#ifndef _WIN32
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#endif
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#define PHOSPHOR_EXPORT extern "C" __declspec(dllexport)
#else
#include "../linux/keys.h"
#define PHOSPHOR_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#include "../app/anticheat.h"
#include "../common/control.h"
#include "../common/settings.h"
#include "../common/version.h"
#include "runtime.h"
#include "status.h"
#include "crt_frag.h"
#include "signal_frag.h"
#include "fullscreen_vert.h"

namespace {

using phosphor::Settings;
namespace rt = phosphor::rt;
using rt::Log;
using rt::NoteFrame;

// ---------------------------------------------------------------- small helpers

// Signal texture format: half floats hold linear light without banding. Required for sampling and rendering.
constexpr VkFormat kSignalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

template <typename T>
void* Key(T handle) { return *reinterpret_cast<void**>(handle); }


// ---------------------------------------------------------------- dispatch data

struct InstanceData {
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkDestroyInstance DestroyInstance = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetQueueFamilyProperties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties GetMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceProperties GetProperties = nullptr;
    PFN_vkGetPhysicalDeviceFormatProperties GetFormatProperties = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetSurfaceCapabilities = nullptr;
#ifndef _WIN32
    PFN_vkCreateXcbSurfaceKHR CreateXcbSurfaceKHR = nullptr;
    PFN_vkCreateXlibSurfaceKHR CreateXlibSurfaceKHR = nullptr;
    PFN_vkCreateWaylandSurfaceKHR CreateWaylandSurfaceKHR = nullptr;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR = nullptr;
    std::unordered_map<uint64_t, uint32_t> x11Surfaces;            // surface -> window
    std::unordered_map<uint64_t, wl_display*> waylandSurfaces;     // surface -> the game's connection
#endif
};

struct DeviceData;

struct ImageSlot {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE;
    // Each image has its own copy of the frame, so frames in flight never share one and no queue waits are needed.
    VkImage copy = VK_NULL_HANDLE;
    VkDeviceMemory copyMemory = VK_NULL_HANDLE;
    VkImageView copyView = VK_NULL_HANDLE;
    // Auto picture shape: one-pixel columns and rows of the copy, read by the CPU once this slot's fence signals.
    VkBuffer probe = VK_NULL_HANDLE;
    VkDeviceMemory probeMemory = VK_NULL_HANDLE;
    void* probeData = nullptr;                        // mapped for the buffer's lifetime
    bool probePending = false;
    VkDescriptorSet descSet = VK_NULL_HANDLE;         // signal pass: reads the copy
    // The signal texture (rt::kSignalTexW x kSignalTexH, RGBA16F), also one per image.
    VkImage signal = VK_NULL_HANDLE;
    VkDeviceMemory signalMemory = VK_NULL_HANDLE;
    VkImageView signalView = VK_NULL_HANDLE;
    VkFramebuffer signalFramebuffer = VK_NULL_HANDLE;
    VkDescriptorSet crtSet = VK_NULL_HANDLE;          // CRT pass: reads the signal texture
    bool timed = false;   // timestamps written by the last submit of this slot
};

// GPU objects of one swapchain. Kept separate from SwapchainData so they can be retired and freed later.
struct SwapchainObjects {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkRenderPass signalPass = VK_NULL_HANDLE;
    VkPipeline signalPipeline = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    std::vector<ImageSlot> slots;
};

struct SwapchainData {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkFormat copyFormat = VK_FORMAT_UNDEFINED;   // sRGB view of an 8-bit UNORM format, so filtering runs on linear values
    VkExtent2D extent{};
    bool usable = false;      // format, color space, present mode and usage allow filtering
    bool encodeSrgb = false;  // swapchain is UNORM holding sRGB values: the shader encodes on write
    bool decodeSrgb = false;  // copy is UNORM holding sRGB values: the shader decodes on read
    bool probeable = false;   // the copy can be read back (Auto picture shape)
    bool failed = false;      // building or a submit failed; pass frames through until the retry gate opens
    rt::RetryGate retry;
    uint32_t family = UINT32_MAX;
    SwapchainObjects* gpu = nullptr;   // null until the first present
};

// Objects of a destroyed or rebuilt swapchain. A present may still wait on their semaphores,
// so they are freed only after later presents and once their fences have signaled.
struct Retired {
    SwapchainObjects* gpu;
    int presentsLeft;
};

struct DeviceData {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    InstanceData* inst = nullptr;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkSetDeviceLoaderData setLoaderData = nullptr;
    std::vector<VkQueueFamilyProperties> families;
    VkPhysicalDeviceMemoryProperties memory{};
    float timestampPeriod = 1.0f;

    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkShaderModule signalFrag = VK_NULL_HANDLE;

    std::unordered_map<VkQueue, uint32_t> queueFamily;
    std::unordered_map<uint64_t, SwapchainData*> swapchains;
    std::vector<Retired> retired;   // guarded by gMutex

#define DEV_FN(name) PFN_vk##name name = nullptr;
    DEV_FN(DestroyDevice) DEV_FN(GetDeviceQueue) DEV_FN(GetDeviceQueue2)
    DEV_FN(CreateSwapchainKHR) DEV_FN(DestroySwapchainKHR) DEV_FN(GetSwapchainImagesKHR) DEV_FN(QueuePresentKHR)
    DEV_FN(QueueSubmit) DEV_FN(QueueWaitIdle) DEV_FN(DeviceWaitIdle)
    DEV_FN(CreateCommandPool) DEV_FN(DestroyCommandPool) DEV_FN(AllocateCommandBuffers)
    DEV_FN(BeginCommandBuffer) DEV_FN(EndCommandBuffer) DEV_FN(ResetCommandBuffer)
    DEV_FN(CreateFence) DEV_FN(DestroyFence) DEV_FN(WaitForFences) DEV_FN(ResetFences) DEV_FN(GetFenceStatus)
    DEV_FN(CreateSemaphore) DEV_FN(DestroySemaphore)
    DEV_FN(CreateImage) DEV_FN(DestroyImage) DEV_FN(GetImageMemoryRequirements) DEV_FN(AllocateMemory)
    DEV_FN(FreeMemory) DEV_FN(BindImageMemory) DEV_FN(CreateImageView) DEV_FN(DestroyImageView)
    DEV_FN(CreateSampler) DEV_FN(DestroySampler)
    DEV_FN(CreateDescriptorSetLayout) DEV_FN(DestroyDescriptorSetLayout)
    DEV_FN(CreateDescriptorPool) DEV_FN(DestroyDescriptorPool) DEV_FN(AllocateDescriptorSets) DEV_FN(UpdateDescriptorSets)
    DEV_FN(CreatePipelineLayout) DEV_FN(DestroyPipelineLayout)
    DEV_FN(CreateShaderModule) DEV_FN(DestroyShaderModule)
    DEV_FN(CreateGraphicsPipelines) DEV_FN(DestroyPipeline)
    DEV_FN(CreateRenderPass) DEV_FN(DestroyRenderPass) DEV_FN(CreateFramebuffer) DEV_FN(DestroyFramebuffer)
    DEV_FN(CreateQueryPool) DEV_FN(DestroyQueryPool) DEV_FN(GetQueryPoolResults)
    DEV_FN(CmdPipelineBarrier) DEV_FN(CmdCopyImage) DEV_FN(CmdBeginRenderPass) DEV_FN(CmdEndRenderPass)
    DEV_FN(CmdBindPipeline) DEV_FN(CmdBindDescriptorSets) DEV_FN(CmdPushConstants) DEV_FN(CmdSetViewport)
    DEV_FN(CmdSetScissor) DEV_FN(CmdDraw) DEV_FN(CmdResetQueryPool) DEV_FN(CmdWriteTimestamp)
    DEV_FN(CreateBuffer) DEV_FN(DestroyBuffer) DEV_FN(GetBufferMemoryRequirements) DEV_FN(BindBufferMemory)
    DEV_FN(MapMemory) DEV_FN(CmdCopyImageToBuffer)
#undef DEV_FN
};

std::mutex gMutex;
// Never destroyed: a game can still present on another thread while its exit handlers run.
auto& gInstances = *new std::unordered_map<void*, InstanceData*>;
auto& gDevices = *new std::unordered_map<void*, DeviceData*>;

InstanceData* GetInstance(void* key) {
    std::lock_guard<std::mutex> lock(gMutex);
    auto it = gInstances.find(key);
    return it == gInstances.end() ? nullptr : it->second;
}

DeviceData* GetDevice(void* key) {
    std::lock_guard<std::mutex> lock(gMutex);
    auto it = gDevices.find(key);
    return it == gDevices.end() ? nullptr : it->second;
}


// ---------------------------------------------------------------- per-device shared objects

bool FindMemoryType(const DeviceData* d, uint32_t bits, VkMemoryPropertyFlags flags, uint32_t& out) {
    for (uint32_t i = 0; i < d->memory.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (d->memory.memoryTypes[i].propertyFlags & flags) == flags) {
            out = i;
            return true;
        }
    }
    return false;
}

bool BuildDeviceObjects(DeviceData* d) {
    if (d->pipelineLayout) return true;
    VkDevice dev = d->device;

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (d->CreateSampler(dev, &si, nullptr, &d->sampler) != VK_SUCCESS) return false;

    VkDescriptorSetLayoutBinding b{};
    b.binding = 0;
    b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b.descriptorCount = 1;
    b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b.pImmutableSamplers = &d->sampler;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 1;
    li.pBindings = &b;
    if (d->CreateDescriptorSetLayout(dev, &li, nullptr, &d->setLayout) != VK_SUCCESS) return false;

    static_assert(sizeof(rt::SignalParams) <= 128 && sizeof(rt::CrtParams) <= 128, "push constants: 128 bytes at most");
    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                              (uint32_t)std::max(sizeof(rt::SignalParams), sizeof(rt::CrtParams))};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (d->CreatePipelineLayout(dev, &pli, nullptr, &d->pipelineLayout) != VK_SUCCESS) return false;

    VkShaderModuleCreateInfo vi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    vi.codeSize = sizeof(fullscreen_vert_spv);
    vi.pCode = fullscreen_vert_spv;
    if (d->CreateShaderModule(dev, &vi, nullptr, &d->vert) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo fi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    fi.codeSize = sizeof(crt_frag_spv);
    fi.pCode = crt_frag_spv;
    if (d->CreateShaderModule(dev, &fi, nullptr, &d->frag) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo gi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    gi.codeSize = sizeof(signal_frag_spv);
    gi.pCode = signal_frag_spv;
    if (d->CreateShaderModule(dev, &gi, nullptr, &d->signalFrag) != VK_SUCCESS) return false;
    return true;
}

void DestroyDeviceObjects(DeviceData* d) {
    VkDevice dev = d->device;
    if (d->frag) d->DestroyShaderModule(dev, d->frag, nullptr);
    if (d->signalFrag) d->DestroyShaderModule(dev, d->signalFrag, nullptr);
    d->signalFrag = VK_NULL_HANDLE;
    if (d->vert) d->DestroyShaderModule(dev, d->vert, nullptr);
    if (d->pipelineLayout) d->DestroyPipelineLayout(dev, d->pipelineLayout, nullptr);
    if (d->setLayout) d->DestroyDescriptorSetLayout(dev, d->setLayout, nullptr);
    if (d->sampler) d->DestroySampler(dev, d->sampler, nullptr);
    d->frag = d->vert = VK_NULL_HANDLE;
    d->pipelineLayout = VK_NULL_HANDLE;
    d->setLayout = VK_NULL_HANDLE;
    d->sampler = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------- per-swapchain objects

// Frees GPU objects. Only call when nothing can still use them (their fences have signaled
// and no present waits on their semaphores), or at device destruction after a wait for idle.
void FreeObjects(DeviceData* d, SwapchainObjects* g) {
    if (!g) return;
    VkDevice dev = d->device;
    for (auto& slot : g->slots) {
        if (slot.fence) d->DestroyFence(dev, slot.fence, nullptr);
        if (slot.done) d->DestroySemaphore(dev, slot.done, nullptr);
        if (slot.framebuffer) d->DestroyFramebuffer(dev, slot.framebuffer, nullptr);
        if (slot.view) d->DestroyImageView(dev, slot.view, nullptr);
        if (slot.copyView) d->DestroyImageView(dev, slot.copyView, nullptr);
        if (slot.copy) d->DestroyImage(dev, slot.copy, nullptr);
        if (slot.copyMemory) d->FreeMemory(dev, slot.copyMemory, nullptr);
        if (slot.probe) d->DestroyBuffer(dev, slot.probe, nullptr);
        if (slot.probeMemory) d->FreeMemory(dev, slot.probeMemory, nullptr);   // unmaps it
        if (slot.signalFramebuffer) d->DestroyFramebuffer(dev, slot.signalFramebuffer, nullptr);
        if (slot.signalView) d->DestroyImageView(dev, slot.signalView, nullptr);
        if (slot.signal) d->DestroyImage(dev, slot.signal, nullptr);
        if (slot.signalMemory) d->FreeMemory(dev, slot.signalMemory, nullptr);
    }
    if (g->queries) d->DestroyQueryPool(dev, g->queries, nullptr);
    if (g->descPool) d->DestroyDescriptorPool(dev, g->descPool, nullptr);
    if (g->pipeline) d->DestroyPipeline(dev, g->pipeline, nullptr);
    if (g->signalPipeline) d->DestroyPipeline(dev, g->signalPipeline, nullptr);
    if (g->signalPass) d->DestroyRenderPass(dev, g->signalPass, nullptr);
    if (g->renderPass) d->DestroyRenderPass(dev, g->renderPass, nullptr);
    if (g->pool) d->DestroyCommandPool(dev, g->pool, nullptr);  // frees the command buffers too
    delete g;
}

// Hands objects to the retired list instead of freeing them now (no waits in the present path).
void Retire(DeviceData* d, SwapchainObjects* g) {
    if (!g) return;
    std::lock_guard<std::mutex> lock(gMutex);
    d->retired.push_back({g, 8});
}

// Called once per present: frees retired objects whose last submits have finished
// and that have seen enough later presents for their present semaphores to be consumed.
void CollectRetired(DeviceData* d) {
    std::vector<SwapchainObjects*> ready;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        if (d->retired.empty()) return;
        for (size_t i = 0; i < d->retired.size();) {
            Retired& r = d->retired[i];
            if (--r.presentsLeft > 0) { ++i; continue; }
            bool idle = true;
            for (auto& slot : r.gpu->slots)
                if (slot.fence && d->GetFenceStatus(d->device, slot.fence) != VK_SUCCESS) idle = false;
            if (!idle) {
                // Still busy, or the device was lost: try again later. After ~10 minutes at 144 fps, give up and leak.
                if (r.presentsLeft < -86400) d->retired.erase(d->retired.begin() + (long)i);
                else ++i;
                continue;
            }
            ready.push_back(r.gpu);
            d->retired.erase(d->retired.begin() + (long)i);
        }
    }
    for (auto* g : ready) FreeObjects(d, g);
}

VkFormat SrgbViewFormat(VkFormat f) {
    switch (f) {
        case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
        case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32: return VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        default: return f;
    }
}

bool BuildObjects(DeviceData* d, SwapchainData* s, uint32_t family, SwapchainObjects* g) {
    VkDevice dev = d->device;
    if (!d->setLoaderData) return false;   // command buffers a layer creates need the loader's dispatch data
    if (!BuildDeviceObjects(d)) return false;

    // Images
    uint32_t count = 0;
    if (d->GetSwapchainImagesKHR(dev, s->handle, &count, nullptr) != VK_SUCCESS || count == 0) return false;
    std::vector<VkImage> images(count);
    if (d->GetSwapchainImagesKHR(dev, s->handle, &count, images.data()) != VK_SUCCESS) return false;
    g->slots.resize(count);

    // Command pool on the presenting queue's family
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = family;
    if (d->CreateCommandPool(dev, &cpi, nullptr, &g->pool) != VK_SUCCESS) return false;

    // Render pass: overwrite the whole image, leave it ready to present
    VkAttachmentDescription att{};
    att.format = s->format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency deps[2]{};
    // The copy out of the swapchain image must finish before the pass writes it.
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].srcAccessMask = 0;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    deps[1].dstAccessMask = 0;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1;
    rpi.pAttachments = &att;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 2;
    rpi.pDependencies = deps;
    if (d->CreateRenderPass(dev, &rpi, nullptr, &g->renderPass) != VK_SUCCESS) return false;

    // Signal pass: draws into the signal texture, which the CRT pass then samples.
    VkAttachmentDescription satt = att;
    satt.format = kSignalFormat;
    satt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    satt.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkSubpassDependency sdeps[2]{};
    // The previous frame's CRT pass read this texture (same slot: its fence was waited on, this orders it anyway).
    sdeps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    sdeps[0].dstSubpass = 0;
    sdeps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    sdeps[0].srcAccessMask = 0;
    sdeps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    sdeps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    // The CRT pass reads what this pass wrote.
    sdeps[1].srcSubpass = 0;
    sdeps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    sdeps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    sdeps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    sdeps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    sdeps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo srpi = rpi;
    srpi.pAttachments = &satt;
    srpi.pDependencies = sdeps;
    if (d->CreateRenderPass(dev, &srpi, nullptr, &g->signalPass) != VK_SUCCESS) return false;

    // Pipeline
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = d->vert;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = d->frag;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                         VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gpi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vin;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vp;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &ds;
    gpi.layout = d->pipelineLayout;
    gpi.renderPass = g->renderPass;
    if (d->CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, nullptr, &g->pipeline) != VK_SUCCESS) return false;
    stages[1].module = d->signalFrag;
    gpi.renderPass = g->signalPass;
    if (d->CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, nullptr, &g->signalPipeline) != VK_SUCCESS) return false;

    // Two descriptor sets per image (signal pass, CRT pass)
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * count};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 2 * count;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (d->CreateDescriptorPool(dev, &dpi, nullptr, &g->descPool) != VK_SUCCESS) return false;

    // Timestamps, if this queue family has them
    if (family < d->families.size() && d->families[family].timestampValidBits > 0) {
        VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpi.queryCount = 2 * count;
        if (d->CreateQueryPool(dev, &qpi, nullptr, &g->queries) != VK_SUCCESS) g->queries = VK_NULL_HANDLE;
    }

    std::vector<VkCommandBuffer> cmds(count);
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = g->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = count;
    if (d->AllocateCommandBuffers(dev, &cai, cmds.data()) != VK_SUCCESS) return false;

    for (uint32_t i = 0; i < count; ++i) {
        ImageSlot& slot = g->slots[i];
        slot.image = images[i];
        slot.cmd = cmds[i];
        // Command buffers are dispatchable: the loader's data must be set on ones a layer creates.
        if (d->setLoaderData(dev, slot.cmd) != VK_SUCCESS) return false;

        VkImageViewCreateInfo ivi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivi.image = slot.image;
        ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivi.format = s->format;
        ivi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (d->CreateImageView(dev, &ivi, nullptr, &slot.view) != VK_SUCCESS) return false;

        VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbi.renderPass = g->renderPass;
        fbi.attachmentCount = 1;
        fbi.pAttachments = &slot.view;
        fbi.width = s->extent.width;
        fbi.height = s->extent.height;
        fbi.layers = 1;
        if (d->CreateFramebuffer(dev, &fbi, nullptr, &slot.framebuffer) != VK_SUCCESS) return false;

        // This image's own copy of the frame. For 8-bit UNORM swapchains it is the matching sRGB format,
        // so the sampler decodes to linear light before it filters.
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = s->copyFormat;
        ii.extent = {s->extent.width, s->extent.height, 1};
        ii.mipLevels = 1;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                   (s->probeable ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (d->CreateImage(dev, &ii, nullptr, &slot.copy) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        d->GetImageMemoryRequirements(dev, slot.copy, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        if (!FindMemoryType(d, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mai.memoryTypeIndex) &&
            !FindMemoryType(d, req.memoryTypeBits, 0, mai.memoryTypeIndex))
            return false;
        if (d->AllocateMemory(dev, &mai, nullptr, &slot.copyMemory) != VK_SUCCESS) return false;
        if (d->BindImageMemory(dev, slot.copy, slot.copyMemory, 0) != VK_SUCCESS) return false;

        VkImageViewCreateInfo cvi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        cvi.image = slot.copy;
        cvi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        cvi.format = s->copyFormat;
        cvi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (d->CreateImageView(dev, &cvi, nullptr, &slot.copyView) != VK_SUCCESS) return false;

        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = g->descPool;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &d->setLayout;
        if (d->AllocateDescriptorSets(dev, &dai, &slot.descSet) != VK_SUCCESS) return false;
        VkDescriptorImageInfo dii{VK_NULL_HANDLE, slot.copyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = slot.descSet;
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &dii;
        d->UpdateDescriptorSets(dev, 1, &w, 0, nullptr);

        // This image's signal texture.
        VkImageCreateInfo si = ii;
        si.format = kSignalFormat;
        si.extent = {rt::kSignalTexW, rt::kSignalTexH, 1};
        si.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (d->CreateImage(dev, &si, nullptr, &slot.signal) != VK_SUCCESS) return false;
        VkMemoryRequirements sreq{};
        d->GetImageMemoryRequirements(dev, slot.signal, &sreq);
        VkMemoryAllocateInfo smai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        smai.allocationSize = sreq.size;
        if (!FindMemoryType(d, sreq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, smai.memoryTypeIndex) &&
            !FindMemoryType(d, sreq.memoryTypeBits, 0, smai.memoryTypeIndex))
            return false;
        if (d->AllocateMemory(dev, &smai, nullptr, &slot.signalMemory) != VK_SUCCESS) return false;
        if (d->BindImageMemory(dev, slot.signal, slot.signalMemory, 0) != VK_SUCCESS) return false;
        VkImageViewCreateInfo svi = cvi;
        svi.image = slot.signal;
        svi.format = kSignalFormat;
        if (d->CreateImageView(dev, &svi, nullptr, &slot.signalView) != VK_SUCCESS) return false;
        VkFramebufferCreateInfo sfbi = fbi;
        sfbi.renderPass = g->signalPass;
        sfbi.pAttachments = &slot.signalView;
        sfbi.width = rt::kSignalTexW;
        sfbi.height = rt::kSignalTexH;
        if (d->CreateFramebuffer(dev, &sfbi, nullptr, &slot.signalFramebuffer) != VK_SUCCESS) return false;
        if (d->AllocateDescriptorSets(dev, &dai, &slot.crtSet) != VK_SUCCESS) return false;
        VkDescriptorImageInfo sdii{VK_NULL_HANDLE, slot.signalView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        w.dstSet = slot.crtSet;
        w.pImageInfo = &sdii;
        d->UpdateDescriptorSets(dev, 1, &w, 0, nullptr);

        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (d->CreateFence(dev, &fci, nullptr, &slot.fence) != VK_SUCCESS) return false;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (d->CreateSemaphore(dev, &sci, nullptr, &slot.done) != VK_SUCCESS) return false;
    }
    Log("Swapchain %ux%u ready (format %d, %u images, %s).", s->extent.width, s->extent.height, (int)s->format, count,
        s->encodeSrgb ? "UNORM, encoded by the shader" : "sRGB format");
    return true;
}

void Barrier(DeviceData* d, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkAccessFlags srcAccess, VkAccessFlags dstAccess, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d->CmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool IsPacked10(VkFormat f) { return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }

// The slot's probe buffer (host visible, mapped once). False if there is no such memory.
bool MakeProbeBuffer(DeviceData* d, SwapchainData* s, ImageSlot& slot) {
    if (slot.probe) return true;
    VkDevice dev = d->device;
    const VkDeviceSize size = (VkDeviceSize)(s->extent.width + s->extent.height) * rt::kProbeLines * 4;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (d->CreateBuffer(dev, &bci, nullptr, &slot.probe) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    d->GetBufferMemoryRequirements(dev, slot.probe, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!FindMemoryType(d, req.memoryTypeBits, want, mai.memoryTypeIndex) ||
        d->AllocateMemory(dev, &mai, nullptr, &slot.probeMemory) != VK_SUCCESS ||
        d->BindBufferMemory(dev, slot.probe, slot.probeMemory, 0) != VK_SUCCESS ||
        d->MapMemory(dev, slot.probeMemory, 0, VK_WHOLE_SIZE, 0, &slot.probeData) != VK_SUCCESS) {
        if (slot.probeMemory) d->FreeMemory(dev, slot.probeMemory, nullptr);
        d->DestroyBuffer(dev, slot.probe, nullptr);
        slot.probe = VK_NULL_HANDLE;
        slot.probeMemory = VK_NULL_HANDLE;
        slot.probeData = nullptr;
        return false;
    }
    return true;
}

// A finished probe of this slot (its fence has signaled): brightness of the columns and rows -> the bar finder.
void ReadProbe(SwapchainData* s, ImageSlot& slot) {
    slot.probePending = false;
    const uint32_t w = s->extent.width, h = s->extent.height;
    const bool packed10 = IsPacked10(s->copyFormat);
    static thread_local std::vector<uint8_t> cols, rows;
    cols.resize((size_t)rt::kProbeLines * h);
    rows.resize((size_t)rt::kProbeLines * w);
    const uint8_t* data = (const uint8_t*)slot.probeData;
    const size_t total = (size_t)rt::kProbeLines * (h + w);
    for (size_t i = 0; i < total; ++i) {
        const uint8_t* px = data + i * 4;
        uint32_t v;
        std::memcpy(&v, px, 4);
        const uint8_t level = packed10 ? rt::Level10(v) : rt::Level8(px);
        if (i < (size_t)rt::kProbeLines * h) cols[i] = level;
        else rows[i - (size_t)rt::kProbeLines * h] = level;
    }
    rt::FeedProbe(w, h, cols.data(), rows.data());
}

// Records and submits the CRT pass for one image. Returns the semaphore the present must wait on, or null to pass through.
VkSemaphore RunPass(DeviceData* d, SwapchainData* s, VkQueue queue, uint32_t index, const VkPresentInfoKHR* info) {
    VkDevice dev = d->device;
    SwapchainObjects* g = s->gpu;
    ImageSlot& slot = g->slots[index];

    // Normally already signaled: the image was presented and re-acquired since this slot's last submit.
    if (d->WaitForFences(dev, 1, &slot.fence, VK_TRUE, 2000000000ull) != VK_SUCCESS) {
        NoteFrame(false, -1.0);
        return VK_NULL_HANDLE;
    }

    if (slot.probePending) ReadProbe(s, slot);
    const bool probe = s->probeable && rt::WantProbe() && MakeProbeBuffer(d, s, slot);

    double gpuMs = -1.0;
    if (slot.timed && g->queries) {
        uint64_t ts[2] = {};
        if (d->GetQueryPoolResults(dev, g->queries, 2 * index, 2, sizeof(ts), ts, sizeof(uint64_t),
                                   VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ts[1] >= ts[0])
            gpuMs = (double)(ts[1] - ts[0]) * d->timestampPeriod / 1.0e6;
    }

    d->ResetCommandBuffer(slot.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d->BeginCommandBuffer(slot.cmd, &bi);

    if (g->queries) {
        d->CmdResetQueryPool(slot.cmd, g->queries, 2 * index, 2);
        d->CmdWriteTimestamp(slot.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g->queries, 2 * index);
    }

    // Swapchain image: presentable -> copy source. The app's writes are visible through its semaphores.
    Barrier(d, slot.cmd, slot.image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    // This slot's copy: its previous contents are not needed.
    Barrier(d, slot.cmd, slot.copy, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {s->extent.width, s->extent.height, 1};
    d->CmdCopyImage(slot.cmd, slot.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.copy,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    if (probe) {
        // Auto picture shape: one-pixel columns, then rows, of the copy into the probe buffer.
        Barrier(d, slot.cmd, slot.copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        const uint32_t w = s->extent.width, h = s->extent.height;
        VkBufferImageCopy regions[2 * rt::kProbeLines]{};
        for (uint32_t i = 0; i < rt::kProbeLines; ++i) {
            VkBufferImageCopy& c = regions[i];
            c.bufferOffset = (VkDeviceSize)i * h * 4;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.imageOffset = {(int32_t)rt::ProbePos(i, w), 0, 0};
            c.imageExtent = {1, h, 1};
            VkBufferImageCopy& r = regions[rt::kProbeLines + i];
            r.bufferOffset = (VkDeviceSize)rt::kProbeLines * h * 4 + (VkDeviceSize)i * w * 4;
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.imageOffset = {0, (int32_t)rt::ProbePos(i, h), 0};
            r.imageExtent = {w, 1, 1};
        }
        d->CmdCopyImageToBuffer(slot.cmd, slot.copy, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.probe, 2 * rt::kProbeLines, regions);
        VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        d->CmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0, nullptr);
        Barrier(d, slot.cmd, slot.copy, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    } else {
        Barrier(d, slot.cmd, slot.copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }

    const rt::PassParams params = rt::MakeParams(s->extent.width, s->extent.height, s->encodeSrgb, s->decodeSrgb,
                                                   IsPacked10(s->copyFormat) ? 10 : 8);

    // 1. Signal pass: the frame on the original grid, into the first srcW x srcH texels of the signal texture.
    VkRenderPassBeginInfo sbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    sbi.renderPass = g->signalPass;
    sbi.framebuffer = slot.signalFramebuffer;
    sbi.renderArea = {{0, 0}, {params.srcW, params.srcH}};
    d->CmdBeginRenderPass(slot.cmd, &sbi, VK_SUBPASS_CONTENTS_INLINE);
    d->CmdBindPipeline(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->signalPipeline);
    d->CmdBindDescriptorSets(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->pipelineLayout, 0, 1, &slot.descSet, 0, nullptr);
    d->CmdPushConstants(slot.cmd, d->pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params.signal), &params.signal);
    VkViewport sview{0.0f, 0.0f, (float)params.srcW, (float)params.srcH, 0.0f, 1.0f};
    VkRect2D sscissor{{0, 0}, {params.srcW, params.srcH}};
    d->CmdSetViewport(slot.cmd, 0, 1, &sview);
    d->CmdSetScissor(slot.cmd, 0, 1, &sscissor);
    d->CmdDraw(slot.cmd, 3, 1, 0, 0);
    d->CmdEndRenderPass(slot.cmd);

    // 2. CRT pass: the signal texture into the swapchain image.
    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = g->renderPass;
    rbi.framebuffer = slot.framebuffer;
    rbi.renderArea = {{0, 0}, s->extent};
    d->CmdBeginRenderPass(slot.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    d->CmdBindPipeline(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipeline);
    d->CmdBindDescriptorSets(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->pipelineLayout, 0, 1, &slot.crtSet, 0, nullptr);
    d->CmdPushConstants(slot.cmd, d->pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params.crt), &params.crt);
    VkViewport viewport{0.0f, 0.0f, (float)s->extent.width, (float)s->extent.height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, s->extent};
    d->CmdSetViewport(slot.cmd, 0, 1, &viewport);
    d->CmdSetScissor(slot.cmd, 0, 1, &scissor);
    d->CmdDraw(slot.cmd, 3, 1, 0, 0);
    d->CmdEndRenderPass(slot.cmd);

    if (g->queries) d->CmdWriteTimestamp(slot.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g->queries, 2 * index + 1);
    if (d->EndCommandBuffer(slot.cmd) != VK_SUCCESS) {
        NoteFrame(false, -1.0);
        return VK_NULL_HANDLE;
    }

    std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = info->waitSemaphoreCount;
    si.pWaitSemaphores = info->pWaitSemaphores;
    si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &slot.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &slot.done;
    // Reset only now, so a failure above never leaves the fence unsignaled.
    d->ResetFences(dev, 1, &slot.fence);
    if (d->QueueSubmit(queue, 1, &si, slot.fence) != VK_SUCCESS) {
        // The fence was reset and nothing will signal it: hand the slot's objects over and stop filtering.
        s->failed = true;
        rt::NoteFailure(s->retry, "Vulkan: submit failed");
        NoteFrame(false, -1.0);
        return VK_NULL_HANDLE;
    }
    slot.timed = g->queries != VK_NULL_HANDLE;
    slot.probePending = probe;
    if (probe) rt::ProbeStarted("Vulkan");
    rt::SetOutput(1);
    NoteFrame(true, gpuMs);
    return slot.done;
}

// ---------------------------------------------------------------- intercepted functions

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* alloc,
                                                       VkInstance* out) {
    auto* chain = (VkLayerInstanceCreateInfo*)ci->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo*)chain->pNext;
    if (!chain) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr next = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    auto create = (PFN_vkCreateInstance)next(VK_NULL_HANDLE, "vkCreateInstance");
    VkResult r = create(ci, alloc, out);
    if (r != VK_SUCCESS) return r;

    auto* d = new InstanceData();
    d->instance = *out;
    d->gipa = next;
    d->DestroyInstance = (PFN_vkDestroyInstance)next(*out, "vkDestroyInstance");
    d->GetQueueFamilyProperties = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)next(*out, "vkGetPhysicalDeviceQueueFamilyProperties");
    d->GetMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)next(*out, "vkGetPhysicalDeviceMemoryProperties");
    d->GetProperties = (PFN_vkGetPhysicalDeviceProperties)next(*out, "vkGetPhysicalDeviceProperties");
    d->GetFormatProperties = (PFN_vkGetPhysicalDeviceFormatProperties)next(*out, "vkGetPhysicalDeviceFormatProperties");
    d->GetSurfaceCapabilities = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)next(*out, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
#ifndef _WIN32
#define LOAD(name) d->name = (PFN_vk##name)next(*out, "vk" #name);
    LOAD(CreateXcbSurfaceKHR) LOAD(CreateXlibSurfaceKHR) LOAD(CreateWaylandSurfaceKHR) LOAD(DestroySurfaceKHR)
#undef LOAD
#endif
    {
        std::lock_guard<std::mutex> lock(gMutex);
        gInstances[Key(*out)] = d;
    }
#ifdef _WIN32
    // The app keeps such games off the loader's list; this catches one that got its anti-cheat in an update since.
    if (const std::wstring found = phosphor::AntiCheatHere(); !found.empty()) {
        rt::StayOut(std::string(found.begin(), found.end()));   // ASCII names
        return VK_SUCCESS;
    }
#endif
    rt::EnsureSettings();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* alloc) {
    InstanceData* d = nullptr;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = gInstances.find(Key(instance));
        if (it != gInstances.end()) {
            d = it->second;
            gInstances.erase(it);
        }
    }
    if (d) {
        d->DestroyInstance(instance, alloc);
        delete d;
    }
}

#ifndef _WIN32
// The game's window, for the shortcuts (src/linux/keys.h).
void NoteX11Surface(InstanceData* d, VkSurfaceKHR surface, uint32_t window) {
    if (!rt::Active()) return;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        d->x11Surfaces[(uint64_t)surface] = window;
    }
    phosphor::keys::UseX11(window);
}

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateXcbSurfaceKHR(VkInstance instance, const VkXcbSurfaceCreateInfoKHR* ci,
                                                            const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    InstanceData* d = GetInstance(Key(instance));
    const VkResult r = d->CreateXcbSurfaceKHR(instance, ci, alloc, out);
    if (r == VK_SUCCESS) NoteX11Surface(d, *out, ci->window);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateXlibSurfaceKHR(VkInstance instance, const VkXlibSurfaceCreateInfoKHR* ci,
                                                             const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    InstanceData* d = GetInstance(Key(instance));
    const VkResult r = d->CreateXlibSurfaceKHR(instance, ci, alloc, out);
    if (r == VK_SUCCESS) NoteX11Surface(d, *out, (uint32_t)ci->window);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateWaylandSurfaceKHR(VkInstance instance, const VkWaylandSurfaceCreateInfoKHR* ci,
                                                                const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    InstanceData* d = GetInstance(Key(instance));
    const VkResult r = d->CreateWaylandSurfaceKHR(instance, ci, alloc, out);
    if (r != VK_SUCCESS || !rt::Active()) return r;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        d->waylandSurfaces[(uint64_t)*out] = ci->display;
    }
    phosphor::keys::UseWayland(ci->display);
    return r;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                                                      const VkAllocationCallbacks* alloc) {
    InstanceData* d = GetInstance(Key(instance));
    uint32_t window = 0, nextWindow = 0;
    wl_display* display = nullptr;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        if (auto it = d->x11Surfaces.find((uint64_t)surface); it != d->x11Surfaces.end()) {
            window = it->second;
            d->x11Surfaces.erase(it);
            if (!d->x11Surfaces.empty()) nextWindow = d->x11Surfaces.begin()->second;
            for (const auto& other : d->x11Surfaces)
                if (other.second == window) { window = 0; break; }   // the game replaced its surface, not its window
        }
        if (auto it = d->waylandSurfaces.find((uint64_t)surface); it != d->waylandSurfaces.end()) {
            display = it->second;
            d->waylandSurfaces.erase(it);
            for (const auto& other : d->waylandSurfaces)
                if (other.second == display) { display = nullptr; break; }   // another window still uses it
        }
    }
    if (window) phosphor::keys::ForgetX11(window, nextWindow);
    if (display) phosphor::keys::ForgetWayland(display);
    d->DestroySurfaceKHR(instance, surface, alloc);
}
#endif

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* ci,
                                                     const VkAllocationCallbacks* alloc, VkDevice* out) {
    InstanceData* inst = GetInstance(Key(physical));
    if (!inst) return VK_ERROR_INITIALIZATION_FAILED;

    auto* link = (VkLayerDeviceCreateInfo*)ci->pNext;
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
        link = (VkLayerDeviceCreateInfo*)link->pNext;
    auto* data = (VkLayerDeviceCreateInfo*)ci->pNext;
    while (data && !(data->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && data->function == VK_LOADER_DATA_CALLBACK))
        data = (VkLayerDeviceCreateInfo*)data->pNext;
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr nextGipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr nextGdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;

    auto create = (PFN_vkCreateDevice)nextGipa(inst->instance, "vkCreateDevice");
    VkResult r = create(physical, ci, alloc, out);
    if (r != VK_SUCCESS) return r;

    auto* d = new DeviceData();
    d->device = *out;
    d->physical = physical;
    d->inst = inst;
    d->gdpa = nextGdpa;
    d->setLoaderData = data ? data->u.pfnSetDeviceLoaderData : nullptr;

    uint32_t n = 0;
    inst->GetQueueFamilyProperties(physical, &n, nullptr);
    d->families.resize(n);
    inst->GetQueueFamilyProperties(physical, &n, d->families.data());
    inst->GetMemoryProperties(physical, &d->memory);
    VkPhysicalDeviceProperties props{};
    inst->GetProperties(physical, &props);
    d->timestampPeriod = props.limits.timestampPeriod;

#define LOAD(name) d->name = (PFN_vk##name)nextGdpa(*out, "vk" #name);
    LOAD(DestroyDevice) LOAD(GetDeviceQueue) LOAD(GetDeviceQueue2)
    LOAD(CreateSwapchainKHR) LOAD(DestroySwapchainKHR) LOAD(GetSwapchainImagesKHR) LOAD(QueuePresentKHR)
    LOAD(QueueSubmit) LOAD(QueueWaitIdle) LOAD(DeviceWaitIdle)
    LOAD(CreateCommandPool) LOAD(DestroyCommandPool) LOAD(AllocateCommandBuffers)
    LOAD(BeginCommandBuffer) LOAD(EndCommandBuffer) LOAD(ResetCommandBuffer)
    LOAD(CreateFence) LOAD(DestroyFence) LOAD(WaitForFences) LOAD(ResetFences) LOAD(GetFenceStatus)
    LOAD(CreateSemaphore) LOAD(DestroySemaphore)
    LOAD(CreateImage) LOAD(DestroyImage) LOAD(GetImageMemoryRequirements) LOAD(AllocateMemory)
    LOAD(FreeMemory) LOAD(BindImageMemory) LOAD(CreateImageView) LOAD(DestroyImageView)
    LOAD(CreateSampler) LOAD(DestroySampler)
    LOAD(CreateDescriptorSetLayout) LOAD(DestroyDescriptorSetLayout)
    LOAD(CreateDescriptorPool) LOAD(DestroyDescriptorPool) LOAD(AllocateDescriptorSets) LOAD(UpdateDescriptorSets)
    LOAD(CreatePipelineLayout) LOAD(DestroyPipelineLayout)
    LOAD(CreateShaderModule) LOAD(DestroyShaderModule)
    LOAD(CreateGraphicsPipelines) LOAD(DestroyPipeline)
    LOAD(CreateRenderPass) LOAD(DestroyRenderPass) LOAD(CreateFramebuffer) LOAD(DestroyFramebuffer)
    LOAD(CreateQueryPool) LOAD(DestroyQueryPool) LOAD(GetQueryPoolResults)
    LOAD(CmdPipelineBarrier) LOAD(CmdCopyImage) LOAD(CmdBeginRenderPass) LOAD(CmdEndRenderPass)
    LOAD(CmdBindPipeline) LOAD(CmdBindDescriptorSets) LOAD(CmdPushConstants) LOAD(CmdSetViewport)
    LOAD(CmdSetScissor) LOAD(CmdDraw) LOAD(CmdResetQueryPool) LOAD(CmdWriteTimestamp)
    LOAD(CreateBuffer) LOAD(DestroyBuffer) LOAD(GetBufferMemoryRequirements) LOAD(BindBufferMemory)
    LOAD(MapMemory) LOAD(CmdCopyImageToBuffer)
#undef LOAD

    std::lock_guard<std::mutex> lock(gMutex);
    gDevices[Key(*out)] = d;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_DestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) {
    DeviceData* d = nullptr;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = gDevices.find(Key(device));
        if (it != gDevices.end()) {
            d = it->second;
            gDevices.erase(it);
        }
    }
    if (!d) return;
    // The app may not use the device any more, so waiting here is safe and makes freeing everything safe.
    d->DeviceWaitIdle(device);
    for (auto& [handle, s] : d->swapchains) {
        FreeObjects(d, s->gpu);
        delete s;
    }
    d->swapchains.clear();
    for (auto& r : d->retired) FreeObjects(d, r.gpu);
    d->retired.clear();
    DestroyDeviceObjects(d);
    d->DestroyDevice(device, alloc);
    delete d;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_GetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue) {
    DeviceData* d = GetDevice(Key(device));
    d->GetDeviceQueue(device, family, index, queue);
    std::lock_guard<std::mutex> lock(gMutex);
    if (*queue) d->queueFamily[*queue] = family;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* queue) {
    DeviceData* d = GetDevice(Key(device));
    d->GetDeviceQueue2(device, info, queue);
    std::lock_guard<std::mutex> lock(gMutex);
    if (*queue) d->queueFamily[*queue] = info->queueFamilyIndex;
}

bool IsSrgbFormat(VkFormat f) {
    return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

bool IsSdrUnormFormat(VkFormat f) {
    return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_A8B8G8R8_UNORM_PACK32 ||
           f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
}

bool Filterable(DeviceData* d, VkFormat f, VkFormatFeatureFlags need) {
    VkFormatProperties fp{};
    d->inst->GetFormatProperties(d->physical, f, &fp);
    return (fp.optimalTilingFeatures & need) == need;
}

// How many swapchains this process has made. phosphor_dx.dll asks: above zero, the picture is the layer's to filter.
std::atomic<unsigned> gSwapchainsMade{0};

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci,
                                                           const VkAllocationCallbacks* alloc, VkSwapchainKHR* out) {
    DeviceData* d = GetDevice(Key(device));
    if (!rt::Active()) return d->CreateSwapchainKHR(device, ci, alloc, out);

    auto* s = new SwapchainData();
    s->format = ci->imageFormat;
    s->extent = ci->imageExtent;

    // SDR only in this version: plain sRGB color space, 8- or 10-bit formats, one layer, normal present modes.
    const bool shared = ci->presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR ||
                        ci->presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR;
    const bool sdr = ci->imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                     (IsSrgbFormat(ci->imageFormat) || IsSdrUnormFormat(ci->imageFormat)) && ci->imageArrayLayers == 1;
    VkSurfaceCapabilitiesKHR caps{};
    bool canCopy = false;
    if (sdr && !shared && d->inst->GetSurfaceCapabilities &&
        d->inst->GetSurfaceCapabilities(d->physical, ci->surface, &caps) == VK_SUCCESS) {
        canCopy = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                  (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    }
    const bool renderable = Filterable(d, ci->imageFormat, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);

    // The copy the shader reads: the sRGB twin of an 8-bit UNORM format when it can be sampled with filtering,
    // so filtering happens on linear values; otherwise the swapchain's own format, decoded in the shader.
    s->copyFormat = ci->imageFormat;
    const VkFormatFeatureFlags sampleNeed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    VkFormat twin = SrgbViewFormat(ci->imageFormat);
    if (twin != ci->imageFormat && Filterable(d, twin, sampleNeed)) s->copyFormat = twin;
    const bool sampleable = Filterable(d, s->copyFormat, sampleNeed);
    s->probeable = Filterable(d, s->copyFormat, VK_FORMAT_FEATURE_TRANSFER_SRC_BIT);

    VkSwapchainCreateInfoKHR mod = *ci;
    s->usable = sdr && !shared && canCopy && renderable && sampleable;
    if (s->usable) {
        mod.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        s->encodeSrgb = !IsSrgbFormat(ci->imageFormat);
        s->decodeSrgb = !IsSrgbFormat(s->copyFormat);
    } else {
        Log("Swapchain not filtered (format %d, color space %d, present mode %d): this version handles SDR only.",
            (int)ci->imageFormat, (int)ci->imageColorSpace, (int)ci->presentMode);
    }

    ++gSwapchainsMade;   // before the call: a driver may make a DXGI swap chain inside it
    VkResult r = d->CreateSwapchainKHR(device, &mod, alloc, out);
    if (r != VK_SUCCESS && s->usable && ci->oldSwapchain == VK_NULL_HANDLE) {
        // Retry with the game's own request, unfiltered. Not possible with an old swapchain: the failed call retired it.
        s->usable = false;
        r = d->CreateSwapchainKHR(device, ci, alloc, out);
    }
    if (r != VK_SUCCESS) {
        --gSwapchainsMade;
        delete s;
        return r;
    }
    s->handle = *out;
    std::lock_guard<std::mutex> lock(gMutex);
    d->swapchains[(uint64_t)*out] = s;
    return r;
}

VKAPI_ATTR void VKAPI_CALL Phosphor_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                        const VkAllocationCallbacks* alloc) {
    DeviceData* d = GetDevice(Key(device));
    SwapchainData* s = nullptr;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = d->swapchains.find((uint64_t)swapchain);
        if (it != d->swapchains.end()) {
            s = it->second;
            d->swapchains.erase(it);
        }
    }
    if (s) {
        // A present may still wait on this swapchain's semaphores: free its objects later, not now.
        Retire(d, s->gpu);
        delete s;
    }
    d->DestroySwapchainKHR(device, swapchain, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL Phosphor_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    DeviceData* d = GetDevice(Key(queue));
    if (!rt::Active()) return d->QueuePresentKHR(queue, info);
    rt::PollHotkeys(phosphor::kApiVulkan);
    CollectRetired(d);
    if (!rt::Enabled() || info->swapchainCount != 1) {
        NoteFrame(false, -1.0);
        return d->QueuePresentKHR(queue, info);
    }

    SwapchainData* s = nullptr;
    uint32_t family = UINT32_MAX;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = d->swapchains.find((uint64_t)info->pSwapchains[0]);
        if (it != d->swapchains.end()) s = it->second;
        auto q = d->queueFamily.find(queue);
        if (q != d->queueFamily.end()) family = q->second;
    }
    const bool graphics = family < d->families.size() && (d->families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT);
    if (s && s->failed && rt::ShouldRetry(s->retry)) {
        // Start over: the old objects are retired (freed once idle) and rebuilt below.
        Retire(d, s->gpu);
        s->gpu = nullptr;
        s->failed = false;
    }
    if (!s || !s->usable || s->failed || !graphics) {
        if (!s || !graphics) {
            static bool logged = false;
            if (!logged) {
                logged = true;
                Log(!s ? "Vulkan: a present went to a swapchain made before Phosphor loaded; it passes through."
                       : "Vulkan: a present came from a queue without graphics; it passes through.");
            }
        }
        if (s) rt::SetOutput(2);   // HDR, an unusual format, or set-up failed: frames pass through
        NoteFrame(false, -1.0);
        return d->QueuePresentKHR(queue, info);
    }

    if (s->gpu && s->family != family) {
        // Presented from another queue family: retire the old objects (freed later) and build on the new one.
        Retire(d, s->gpu);
        s->gpu = nullptr;
    }
    if (!s->gpu) {
        auto* g = new SwapchainObjects();
        if (!BuildObjects(d, s, family, g)) {
            FreeObjects(d, g);   // never submitted, safe to free now
            s->failed = true;
            rt::NoteFailure(s->retry, "Vulkan: could not set up the filter for this swapchain");
            NoteFrame(false, -1.0);
            return d->QueuePresentKHR(queue, info);
        }
        s->gpu = g;
        s->family = family;
    }

    const uint32_t index = info->pImageIndices[0];
    if (index >= s->gpu->slots.size()) {
        NoteFrame(false, -1.0);
        return d->QueuePresentKHR(queue, info);
    }
    VkSemaphore done = RunPass(d, s, queue, index, info);
    if (!done) return d->QueuePresentKHR(queue, info);

    VkPresentInfoKHR mod = *info;
    mod.waitSemaphoreCount = 1;
    mod.pWaitSemaphores = &done;
    return d->QueuePresentKHR(queue, &mod);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Phosphor_GetDeviceProcAddr(VkDevice device, const char* name);

PFN_vkVoidFunction DeviceHook(const char* name) {
#define HOOK(fn) if (std::strcmp(name, "vk" #fn) == 0) return (PFN_vkVoidFunction)&Phosphor_##fn;
    HOOK(GetDeviceProcAddr) HOOK(DestroyDevice) HOOK(GetDeviceQueue) HOOK(GetDeviceQueue2)
    HOOK(CreateSwapchainKHR) HOOK(DestroySwapchainKHR) HOOK(QueuePresentKHR)
#undef HOOK
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Phosphor_GetDeviceProcAddr(VkDevice device, const char* name) {
    if (PFN_vkVoidFunction f = DeviceHook(name)) return f;
    if (!device) return nullptr;
    DeviceData* d = GetDevice(Key(device));
    return d ? d->gdpa(device, name) : nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Phosphor_GetInstanceProcAddr(VkInstance instance, const char* name) {
#define HOOK(fn) if (std::strcmp(name, "vk" #fn) == 0) return (PFN_vkVoidFunction)&Phosphor_##fn;
    HOOK(GetInstanceProcAddr) HOOK(CreateInstance) HOOK(DestroyInstance) HOOK(CreateDevice)
#undef HOOK
    if (PFN_vkVoidFunction f = DeviceHook(name)) return f;
    if (!instance) return nullptr;
    InstanceData* d = GetInstance(Key(instance));
#ifndef _WIN32
    // Only when the driver has them: a game may ask to learn whether it runs on X11 or Wayland.
#define HOOK(fn) if (d && d->fn && std::strcmp(name, "vk" #fn) == 0) return (PFN_vkVoidFunction)&Phosphor_##fn;
    HOOK(CreateXcbSurfaceKHR) HOOK(CreateXlibSurfaceKHR) HOOK(CreateWaylandSurfaceKHR) HOOK(DestroySurfaceKHR)
#undef HOOK
#endif
    return d ? d->gipa(instance, name) : nullptr;
}

}  // namespace

PHOSPHOR_EXPORT unsigned PhosphorLayerSwapchains() { return gSwapchainsMade; }

PHOSPHOR_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED;
    v->pfnGetInstanceProcAddr = &Phosphor_GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = &Phosphor_GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    v->loaderLayerInterfaceVersion = 2;
    return VK_SUCCESS;
}

PHOSPHOR_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    return Phosphor_GetInstanceProcAddr(instance, name);
}

PHOSPHOR_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
    return Phosphor_GetDeviceProcAddr(device, name);
}
