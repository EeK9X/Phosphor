// Test stand-in for a Vulkan game, and for the part of the Vulkan loader that starts a layer (Wine's vulkan-1.dll has
// none). Runs under Wine or on Windows.
//   vkgame.exe [--layer PATH] [--frames N] [--hold-at N] [--status NAME --out FILE] [--format bgra|srgb|rgba|rgb10|fp16]
//              [--letterbox] [--resize-at N] [--swapchains N] [--together] [--also PATH]
//              [--hdr] [--no-copy] [--fail-setup] [--fail-submit N] [--no-swapchain]
// Uploads color bars and a white box, copies them into each swap chain and presents. The picture never moves, so two
// runs can be compared.
// --layer goes between this game and vulkan-1.dll. --also loads another DLL first. --hold-at waits at frame N until
// there is a file FILE.go, to take a screenshot. --swapchains opens that many windows, and --together presents them all with one call.
// The driver under the layer can also misbehave: --hdr says the swap chain is HDR10, --no-copy that its images can't be
// copied, --fail-setup fails the layer's first pipeline, --fail-submit its Nth submit. --no-swapchain makes a device
// without the swap chain extension and only looks for its functions.
// At the end it writes the results and Phosphor's status block (NAME-<process>) to --out.
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>
#include <vulkan/vk_layer.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../../src/layer/status.h"

