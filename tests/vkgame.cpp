// A Vulkan stand-in game for the tests on real Windows: draws tests/dither_picture.h into its swapchain, one dot further
// each frame. Phosphor comes in the way it does in real games, as a Vulkan layer the loader puts in when the game starts.
//   vkgame.exe [--frames N] [--seconds N] [--hold-at N] [--dither LINES] [--status-out FILE] [--mutable 1] [--stubborn 1] [--layer DLL] [--deferred 1] [--flatline DLL]
// --hold-at N keeps presenting frame N's picture (so a screenshot sees a steady one). --mutable 1 makes the swapchain with
// a list of view formats, as DXVK does. It makes a new swapchain when a present says "suboptimal", as games do, unless
// --stubborn 1. "sees" in the results: the color spaces the driver's list holds.
// --layer DLL puts Phosphor's layer in by itself, as the loader would: Wine's own vulkan-1.dll loads no layers.
// --deferred 1 makes the swapchain with a flag HDR output can't take over (VK_EXT_swapchain_maintenance1).
// --flatline DLL loads the stand-in for Flatline (flatline_standin.cpp) and hands it each picture before it is presented.
// It ends after --frames or --seconds, whichever comes first. At the end it writes the Phosphor status block (if any) and the results to --status-out.
// vulkan-1.dll is loaded when the program starts, so it can sit next to it: GitHub's Windows machines have none.

#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/layer/status.h"
#include "dither_picture.h"

namespace {

FILE* g_out = stdout;

void Fail(const char* what, long code) {
    std::fprintf(g_out, "FAIL %s (%ld)\n", what, code);
    std::fclose(g_out);
    ExitProcess(1);
}
void Must(VkResult r, const char* what) {
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) Fail(what, r);
}

PFN_vkGetInstanceProcAddr g_get;
VkInstance g_instance;
template <typename Fn>
Fn Load(const char* name) {
    auto fn = (Fn)(void*)g_get(g_instance, name);
    if (!fn) Fail(name, 0);
    return fn;
}

// The loader's part for one layer: the next functions in line, handed over when the instance and the device are made.
PFN_vkGetInstanceProcAddr g_next;
VKAPI_ATTR VkResult VKAPI_CALL NoLoaderData(VkDevice, void*) { return VK_SUCCESS; }

VkResult MakeInstance(VkInstanceCreateInfo ci) {
    VkLayerInstanceLink next{};
    next.pfnNextGetInstanceProcAddr = g_next;
    VkLayerInstanceCreateInfo link{VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO};
    link.function = VK_LAYER_LINK_INFO;
    link.u.pLayerInfo = &next;
    if (g_next) ci.pNext = &link;
    return Load<PFN_vkCreateInstance>("vkCreateInstance")(&ci, nullptr, &g_instance);
}

VkResult MakeDevice(VkPhysicalDevice gpu, VkDeviceCreateInfo ci, VkDevice* device) {
    VkLayerDeviceCreateInfo data{VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO}, link = data;
    data.function = VK_LOADER_DATA_CALLBACK;
    data.u.pfnSetDeviceLoaderData = NoLoaderData;
    VkLayerDeviceLink next{};
    next.pfnNextGetInstanceProcAddr = g_next;
    if (g_next) next.pfnNextGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)(void*)g_next(g_instance, "vkGetDeviceProcAddr");
    link.pNext = &data;
    link.function = VK_LAYER_LINK_INFO;
    link.u.pLayerInfo = &next;
    if (g_next) ci.pNext = &link;
    return Load<PFN_vkCreateDevice>("vkCreateDevice")(gpu, &ci, nullptr, device);
}
#define VK(name) static const auto name = Load<PFN_##name>(#name)

}  // namespace