namespace {

FILE* g_out = stdout;
bool g_hdr, g_noCopy, g_letterbox;
int g_failPipelines = 0, g_failSubmit = 0, g_layerSubmits = 0;
VkFormat g_format = VK_FORMAT_B8G8R8A8_UNORM;

[[noreturn]] void Fail(const char* what, long long r) {
    std::fprintf(g_out, "FAIL %s: %lld\n", what, r);
    std::fclose(g_out);
    ExitProcess(1);
}
#define CHECK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) Fail(#call, r_); } while (0)

// ---------------------------------------------------------------- the loader's part

PFN_vkGetInstanceProcAddr g_driver;       // vulkan-1.dll
PFN_vkGetDeviceProcAddr g_driverDevice;
VkInstance g_instance;
void* g_instanceTable[1];                 // the loader's dispatch tables: only their addresses matter here
void* g_deviceTable[1];

template <typename F>
F Driver(const char* name) { return (F)g_driver(g_instance, name); }
void SetTable(void* handle, void* table) { *(void**)handle = table; }

VKAPI_ATTR VkResult VKAPI_CALL LastCreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* out) {
    VkInstanceCreateInfo plain = *ci;
    plain.pNext = nullptr;   // the loader's own notes end here
    const VkResult r = ((PFN_vkCreateInstance)g_driver(nullptr, "vkCreateInstance"))(&plain, a, out);
    if (r == VK_SUCCESS) SetTable(*out, g_instanceTable);
    g_instance = *out;
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL LastCreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* a, VkDevice* out) {
    VkDeviceCreateInfo plain = *ci;
    plain.pNext = nullptr;
    const VkResult r = Driver<PFN_vkCreateDevice>("vkCreateDevice")(p, &plain, a, out);
    if (r == VK_SUCCESS) SetTable(*out, g_deviceTable);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL SetDeviceLoaderData(VkDevice device, void* object) {
    SetTable(object, *(void**)device);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL SurfaceCapabilities(VkPhysicalDevice p, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR* caps) {
    const VkResult r = Driver<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>("vkGetPhysicalDeviceSurfaceCapabilitiesKHR")(p, s, caps);
    if (g_noCopy) caps->supportedUsageFlags &= ~VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice d, const VkSwapchainCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    VkSwapchainCreateInfoKHR real = *ci;
    real.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    return ((PFN_vkCreateSwapchainKHR)g_driverDevice(d, "vkCreateSwapchainKHR"))(d, &real, a, out);
}
VKAPI_ATTR VkResult VKAPI_CALL CreatePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo* ci,
                                               const VkAllocationCallbacks* a, VkPipeline* out) {
    if (g_failPipelines > 0) {
        --g_failPipelines;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    return ((PFN_vkCreateGraphicsPipelines)g_driverDevice(d, "vkCreateGraphicsPipelines"))(d, c, n, ci, a, out);
}
PFN_vkQueueSubmit g_submit;
VKAPI_ATTR VkResult VKAPI_CALL LayerSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) {
    return ++g_layerSubmits == g_failSubmit ? VK_ERROR_OUT_OF_DEVICE_MEMORY : g_submit(q, n, s, f);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LastGetDeviceProcAddr(VkDevice d, const char* name) {
    PFN_vkVoidFunction real = g_driverDevice(d, name);
    if (!real) return nullptr;
    if (!std::strcmp(name, "vkCreateSwapchainKHR")) return (PFN_vkVoidFunction)CreateSwapchain;
    if (!std::strcmp(name, "vkCreateGraphicsPipelines")) return (PFN_vkVoidFunction)CreatePipelines;
    if (!std::strcmp(name, "vkQueueSubmit")) return (PFN_vkVoidFunction)LayerSubmit;
    return real;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL LastGetInstanceProcAddr(VkInstance i, const char* name) {
    if (!std::strcmp(name, "vkCreateInstance")) return (PFN_vkVoidFunction)LastCreateInstance;
    if (!std::strcmp(name, "vkCreateDevice")) return (PFN_vkVoidFunction)LastCreateDevice;
    if (!std::strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) return (PFN_vkVoidFunction)SurfaceCapabilities;
    return i ? g_driver(i, name) : nullptr;
}

// ---------------------------------------------------------------- the game

PFN_vkGetInstanceProcAddr g_gipa;   // the layer's, or the last ones above
PFN_vkGetDeviceProcAddr g_gdpa;
VkPhysicalDevice g_physical;
VkDevice g_device;
VkQueue g_queue;
VkCommandPool g_pool;

template <typename F>
F I(const char* name) {
    PFN_vkVoidFunction f = g_gipa(g_instance, name);
    if (!f) Fail(name, 0);
    return (F)f;
}
template <typename F>
F D(const char* name) {
    PFN_vkVoidFunction f = g_gdpa(g_device, name);
    if (!f) Fail(name, 0);
    return (F)f;
}
#define INST(fn) I<PFN_vk##fn>("vk" #fn)
#define DEV(fn) D<PFN_vk##fn>("vk" #fn)

struct Window {
    HWND hwnd;
    VkSurfaceKHR surface;
    VkSwapchainKHR swap = VK_NULL_HANDLE;
    int width, height;
    std::vector<VkImage> images;
    std::vector<VkSemaphore> drawn;   // per image
    std::vector<VkCommandBuffer> cmds;
    VkBuffer pixels = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkSemaphore acquired[2];
    VkFence fences[2];
};

void Pump() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

// 8-bit red, green and blue: bars on the top half, a white box below.
void Color(int x, int y, int w, int h, int rgb[3]) {
    static const int bars[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0}, {255, 0, 255}, {255, 0, 0}, {0, 0, 255}, {51, 51, 51}};
    static const int back[3] = {5, 5, 13}, white[3] = {255, 255, 255}, black[3] = {0, 0, 0};
    const int* c = y < h / 2 ? bars[x * 8 / w] : back;
    if (y >= h / 2 + 60 && y < h / 2 + 200 && x >= w / 4 && x < w / 2) c = white;
    if (g_letterbox && (y < h / 8 || y >= h - h / 8)) c = black;
    std::memcpy(rgb, c, sizeof(back));
}

void FillPixels(Window& w) {
    const int texel = g_format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = (VkDeviceSize)w.width * w.height * texel;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    CHECK(DEV(CreateBuffer)(g_device, &bi, nullptr, &w.pixels));
    VkMemoryRequirements req;
    DEV(GetBufferMemoryRequirements)(g_device, w.pixels, &req);
    VkPhysicalDeviceMemoryProperties mp;
    INST(GetPhysicalDeviceMemoryProperties)(g_physical, &mp);
    VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, 0};
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (mi.memoryTypeIndex < mp.memoryTypeCount && (!(req.memoryTypeBits >> mi.memoryTypeIndex & 1) ||
                                                      (mp.memoryTypes[mi.memoryTypeIndex].propertyFlags & want) != want)) ++mi.memoryTypeIndex;
    CHECK(DEV(AllocateMemory)(g_device, &mi, nullptr, &w.memory));
    CHECK(DEV(BindBufferMemory)(g_device, w.pixels, w.memory, 0));
    void* data;
    CHECK(DEV(MapMemory)(g_device, w.memory, 0, VK_WHOLE_SIZE, 0, &data));
    for (int y = 0; y < w.height; ++y)
        for (int x = 0; x < w.width; ++x) {
            int c[3];
            Color(x, y, w.width, w.height, c);
            const size_t i = (size_t)y * w.width + x;
            if (texel == 8) {
                uint16_t* px = (uint16_t*)data + i * 4;
                for (int k = 0; k < 3; ++k) px[k] = c[k] ? 0x3C00 : 0;   // 1.0
                px[3] = 0x3C00;
            } else if (g_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
                ((uint32_t*)data)[i] = 3u << 30 | (uint32_t)(c[2] * 1023 / 255) << 20 | (uint32_t)(c[1] * 1023 / 255) << 10 | (uint32_t)(c[0] * 1023 / 255);
            } else {
                const bool rgba = g_format == VK_FORMAT_R8G8B8A8_UNORM;
                ((uint32_t*)data)[i] = 0xff000000u | (uint32_t)c[rgba ? 2 : 0] << 16 | (uint32_t)c[1] << 8 | (uint32_t)c[rgba ? 0 : 2];
            }
        }
    DEV(UnmapMemory)(g_device, w.memory);
}

void FreePictures(Window& w) {
    for (VkSemaphore s : w.drawn) DEV(DestroySemaphore)(g_device, s, nullptr);
    DEV(FreeCommandBuffers)(g_device, g_pool, (uint32_t)w.cmds.size(), w.cmds.data());
    DEV(DestroyBuffer)(g_device, w.pixels, nullptr);
    DEV(FreeMemory)(g_device, w.memory, nullptr);
}

// The swap chain (again after a resize), and commands that copy the picture into each of its images.
void MakePictures(Window& w) {
    VkSurfaceCapabilitiesKHR caps;
    CHECK(INST(GetPhysicalDeviceSurfaceCapabilitiesKHR)(g_physical, w.surface, &caps));
    w.width = (int)caps.currentExtent.width;
    w.height = (int)caps.currentExtent.height;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = w.surface;
    ci.minImageCount = caps.minImageCount > 3 ? caps.minImageCount : 3;
    ci.imageFormat = g_format;
    ci.imageColorSpace = g_hdr ? VK_COLOR_SPACE_HDR10_ST2084_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = caps.currentExtent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = w.swap;
    CHECK(DEV(CreateSwapchainKHR)(g_device, &ci, nullptr, &w.swap));
    if (ci.oldSwapchain) DEV(DestroySwapchainKHR)(g_device, ci.oldSwapchain, nullptr);
    uint32_t n = 0;
    CHECK(DEV(GetSwapchainImagesKHR)(g_device, w.swap, &n, nullptr));
    w.images.resize(n);
    CHECK(DEV(GetSwapchainImagesKHR)(g_device, w.swap, &n, w.images.data()));
    FillPixels(w);
    w.cmds.resize(n);
    w.drawn.resize(n);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, n};
    CHECK(DEV(AllocateCommandBuffers)(g_device, &ai, w.cmds.data()));
    for (uint32_t i = 0; i < n; ++i) {
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CHECK(DEV(CreateSemaphore)(g_device, &si, nullptr, &w.drawn[i]));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        CHECK(DEV(BeginCommandBuffer)(w.cmds[i], &bi));
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = w.images[i];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        DEV(CmdPipelineBarrier)(w.cmds[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy c{};
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageExtent = {(uint32_t)w.width, (uint32_t)w.height, 1};
        DEV(CmdCopyBufferToImage)(w.cmds[i], w.pixels, w.images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = 0;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        DEV(CmdPipelineBarrier)(w.cmds[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        CHECK(DEV(EndCommandBuffer)(w.cmds[i]));
    }
}

void Report(const char* name) {
    char block[64];
    std::snprintf(block, sizeof block, "Local\\%s-%lu", name, (unsigned long)GetCurrentProcessId());
    HANDLE h = OpenFileMappingA(FILE_MAP_READ, FALSE, block);
    auto* s = h ? (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::StatusBlock)) : nullptr;
    if (!s) {
        std::fprintf(g_out, "status: none\n");
        return;
    }
    std::fprintf(g_out, "status: enabled %u output %u api %u hdr %u lines %u mask %d frames %llu gpu %s\n", s->enabled, s->output, s->api, s->hdr,
                 s->sourceLines, s->mask, (unsigned long long)s->frames, s->gpuMs >= 0 ? "known" : "unknown");
}

}  // namespace

int main(int argc, char** argv) {
    std::string layer, also, out, status = "PhosphorStatus";
    int frames = 120, holdAt = 0, resizeAt = 0, windows = 1;
    bool together = false, noSwapchain = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&] { return std::string(++i < argc ? argv[i] : ""); };
        if (a == "--layer") layer = next();
        else if (a == "--also") also = next();
        else if (a == "--out") out = next();
        else if (a == "--status") status = next();
        else if (a == "--frames") frames = std::atoi(next().c_str());
        else if (a == "--hold-at") holdAt = std::atoi(next().c_str());
        else if (a == "--resize-at") resizeAt = std::atoi(next().c_str());
        else if (a == "--swapchains") windows = std::atoi(next().c_str());
        else if (a == "--together") together = true;
        else if (a == "--letterbox") g_letterbox = true;
        else if (a == "--hdr") g_hdr = true;
        else if (a == "--no-copy") g_noCopy = true;
        else if (a == "--fail-setup") g_failPipelines = 1;
        else if (a == "--fail-submit") g_failSubmit = std::atoi(next().c_str());
        else if (a == "--no-swapchain") noSwapchain = true;
        else if (a == "--format") {
            const std::string f = next();
            g_format = f == "srgb" ? VK_FORMAT_B8G8R8A8_SRGB : f == "rgba" ? VK_FORMAT_R8G8B8A8_UNORM : f == "rgb10" ? VK_FORMAT_A2B10G10R10_UNORM_PACK32
                     : f == "fp16" ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM;
        } else Fail(argv[i], 0);
    }
    if (!out.empty()) g_out = std::fopen(out.c_str(), "w");
    if (!g_out) return 1;
    if (!also.empty()) std::fprintf(g_out, "also: %s\n", LoadLibraryA(also.c_str()) ? "ok" : "failed");

    HMODULE vulkan = LoadLibraryW(L"vulkan-1.dll");
    g_driver = vulkan ? (PFN_vkGetInstanceProcAddr)GetProcAddress(vulkan, "vkGetInstanceProcAddr") : nullptr;
    if (!g_driver) Fail("vulkan-1.dll", GetLastError());
    g_gipa = LastGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr layerGdpa = nullptr;
    if (!layer.empty()) {
        HMODULE m = LoadLibraryA(layer.c_str());
        auto negotiate = m ? (PFN_vkNegotiateLoaderLayerInterfaceVersion)GetProcAddress(m, "vkNegotiateLoaderLayerInterfaceVersion") : nullptr;
        if (!negotiate) Fail(layer.c_str(), GetLastError());
        VkNegotiateLayerInterface v{};
        v.sType = LAYER_NEGOTIATE_INTERFACE_STRUCT;
        v.loaderLayerInterfaceVersion = 2;
        CHECK(negotiate(&v));
        g_gipa = v.pfnGetInstanceProcAddr;
        layerGdpa = v.pfnGetDeviceProcAddr;
    }

    // The instance, with the loader's note for the layer in the chain.
    const char* instExt[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkLayerInstanceLink instLink{nullptr, LastGetInstanceProcAddr, nullptr};
    VkLayerInstanceCreateInfo instNote{};
    instNote.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO;
    instNote.function = VK_LAYER_LINK_INFO;
    instNote.u.pLayerInfo = &instLink;
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ii.pNext = &instNote;
    ii.pApplicationInfo = &app;
    ii.enabledExtensionCount = 2;
    ii.ppEnabledExtensionNames = instExt;
    VkInstance instance;
    CHECK(((PFN_vkCreateInstance)g_gipa(nullptr, "vkCreateInstance"))(&ii, nullptr, &instance));
    if (!layer.empty() && instNote.u.pLayerInfo) Fail("the layer left the instance chain as it was", 0);
    uint32_t n = 1;
    INST(EnumeratePhysicalDevices)(g_instance, &n, &g_physical);
    if (n < 1) Fail("no graphics card", 0);
    SetTable(g_physical, g_instanceTable);
    g_driverDevice = Driver<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");

    // The device, with two notes.
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    const char* devExt[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkLayerDeviceLink devLink{nullptr, LastGetInstanceProcAddr, LastGetDeviceProcAddr};
    VkLayerDeviceCreateInfo linkNote{}, dataNote{};
    dataNote.sType = linkNote.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
    dataNote.function = VK_LOADER_DATA_CALLBACK;
    dataNote.u.pfnSetDeviceLoaderData = SetDeviceLoaderData;
    dataNote.pNext = &linkNote;
    linkNote.function = VK_LAYER_LINK_INFO;
    linkNote.u.pLayerInfo = &devLink;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.pNext = &dataNote;
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = noSwapchain ? 0 : 1;
    di.ppEnabledExtensionNames = devExt;
    CHECK(INST(CreateDevice)(g_physical, &di, nullptr, &g_device));
    g_gdpa = layerGdpa ? layerGdpa : LastGetDeviceProcAddr;
    g_submit = (PFN_vkQueueSubmit)g_driverDevice(g_device, "vkQueueSubmit");   // the game's own never fails
    if (noSwapchain) {
        for (const char* f : {"vkCreateSwapchainKHR", "vkQueuePresentKHR", "vkGetDeviceQueue", "vkNoSuchFunction"})
            std::fprintf(g_out, "%s: %s\n", f, g_gdpa(g_device, f) ? "there" : "missing");
        DEV(DestroyDevice)(g_device, nullptr);
        INST(DestroyInstance)(g_instance, nullptr);
        std::fclose(g_out);
        return 0;
    }
    DEV(GetDeviceQueue)(g_device, 0, 0, &g_queue);
    SetTable(g_queue, g_deviceTable);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    CHECK(DEV(CreateCommandPool)(g_device, &pi, nullptr, &g_pool));

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"vkgame";
    RegisterClassW(&wc);
    std::vector<Window> all((size_t)windows);
    for (int i = 0; i < windows; ++i) {
        Window& w = all[(size_t)i];
        w.hwnd = CreateWindowW(L"vkgame", L"Vulkan stand-in game", WS_POPUP | WS_VISIBLE, i * (1280 / windows), 0, 1280 / windows, 720, nullptr, nullptr, wc.hInstance, nullptr);
        Pump();
        VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0, wc.hInstance, w.hwnd};
        CHECK(INST(CreateWin32SurfaceKHR)(g_instance, &si, nullptr, &w.surface));
        VkBool32 can = VK_FALSE;
        CHECK(INST(GetPhysicalDeviceSurfaceSupportKHR)(g_physical, 0, w.surface, &can));
        if (!can) Fail("the queue can't present", 0);
        MakePictures(w);
        for (int k = 0; k < 2; ++k) {
            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
            CHECK(DEV(CreateSemaphore)(g_device, &sci, nullptr, &w.acquired[k]));
            CHECK(DEV(CreateFence)(g_device, &fi, nullptr, &w.fences[k]));
        }
    }

    auto acquire = DEV(AcquireNextImageKHR);
    auto present = DEV(QueuePresentKHR);
    auto wait = DEV(WaitForFences);
    auto reset = DEV(ResetFences);
    int failures = 0;
    for (int frame = 0; frame < frames; ++frame) {
        Pump();
        if (holdAt && frame == holdAt) {
            std::fprintf(g_out, "holding\n");
            Report(status.c_str());
            std::fflush(g_out);
            while (GetFileAttributesA((out + ".go").c_str()) == INVALID_FILE_ATTRIBUTES) { Pump(); Sleep(20); }
        }
        if (resizeAt && frame == resizeAt) {
            CHECK(DEV(DeviceWaitIdle)(g_device));
            for (Window& w : all) {
                SetWindowPos(w.hwnd, nullptr, 0, 0, 800, 600, SWP_NOMOVE | SWP_NOZORDER);
                Pump();
                FreePictures(w);
                MakePictures(w);
                std::fprintf(g_out, "resized to %dx%d\n", w.width, w.height);
            }
        }
        std::vector<uint32_t> index(all.size());
        std::vector<VkSemaphore> done(all.size());
        std::vector<VkSwapchainKHR> swaps(all.size());
        for (size_t i = 0; i < all.size(); ++i) {
            Window& w = all[i];
            const int k = frame % 2;
            CHECK(wait(g_device, 1, &w.fences[k], VK_TRUE, UINT64_MAX));
            CHECK(reset(g_device, 1, &w.fences[k]));
            const VkResult got = acquire(g_device, w.swap, UINT64_MAX, w.acquired[k], VK_NULL_HANDLE, &index[i]);
            if (got != VK_SUCCESS && got != VK_SUBOPTIMAL_KHR) Fail("acquire", got);
            swaps[i] = w.swap;
            done[i] = w.drawn[index[i]];
            const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &w.acquired[k], &stage, 1, &w.cmds[index[i]], 1, &done[i]};
            CHECK(g_submit(g_queue, 1, &si, w.fences[k]));
        }
        const uint32_t each = together ? (uint32_t)all.size() : 1;
        for (size_t i = 0; i < all.size(); i += each) {
            VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, each, &done[i], each, &swaps[i], &index[i], nullptr};
            const VkResult r = present(g_queue, &info);
            if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) ++failures;
        }
    }
    std::fprintf(g_out, "present failures %d\n", failures);
    Report(status.c_str());

    CHECK(DEV(DeviceWaitIdle)(g_device));
    for (Window& w : all) {
        FreePictures(w);
        for (int k = 0; k < 2; ++k) {
            DEV(DestroySemaphore)(g_device, w.acquired[k], nullptr);
            DEV(DestroyFence)(g_device, w.fences[k], nullptr);
        }
        DEV(DestroySwapchainKHR)(g_device, w.swap, nullptr);
        INST(DestroySurfaceKHR)(g_instance, w.surface, nullptr);
    }
    DEV(DestroyCommandPool)(g_device, g_pool, nullptr);
    DEV(DestroyDevice)(g_device, nullptr);
    INST(DestroyInstance)(g_instance, nullptr);
    std::fprintf(g_out, "ended\n");
    std::fclose(g_out);
    return 0;
}