int main(int argc, char** argv) {
    int frames = 300, seconds = 0, holdAt = -1, lines = 240, viewFormats = 0, stubborn = 0, deferred = 0;
    const char *layer = nullptr, *flatline = nullptr;
    const int width = 1280, height = 720;
    for (int a = 1; a + 1 < argc; a += 2) {
        const std::string k = argv[a];
        if (k == "--frames") frames = std::atoi(argv[a + 1]);
        else if (k == "--hold-at") holdAt = std::atoi(argv[a + 1]);
        else if (k == "--dither") lines = std::atoi(argv[a + 1]);
        else if (k == "--mutable") viewFormats = std::atoi(argv[a + 1]);
        else if (k == "--stubborn") stubborn = std::atoi(argv[a + 1]);
        else if (k == "--deferred") deferred = std::atoi(argv[a + 1]);
        else if (k == "--seconds") seconds = std::atoi(argv[a + 1]), frames = 1000000;
        else if (k == "--layer") layer = argv[a + 1];
        else if (k == "--flatline") flatline = argv[a + 1];
        else if (k == "--status-out") g_out = std::fopen(argv[a + 1], "w");
    }
    if (!g_out) return 1;

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"vkgame";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"vkgame", L"Vulkan Test Game", WS_POPUP | WS_VISIBLE, 0, 0, width, height, nullptr, nullptr,
                                wc.hInstance, nullptr);

    HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
    if (!loader) Fail("vulkan-1.dll", (long)GetLastError());
    g_get = (PFN_vkGetInstanceProcAddr)(void*)GetProcAddress(loader, "vkGetInstanceProcAddr");
    if (layer) {
        HMODULE dll = LoadLibraryA(layer);
        auto negotiate = dll ? (PFN_vkNegotiateLoaderLayerInterfaceVersion)(void*)GetProcAddress(
                                   dll, "vkNegotiateLoaderLayerInterfaceVersion") : nullptr;
        VkNegotiateLayerInterface face{LAYER_NEGOTIATE_INTERFACE_STRUCT};
        face.loaderLayerInterfaceVersion = 2;
        if (!negotiate || negotiate(&face) != VK_SUCCESS) Fail(layer, (long)GetLastError());
        g_next = g_get;
        g_get = face.pfnGetInstanceProcAddr;
    }
    const char* const instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = instanceExtensions;
    Must(MakeInstance(ici), "vkCreateInstance");

    VK(vkEnumeratePhysicalDevices);
    VK(vkGetPhysicalDeviceProperties);
    VK(vkGetPhysicalDeviceMemoryProperties);
    VK(vkCreateWin32SurfaceKHR);
    VK(vkGetPhysicalDeviceSurfaceSupportKHR);
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    VK(vkGetPhysicalDeviceSurfaceFormatsKHR);
    VK(vkGetDeviceQueue);
    VK(vkCreateSwapchainKHR);
    VK(vkGetSwapchainImagesKHR);
    VK(vkDestroySwapchainKHR);
    VK(vkCreateBuffer);
    VK(vkGetBufferMemoryRequirements);
    VK(vkAllocateMemory);
    VK(vkBindBufferMemory);
    VK(vkMapMemory);
    VK(vkCreateCommandPool);
    VK(vkAllocateCommandBuffers);
    VK(vkBeginCommandBuffer);
    VK(vkEndCommandBuffer);
    VK(vkCmdPipelineBarrier);
    VK(vkCmdCopyBufferToImage);
    VK(vkCreateSemaphore);
    VK(vkAcquireNextImageKHR);
    VK(vkQueueSubmit);
    VK(vkQueuePresentKHR);
    VK(vkQueueWaitIdle);

    uint32_t count = 1;
    VkPhysicalDevice gpu{};
    vkEnumeratePhysicalDevices(g_instance, &count, &gpu);
    if (!gpu) Fail("no Vulkan device", 0);
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu, &props);
    std::fprintf(g_out, "Vulkan device: %s, pid %lu\n", props.deviceName, (unsigned long)GetCurrentProcessId());
    std::fflush(g_out);

    VkWin32SurfaceCreateInfoKHR wsi{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    wsi.hinstance = wc.hInstance;
    wsi.hwnd = hwnd;
    VkSurfaceKHR surface{};
    Must(vkCreateWin32SurfaceKHR(g_instance, &wsi, nullptr, &surface), "vkCreateWin32SurfaceKHR");
    VkBool32 presents = VK_FALSE;   // queue family 0 draws and presents on Mesa's software driver
    vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, surface, &presents);
    if (!presents) Fail("queue family 0 can't present", 0);
    VkSurfaceCapabilitiesKHR caps{};
    Must(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "surface capabilities");
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());
    VkSurfaceFormatKHR format{};
    for (const auto& f : formats)
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) format = f;
    if (format.format == VK_FORMAT_UNDEFINED) Fail("no BGRA format", 0);
    int hdrSpaces = 0;
    for (const auto& f : formats) hdrSpaces += f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    std::fprintf(g_out, "sees %u formats, %d not SDR\n", count, hdrSpaces);

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    const char* const deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME,
                                            VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = viewFormats ? 3 : 1;
    dci.ppEnabledExtensionNames = deviceExtensions;
    VkDevice device{};
    Must(MakeDevice(gpu, dci, &device), "vkCreateDevice");
    VkQueue queue{};
    vkGetDeviceQueue(device, 0, 0, &queue);

    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = caps.minImageCount < 3 && (!caps.maxImageCount || caps.maxImageCount >= 3) ? 3 : caps.minImageCount;
    sci.imageFormat = format.format;
    sci.imageColorSpace = format.colorSpace;
    sci.imageExtent = {(uint32_t)width, (uint32_t)height};
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    const VkFormat views[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB};
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = 2;
    list.pViewFormats = views;
    if (viewFormats) {
        sci.flags = VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
        sci.pNext = &list;
    }
    if (deferred) sci.flags |= VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_EXT;
    VkSwapchainKHR swapchain{};
    std::vector<VkImage> images;
    auto newSwapchain = [&] {
        const VkSwapchainKHR old = swapchain;
        sci.oldSwapchain = old;
        Must(vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain), "vkCreateSwapchainKHR");
        if (old) vkDestroySwapchainKHR(device, old, nullptr);
        vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
        images.resize(count);
        vkGetSwapchainImagesKHR(device, swapchain, &count, images.data());
    };
    newSwapchain();

    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = (VkDeviceSize)width * height * 4;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer{};
    Must(vkCreateBuffer(device, &bci, nullptr, &buffer), "vkCreateBuffer");
    VkMemoryRequirements need{};
    vkGetBufferMemoryRequirements(device, buffer, &need);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = need.size;
    const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((need.memoryTypeBits >> i & 1) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) mai.memoryTypeIndex = i;
    VkDeviceMemory staging{};
    Must(vkAllocateMemory(device, &mai, nullptr, &staging), "vkAllocateMemory");
    Must(vkBindBufferMemory(device, buffer, staging, 0), "vkBindBufferMemory");
    void* pixels = nullptr;
    Must(vkMapMemory(device, staging, 0, bci.size, 0, &pixels), "vkMapMemory");

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool{};
    Must(vkCreateCommandPool(device, &pci, nullptr, &pool), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = pool;
    cai.commandBufferCount = 1;
    VkCommandBuffer cb{};
    Must(vkAllocateCommandBuffers(device, &cai, &cb), "vkAllocateCommandBuffers");
    VkSemaphoreCreateInfo semi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired{};
    Must(vkCreateSemaphore(device, &semi, nullptr, &acquired), "vkCreateSemaphore");
    std::vector<VkSemaphore> drawn(8);   // one per image: a present may still hold the last one
    for (auto& s : drawn) Must(vkCreateSemaphore(device, &semi, nullptr, &s), "vkCreateSemaphore");

    using TakeFn = void(*)(const void*, UINT, UINT, HWND);
    const HMODULE flatlineDll = flatline ? LoadLibraryA(flatline) : nullptr;
    const auto take = flatlineDll ? (TakeFn)(void*)GetProcAddress(flatlineDll, "FlatlineTake") : nullptr;
    if (flatline && !take) Fail(flatline, (long)GetLastError());

    int presentFails = 0;
    const ULONGLONG start = GetTickCount64();
    for (int f = 0; f < frames && (!seconds || GetTickCount64() - start < seconds * 1000ull); ++f) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        if (holdAt < 0 || f <= holdAt) {
            const auto px = DitherPixels(width, height, lines, f, true);
            std::memcpy(pixels, px.data(), px.size() * 4);
        }
        uint32_t i = 0;
        Must(vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &i), "vkAcquireNextImageKHR");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &begin);
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = images[i];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {(uint32_t)width, (uint32_t)height, 1};
        vkCmdCopyBufferToImage(cb, buffer, images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = 0;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        vkEndCommandBuffer(cb);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &acquired;
        si.pWaitDstStageMask = &stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &drawn[i];
        Must(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &drawn[i];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain;
        pi.pImageIndices = &i;
        if (take) take(pixels, width, height, hwnd);
        const VkResult r = vkQueuePresentKHR(queue, &pi);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) ++presentFails;
        vkQueueWaitIdle(queue);
        if ((r == VK_SUBOPTIMAL_KHR || r == VK_ERROR_OUT_OF_DATE_KHR) && !stubborn) {
            newSwapchain();
            std::fprintf(g_out, "new swapchain at frame %d (%d)\n", f, (int)r);
            std::fflush(g_out);
        }
        Sleep(8);
    }

    std::fprintf(g_out, "present failures %d\n", presentFails);
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)GetCurrentProcessId());
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    auto* s = h ? (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (s)
        std::fprintf(g_out, "status: version %u enabled %u output %u api %u frames %llu lines %u hdr %u\n", s->version, s->enabled,
                     s->output, s->version >= 3 ? s->api : 0, (unsigned long long)s->frames, s->sourceLines,
                     s->version >= 4 ? s->hdr : 0);
    else
        std::fprintf(g_out, "status: none\n");
    std::fclose(g_out);
    return presentFails ? 2 : 0;
}
