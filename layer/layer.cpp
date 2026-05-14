// XR_APILAYER_DXVK_d3d_interop
// Translates D3D graphics bindings to Vulkan using DXVK/vkd3d interop.
// Supports XR_KHR_D3D11_enable (via DXVK) and XR_KHR_D3D12_enable (via vkd3d).
//
// D3D11: App renders to proxy textures; layer blits to swapchain on release.
// D3D12: Swapchain VkImages are wrapped as ID3D12Resources (direct, no blit).

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <unordered_map>
#include <algorithm>

#include <windows.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_2.h>

#include <vulkan/vulkan.h>

#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include "dxvk_interop.h"
#include "d3d12_interop.h"

// ============================================================================
// Helpers
// ============================================================================

#if defined(__GNUC__)
#define LAYER_EXPORT __attribute__((visibility("default")))
#else
#define LAYER_EXPORT
#endif

static bool g_debug = false;

#define LOG(fmt, ...) fprintf(stderr, "[d3d-xr] " fmt "\n", ##__VA_ARGS__)
#define DBG(fmt, ...) do { if (g_debug) LOG(fmt, ##__VA_ARGS__); } while(0)

static const char *LAYER_NAME = "XR_APILAYER_DXVK_d3d_interop";

// ============================================================================
// Format translation (based on DXVK's dxgi_format.cpp)
// ============================================================================

struct FormatPair {
    DXGI_FORMAT dxgi;
    VkFormat vk;
};

static const FormatPair g_formatTable[] = {
    // 128-bit
    {DXGI_FORMAT_R32G32B32A32_FLOAT,     VK_FORMAT_R32G32B32A32_SFLOAT},
    {DXGI_FORMAT_R32G32B32A32_UINT,      VK_FORMAT_R32G32B32A32_UINT},
    {DXGI_FORMAT_R32G32B32A32_SINT,      VK_FORMAT_R32G32B32A32_SINT},
    // 96-bit
    {DXGI_FORMAT_R32G32B32_FLOAT,        VK_FORMAT_R32G32B32_SFLOAT},
    {DXGI_FORMAT_R32G32B32_UINT,         VK_FORMAT_R32G32B32_UINT},
    {DXGI_FORMAT_R32G32B32_SINT,         VK_FORMAT_R32G32B32_SINT},
    // 64-bit
    {DXGI_FORMAT_R16G16B16A16_FLOAT,     VK_FORMAT_R16G16B16A16_SFLOAT},
    {DXGI_FORMAT_R16G16B16A16_UNORM,     VK_FORMAT_R16G16B16A16_UNORM},
    {DXGI_FORMAT_R16G16B16A16_UINT,      VK_FORMAT_R16G16B16A16_UINT},
    {DXGI_FORMAT_R16G16B16A16_SNORM,     VK_FORMAT_R16G16B16A16_SNORM},
    {DXGI_FORMAT_R16G16B16A16_SINT,      VK_FORMAT_R16G16B16A16_SINT},
    {DXGI_FORMAT_R32G32_FLOAT,           VK_FORMAT_R32G32_SFLOAT},
    {DXGI_FORMAT_R32G32_UINT,            VK_FORMAT_R32G32_UINT},
    {DXGI_FORMAT_R32G32_SINT,            VK_FORMAT_R32G32_SINT},
    // 32-bit depth/stencil
    {DXGI_FORMAT_D32_FLOAT_S8X24_UINT,   VK_FORMAT_D32_SFLOAT_S8_UINT},
    // 32-bit packed
    {DXGI_FORMAT_R10G10B10A2_UNORM,      VK_FORMAT_A2B10G10R10_UNORM_PACK32},
    {DXGI_FORMAT_R10G10B10A2_UINT,       VK_FORMAT_A2B10G10R10_UINT_PACK32},
    {DXGI_FORMAT_R11G11B10_FLOAT,        VK_FORMAT_B10G11R11_UFLOAT_PACK32},
    {DXGI_FORMAT_R9G9B9E5_SHAREDEXP,     VK_FORMAT_E5B9G9R9_UFLOAT_PACK32},
    // 32-bit RGBA
    {DXGI_FORMAT_R8G8B8A8_UNORM,         VK_FORMAT_R8G8B8A8_UNORM},
    {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,    VK_FORMAT_R8G8B8A8_SRGB},
    {DXGI_FORMAT_R8G8B8A8_UINT,          VK_FORMAT_R8G8B8A8_UINT},
    {DXGI_FORMAT_R8G8B8A8_SNORM,         VK_FORMAT_R8G8B8A8_SNORM},
    {DXGI_FORMAT_R8G8B8A8_SINT,          VK_FORMAT_R8G8B8A8_SINT},
    // 32-bit RG
    {DXGI_FORMAT_R16G16_FLOAT,           VK_FORMAT_R16G16_SFLOAT},
    {DXGI_FORMAT_R16G16_UNORM,           VK_FORMAT_R16G16_UNORM},
    {DXGI_FORMAT_R16G16_UINT,            VK_FORMAT_R16G16_UINT},
    {DXGI_FORMAT_R16G16_SNORM,           VK_FORMAT_R16G16_SNORM},
    {DXGI_FORMAT_R16G16_SINT,            VK_FORMAT_R16G16_SINT},
    // 32-bit depth
    {DXGI_FORMAT_D32_FLOAT,              VK_FORMAT_D32_SFLOAT},
    {DXGI_FORMAT_R32_FLOAT,              VK_FORMAT_R32_SFLOAT},
    {DXGI_FORMAT_R32_UINT,               VK_FORMAT_R32_UINT},
    {DXGI_FORMAT_R32_SINT,               VK_FORMAT_R32_SINT},
    {DXGI_FORMAT_D24_UNORM_S8_UINT,      VK_FORMAT_D24_UNORM_S8_UINT},
    // 16-bit RG
    {DXGI_FORMAT_R8G8_UNORM,             VK_FORMAT_R8G8_UNORM},
    {DXGI_FORMAT_R8G8_UINT,              VK_FORMAT_R8G8_UINT},
    {DXGI_FORMAT_R8G8_SNORM,             VK_FORMAT_R8G8_SNORM},
    {DXGI_FORMAT_R8G8_SINT,              VK_FORMAT_R8G8_SINT},
    // 16-bit R
    {DXGI_FORMAT_R16_FLOAT,              VK_FORMAT_R16_SFLOAT},
    {DXGI_FORMAT_D16_UNORM,              VK_FORMAT_D16_UNORM},
    {DXGI_FORMAT_R16_UNORM,              VK_FORMAT_R16_UNORM},
    {DXGI_FORMAT_R16_UINT,               VK_FORMAT_R16_UINT},
    {DXGI_FORMAT_R16_SNORM,              VK_FORMAT_R16_SNORM},
    {DXGI_FORMAT_R16_SINT,               VK_FORMAT_R16_SINT},
    // 8-bit R
    {DXGI_FORMAT_R8_UNORM,               VK_FORMAT_R8_UNORM},
    {DXGI_FORMAT_R8_UINT,                VK_FORMAT_R8_UINT},
    {DXGI_FORMAT_R8_SNORM,               VK_FORMAT_R8_SNORM},
    {DXGI_FORMAT_R8_SINT,                VK_FORMAT_R8_SINT},
    {DXGI_FORMAT_A8_UNORM,               VK_FORMAT_R8_UNORM},
    // BGRA
    {DXGI_FORMAT_B8G8R8A8_UNORM,         VK_FORMAT_B8G8R8A8_UNORM},
    {DXGI_FORMAT_B8G8R8X8_UNORM,         VK_FORMAT_B8G8R8A8_UNORM},
    {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,    VK_FORMAT_B8G8R8A8_SRGB},
    {DXGI_FORMAT_B8G8R8X8_UNORM_SRGB,    VK_FORMAT_B8G8R8A8_SRGB},
    // 16-bit packed
    {DXGI_FORMAT_B5G6R5_UNORM,           VK_FORMAT_R5G6B5_UNORM_PACK16},
    {DXGI_FORMAT_B5G5R5A1_UNORM,         VK_FORMAT_A1R5G5B5_UNORM_PACK16},
    {DXGI_FORMAT_B4G4R4A4_UNORM,         VK_FORMAT_A4R4G4B4_UNORM_PACK16},
    // Block-compressed (BC1-BC7)
    {DXGI_FORMAT_BC1_UNORM,              VK_FORMAT_BC1_RGBA_UNORM_BLOCK},
    {DXGI_FORMAT_BC1_UNORM_SRGB,         VK_FORMAT_BC1_RGBA_SRGB_BLOCK},
    {DXGI_FORMAT_BC2_UNORM,              VK_FORMAT_BC2_UNORM_BLOCK},
    {DXGI_FORMAT_BC2_UNORM_SRGB,         VK_FORMAT_BC2_SRGB_BLOCK},
    {DXGI_FORMAT_BC3_UNORM,              VK_FORMAT_BC3_UNORM_BLOCK},
    {DXGI_FORMAT_BC3_UNORM_SRGB,         VK_FORMAT_BC3_SRGB_BLOCK},
    {DXGI_FORMAT_BC4_UNORM,              VK_FORMAT_BC4_UNORM_BLOCK},
    {DXGI_FORMAT_BC4_SNORM,              VK_FORMAT_BC4_SNORM_BLOCK},
    {DXGI_FORMAT_BC5_UNORM,              VK_FORMAT_BC5_UNORM_BLOCK},
    {DXGI_FORMAT_BC5_SNORM,              VK_FORMAT_BC5_SNORM_BLOCK},
    {DXGI_FORMAT_BC6H_UF16,              VK_FORMAT_BC6H_UFLOAT_BLOCK},
    {DXGI_FORMAT_BC6H_SF16,              VK_FORMAT_BC6H_SFLOAT_BLOCK},
    {DXGI_FORMAT_BC7_UNORM,              VK_FORMAT_BC7_UNORM_BLOCK},
    {DXGI_FORMAT_BC7_UNORM_SRGB,         VK_FORMAT_BC7_SRGB_BLOCK},
};
static const size_t g_formatTableSize = sizeof(g_formatTable) / sizeof(g_formatTable[0]);

static int64_t vk_to_dxgi(int64_t vkFmt) {
    for (size_t i = 0; i < g_formatTableSize; i++)
        if ((int64_t)g_formatTable[i].vk == vkFmt)
            return (int64_t)g_formatTable[i].dxgi;
    return -1;
}

static int64_t dxgi_to_vk(int64_t dxgiFmt) {
    for (size_t i = 0; i < g_formatTableSize; i++)
        if ((int64_t)g_formatTable[i].dxgi == dxgiFmt)
            return (int64_t)g_formatTable[i].vk;
    return -1;
}

// ============================================================================
// Layer state
// ============================================================================

enum class D3DApi { None, D3D11, D3D12 };

// Next-layer dispatch (only functions we intercept)
struct NextDispatch {
    PFN_xrGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_xrDestroyInstance DestroyInstance = nullptr;
    PFN_xrCreateSession CreateSession = nullptr;
    PFN_xrDestroySession DestroySession = nullptr;
    PFN_xrEnumerateSwapchainFormats EnumerateSwapchainFormats = nullptr;
    PFN_xrCreateSwapchain CreateSwapchain = nullptr;
    PFN_xrDestroySwapchain DestroySwapchain = nullptr;
    PFN_xrEnumerateSwapchainImages EnumerateSwapchainImages = nullptr;
    PFN_xrAcquireSwapchainImage AcquireSwapchainImage = nullptr;
    PFN_xrReleaseSwapchainImage ReleaseSwapchainImage = nullptr;
    PFN_xrEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
};

// Per-swapchain state
struct SwapchainState {
    XrSwapchain handle = XR_NULL_HANDLE;
    uint32_t width = 0, height = 0;
    int64_t vkFormat = 0;

    // D3D11: Proxy textures (app renders to these, layer blits to swapchain)
    std::vector<ID3D11Texture2D*> proxyTextures;
    // D3D12: Wrapped resources (app renders directly to swapchain VkImages)
    std::vector<ID3D12Resource*> d3d12Resources;
    // Real swapchain VkImages (from runtime)
    std::vector<VkImage> swapchainImages;
    // Currently acquired image index
    uint32_t acquiredIndex = 0;
};

// Per-session state
struct SessionState {
    XrSession handle = XR_NULL_HANDLE;
    D3DApi api = D3DApi::None;

    // D3D11 (DXVK interop)
    ID3D11Device *d3d11Device = nullptr;
    ID3D11DeviceContext *d3d11Context = nullptr;
    IDXGIVkInteropDevice *interopDevice = nullptr;
    IDXGIVkInteropDevice1 *interopDevice1 = nullptr;

    // D3D12 (vkd3d interop)
    ID3D12Device *d3d12Device = nullptr;
    ID3D12CommandQueue *d3d12Queue = nullptr;

    // Vulkan handles (from DXVK or vkd3d)
    VkInstance vkInstance = VK_NULL_HANDLE;
    VkPhysicalDevice vkPhysDevice = VK_NULL_HANDLE;
    VkDevice vkDevice = VK_NULL_HANDLE;
    VkQueue vkQueue = VK_NULL_HANDLE;
    uint32_t queueFamilyIndex = 0;
    uint32_t queueIndex = 0;

    // Command pool for blit operations (D3D11 path)
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmdBuf = VK_NULL_HANDLE;
};

// Global layer state
static XrInstance g_instance = XR_NULL_HANDLE;
static NextDispatch g_next = {};
static SessionState g_session = {};
static std::unordered_map<XrSwapchain, SwapchainState> g_swapchains;

// Vulkan function pointers (loaded from DXVK's device)
static PFN_vkCreateCommandPool pfn_vkCreateCommandPool = nullptr;
static PFN_vkDestroyCommandPool pfn_vkDestroyCommandPool = nullptr;
static PFN_vkAllocateCommandBuffers pfn_vkAllocateCommandBuffers = nullptr;
static PFN_vkFreeCommandBuffers pfn_vkFreeCommandBuffers = nullptr;
static PFN_vkBeginCommandBuffer pfn_vkBeginCommandBuffer = nullptr;
static PFN_vkEndCommandBuffer pfn_vkEndCommandBuffer = nullptr;
static PFN_vkCmdPipelineBarrier pfn_vkCmdPipelineBarrier = nullptr;
static PFN_vkCmdCopyImage pfn_vkCmdCopyImage = nullptr;
static PFN_vkQueueSubmit pfn_vkQueueSubmit = nullptr;
static PFN_vkQueueWaitIdle pfn_vkQueueWaitIdle = nullptr;
static PFN_vkResetCommandBuffer pfn_vkResetCommandBuffer = nullptr;
static PFN_vkGetDeviceProcAddr pfn_vkGetDeviceProcAddr = nullptr;

static void load_vk_functions(VkInstance instance, VkDevice device) {
    // Get vkGetDeviceProcAddr from instance
    pfn_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)
        ::vkGetInstanceProcAddr(instance, "vkGetDeviceProcAddr");

    #define LOAD_DEV(fn) pfn_##fn = (PFN_##fn)pfn_vkGetDeviceProcAddr(device, #fn)
    LOAD_DEV(vkCreateCommandPool);
    LOAD_DEV(vkDestroyCommandPool);
    LOAD_DEV(vkAllocateCommandBuffers);
    LOAD_DEV(vkFreeCommandBuffers);
    LOAD_DEV(vkBeginCommandBuffer);
    LOAD_DEV(vkEndCommandBuffer);
    LOAD_DEV(vkCmdPipelineBarrier);
    LOAD_DEV(vkCmdCopyImage);
    LOAD_DEV(vkQueueSubmit);
    LOAD_DEV(vkQueueWaitIdle);
    LOAD_DEV(vkResetCommandBuffer);
    #undef LOAD_DEV
}

static bool create_command_resources() {
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = g_session.queueFamilyIndex;

    if (pfn_vkCreateCommandPool(g_session.vkDevice, &poolInfo, nullptr, &g_session.cmdPool) != VK_SUCCESS) {
        LOG("Failed to create command pool");
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = g_session.cmdPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    if (pfn_vkAllocateCommandBuffers(g_session.vkDevice, &allocInfo, &g_session.cmdBuf) != VK_SUCCESS) {
        LOG("Failed to allocate command buffer");
        return false;
    }

    return true;
}

// ============================================================================
// Blit operation: copy from DXVK proxy texture to OpenXR swapchain image
// ============================================================================

static void blit_to_swapchain(SwapchainState &sc) {
    uint32_t idx = sc.acquiredIndex;
    if (idx >= sc.proxyTextures.size() || idx >= sc.swapchainImages.size())
        return;

    // Get VkImage from the DXVK proxy texture
    IDXGIVkInteropSurface *surface = nullptr;
    HRESULT hr = sc.proxyTextures[idx]->QueryInterface(IID_PPV_ARGS(&surface));
    if (FAILED(hr)) {
        LOG("Failed to get IDXGIVkInteropSurface from proxy texture");
        return;
    }

    VkImage srcImage;
    VkImageLayout srcLayout;
    VkImageCreateInfo srcInfo;
    surface->GetVulkanImageInfo(&srcImage, &srcLayout, &srcInfo);
    surface->Release();

    VkImage dstImage = sc.swapchainImages[idx];

    // Flush DXVK's pending commands so the proxy texture is written
    g_session.interopDevice->FlushRenderingCommands();
    g_session.interopDevice->LockSubmissionQueue();

    // Record blit command buffer
    pfn_vkResetCommandBuffer(g_session.cmdBuf, 0);

    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    pfn_vkBeginCommandBuffer(g_session.cmdBuf, &beginInfo);

    // Barrier: src image GENERAL → TRANSFER_SRC_OPTIMAL
    VkImageMemoryBarrier barriers[2] = {};

    barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].image = srcImage;
    barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    // Barrier: dst image COLOR_ATTACHMENT_OPTIMAL → TRANSFER_DST_OPTIMAL
    barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[1].srcAccessMask = 0;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].image = dstImage;
    barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    pfn_vkCmdPipelineBarrier(g_session.cmdBuf,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 2, barriers);

    // Copy image
    VkImageCopy region = {};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {sc.width, sc.height, 1};

    pfn_vkCmdCopyImage(g_session.cmdBuf,
        srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        dstImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &region);

    // Barrier: transition both back
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;

    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    pfn_vkCmdPipelineBarrier(g_session.cmdBuf,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        0, 0, nullptr, 0, nullptr, 2, barriers);

    pfn_vkEndCommandBuffer(g_session.cmdBuf);

    // Submit
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &g_session.cmdBuf;

    pfn_vkQueueSubmit(g_session.vkQueue, 1, &submitInfo, VK_NULL_HANDLE);
    VkResult vr = pfn_vkQueueWaitIdle(g_session.vkQueue);
    if (vr != VK_SUCCESS)
        LOG("vkQueueWaitIdle failed: %d", (int)vr);

    g_session.interopDevice->ReleaseSubmissionQueue();
}

// ============================================================================
// Intercepted OpenXR functions
// ============================================================================

static XrResult XRAPI_CALL Layer_xrEnumerateInstanceExtensionProperties(
    const char *layerName, uint32_t propertyCapacityInput,
    uint32_t *propertyCountOutput, XrExtensionProperties *properties)
{
    // When called with our layer name (pre-instance), return our provided extensions
    if (layerName && strcmp(layerName, LAYER_NAME) == 0) {
        *propertyCountOutput = 2;
        if (properties) {
            if (propertyCapacityInput < 2)
                return XR_ERROR_SIZE_INSUFFICIENT;
            properties[0] = {XR_TYPE_EXTENSION_PROPERTIES};
            strcpy(properties[0].extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
            properties[0].extensionVersion = 9;
            properties[1] = {XR_TYPE_EXTENSION_PROPERTIES};
            strcpy(properties[1].extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
            properties[1].extensionVersion = 9;
        }
        return XR_SUCCESS;
    }

    // For NULL layerName queries, forward to next if available
    if (!g_next.EnumerateInstanceExtensionProperties) {
        *propertyCountOutput = 0;
        return XR_SUCCESS;
    }

    // Get real extensions from runtime/next layer
    uint32_t count = 0;
    XrResult r = g_next.EnumerateInstanceExtensionProperties(layerName, 0, &count, nullptr);
    if (XR_FAILED(r)) return r;

    std::vector<XrExtensionProperties> real(count, {XR_TYPE_EXTENSION_PROPERTIES});
    r = g_next.EnumerateInstanceExtensionProperties(layerName, count, &count, real.data());
    if (XR_FAILED(r)) return r;

    // Add D3D extensions if not already present
    bool hasD3D11 = false, hasD3D12 = false;
    for (auto &ext : real) {
        if (strcmp(ext.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0)
            hasD3D11 = true;
        if (strcmp(ext.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0)
            hasD3D12 = true;
    }
    if (!hasD3D11) {
        XrExtensionProperties ext = {XR_TYPE_EXTENSION_PROPERTIES};
        strcpy(ext.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        ext.extensionVersion = 9;
        real.push_back(ext);
        count++;
    }
    if (!hasD3D12) {
        XrExtensionProperties ext = {XR_TYPE_EXTENSION_PROPERTIES};
        strcpy(ext.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
        ext.extensionVersion = 9;
        real.push_back(ext);
        count++;
    }

    *propertyCountOutput = count;
    if (properties) {
        if (propertyCapacityInput < count)
            return XR_ERROR_SIZE_INSUFFICIENT;
        memcpy(properties, real.data(), count * sizeof(XrExtensionProperties));
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrDestroyInstance(XrInstance instance) {
    g_instance = XR_NULL_HANDLE;
    return g_next.DestroyInstance(instance);
}

static XrResult XRAPI_CALL Layer_xrGetD3D11GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D11KHR *graphicsRequirements)
{
    PFN_xrGetVulkanGraphicsRequirementsKHR pfnVkReqs = nullptr;
    g_next.GetInstanceProcAddr(instance, "xrGetVulkanGraphicsRequirementsKHR",
                               (PFN_xrVoidFunction*)&pfnVkReqs);
    if (pfnVkReqs) {
        XrGraphicsRequirementsVulkanKHR vkReqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
        pfnVkReqs(instance, systemId, &vkReqs);
    }

    graphicsRequirements->type = XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR;
    graphicsRequirements->adapterLuid = {};
    graphicsRequirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrGetD3D12GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D12KHR *graphicsRequirements)
{
    PFN_xrGetVulkanGraphicsRequirementsKHR pfnVkReqs = nullptr;
    g_next.GetInstanceProcAddr(instance, "xrGetVulkanGraphicsRequirementsKHR",
                               (PFN_xrVoidFunction*)&pfnVkReqs);
    if (pfnVkReqs) {
        XrGraphicsRequirementsVulkanKHR vkReqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
        pfnVkReqs(instance, systemId, &vkReqs);
    }

    graphicsRequirements->type = XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR;
    graphicsRequirements->adapterLuid = {};
    graphicsRequirements->minFeatureLevel = D3D_FEATURE_LEVEL_12_0;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrCreateSession(
    XrInstance instance, const XrSessionCreateInfo *createInfo, XrSession *session)
{
    // Look for D3D11 or D3D12 graphics binding in the next chain
    const XrGraphicsBindingD3D11KHR *d3d11Binding = nullptr;
    const XrGraphicsBindingD3D12KHR *d3d12Binding = nullptr;

    auto *header = (const XrBaseInStructure*)createInfo->next;
    while (header) {
        if (header->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR)
            d3d11Binding = (const XrGraphicsBindingD3D11KHR*)header;
        else if (header->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR)
            d3d12Binding = (const XrGraphicsBindingD3D12KHR*)header;
        header = header->next;
    }

    if (!d3d11Binding && !d3d12Binding) {
        return g_next.CreateSession(instance, createInfo, session);
    }

    // ─── D3D12 path (vkd3d) ────────────────────────────────────────────────
    if (d3d12Binding) {
        LOG("Intercepting xrCreateSession with D3D12 binding");
        g_session.api = D3DApi::D3D12;

        g_session.d3d12Device = d3d12Binding->device;
        d3d12_device_addref(g_session.d3d12Device);
        g_session.d3d12Queue = d3d12Binding->queue;
        d3d12_queue_addref(g_session.d3d12Queue);

        // Get Vulkan handles from vkd3d
        g_session.vkDevice = d3d12_get_vk_device(g_session.d3d12Device);
        g_session.vkPhysDevice = d3d12_get_vk_physical_device(g_session.d3d12Device);
        g_session.vkInstance = d3d12_get_vk_instance(g_session.d3d12Device);

        g_session.queueFamilyIndex = d3d12_get_vk_queue_family_index(g_session.d3d12Queue);
        g_session.queueIndex = 0;

        // Load Vulkan functions (needed for QueueWaitIdle on release)
        load_vk_functions(g_session.vkInstance, g_session.vkDevice);

        DBG("vkd3d Vulkan: device=%p physDev=%p instance=%p queueFamily=%u",
            (void*)g_session.vkDevice, (void*)g_session.vkPhysDevice,
            (void*)g_session.vkInstance, g_session.queueFamilyIndex);
    }
    // ─── D3D11 path (DXVK) ─────────────────────────────────────────────────
    else {
        LOG("Intercepting xrCreateSession with D3D11 binding");
        g_session.api = D3DApi::D3D11;

        ID3D11Device *device = d3d11Binding->device;
        g_session.d3d11Device = device;
        device->AddRef();
        device->GetImmediateContext(&g_session.d3d11Context);

        HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&g_session.interopDevice));
        if (FAILED(hr)) {
            LOG("QueryInterface IDXGIVkInteropDevice failed (not DXVK?)");
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }

        hr = device->QueryInterface(IID_PPV_ARGS(&g_session.interopDevice1));
        if (FAILED(hr)) {
            LOG("QueryInterface IDXGIVkInteropDevice1 failed (DXVK too old?)");
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }

        g_session.interopDevice->GetVulkanHandles(
            &g_session.vkInstance, &g_session.vkPhysDevice, &g_session.vkDevice);
        g_session.interopDevice1->GetSubmissionQueue1(
            &g_session.vkQueue, &g_session.queueIndex, &g_session.queueFamilyIndex);

        load_vk_functions(g_session.vkInstance, g_session.vkDevice);
        if (!create_command_resources())
            return XR_ERROR_RUNTIME_FAILURE;

        DBG("DXVK Vulkan: device=%p queue=%p (family=%u idx=%u)",
            (void*)g_session.vkDevice, (void*)g_session.vkQueue,
            g_session.queueFamilyIndex, g_session.queueIndex);
    }

    // Call xrGetVulkanGraphicsDeviceKHR (required by runtime before session creation)
    PFN_xrGetVulkanGraphicsDeviceKHR pfnGetVkDev = nullptr;
    g_next.GetInstanceProcAddr(instance, "xrGetVulkanGraphicsDeviceKHR",
                               (PFN_xrVoidFunction*)&pfnGetVkDev);
    if (pfnGetVkDev) {
        VkPhysicalDevice xrPhysDev;
        pfnGetVkDev(instance, createInfo->systemId, g_session.vkInstance, &xrPhysDev);
    }

    // Call xrGetVulkanGraphicsRequirementsKHR (required before session creation)
    PFN_xrGetVulkanGraphicsRequirementsKHR pfnGetReqs = nullptr;
    g_next.GetInstanceProcAddr(instance, "xrGetVulkanGraphicsRequirementsKHR",
                               (PFN_xrVoidFunction*)&pfnGetReqs);
    if (pfnGetReqs) {
        XrGraphicsRequirementsVulkanKHR reqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
        pfnGetReqs(instance, createInfo->systemId, &reqs);
    }

    // Build Vulkan binding and create session
    XrGraphicsBindingVulkanKHR vkBinding = {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    vkBinding.instance = g_session.vkInstance;
    vkBinding.physicalDevice = g_session.vkPhysDevice;
    vkBinding.device = g_session.vkDevice;
    vkBinding.queueFamilyIndex = g_session.queueFamilyIndex;
    vkBinding.queueIndex = g_session.queueIndex;

    XrSessionCreateInfo modifiedCI = *createInfo;
    modifiedCI.next = &vkBinding;

    XrResult r = g_next.CreateSession(instance, &modifiedCI, session);
    if (XR_SUCCEEDED(r)) {
        g_session.handle = *session;
        LOG("Session created with Vulkan binding (translated from D3D%s)",
            g_session.api == D3DApi::D3D12 ? "12" : "11");
    }
    return r;
}

static XrResult XRAPI_CALL Layer_xrDestroySession(XrSession session) {
    // Clean up swapchain state
    for (auto &[handle, sc] : g_swapchains) {
        for (auto *tex : sc.proxyTextures)
            if (tex) tex->Release();
        for (auto *res : sc.d3d12Resources)
            if (res) d3d12_resource_decref(res);
    }
    g_swapchains.clear();

    // Clean up Vulkan resources (D3D11 blit path)
    if (g_session.cmdPool != VK_NULL_HANDLE) {
        pfn_vkDestroyCommandPool(g_session.vkDevice, g_session.cmdPool, nullptr);
        g_session.cmdPool = VK_NULL_HANDLE;
    }

    // Release D3D11/DXVK interfaces
    if (g_session.interopDevice1) { g_session.interopDevice1->Release(); g_session.interopDevice1 = nullptr; }
    if (g_session.interopDevice) { g_session.interopDevice->Release(); g_session.interopDevice = nullptr; }
    if (g_session.d3d11Context) { g_session.d3d11Context->Release(); g_session.d3d11Context = nullptr; }
    if (g_session.d3d11Device) { g_session.d3d11Device->Release(); g_session.d3d11Device = nullptr; }

    // Release D3D12/vkd3d interfaces
    if (g_session.d3d12Queue) { d3d12_queue_release(g_session.d3d12Queue); g_session.d3d12Queue = nullptr; }
    if (g_session.d3d12Device) { d3d12_device_release(g_session.d3d12Device); g_session.d3d12Device = nullptr; }

    g_session = {};
    return g_next.DestroySession(session);
}

static XrResult XRAPI_CALL Layer_xrEnumerateViewConfigurationViews(
    XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfigurationType,
    uint32_t viewCapacityInput, uint32_t *viewCountOutput,
    XrViewConfigurationView *views)
{
    // Forward to runtime
    PFN_xrEnumerateViewConfigurationViews pfn = nullptr;
    g_next.GetInstanceProcAddr(instance, "xrEnumerateViewConfigurationViews",
                               (PFN_xrVoidFunction*)&pfn);
    if (!pfn)
        return XR_ERROR_FUNCTION_UNSUPPORTED;

    XrResult r = pfn(instance, systemId, viewConfigurationType, viewCapacityInput,
                     viewCountOutput, views);
    if (XR_FAILED(r) || !views)
        return r;

    // Clamp MSAA to 1 — our wrapped swapchain images don't support multisampling
    for (uint32_t i = 0; i < *viewCountOutput; i++)
        views[i].maxSwapchainSampleCount = 1;

    return r;
}

static XrResult XRAPI_CALL Layer_xrEnumerateSwapchainFormats(
    XrSession session, uint32_t formatCapacityInput,
    uint32_t *formatCountOutput, int64_t *formats)
{
    // Bypass if no D3D session active
    if (g_session.api == D3DApi::None)
        return g_next.EnumerateSwapchainFormats(session, formatCapacityInput, formatCountOutput, formats);

    // Get Vulkan formats from runtime
    uint32_t count = 0;
    XrResult r = g_next.EnumerateSwapchainFormats(session, 0, &count, nullptr);
    if (XR_FAILED(r)) return r;

    std::vector<int64_t> vkFormats(count);
    r = g_next.EnumerateSwapchainFormats(session, count, &count, vkFormats.data());
    if (XR_FAILED(r)) return r;

    // Translate to DXGI formats
    std::vector<int64_t> dxgiFormats;
    for (auto vf : vkFormats) {
        int64_t df = vk_to_dxgi(vf);
        if (df >= 0)
            dxgiFormats.push_back(df);
    }

    if (dxgiFormats.empty()) {
        // Fallback: expose R8G8B8A8_UNORM_SRGB
        dxgiFormats.push_back(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    }

    *formatCountOutput = (uint32_t)dxgiFormats.size();
    if (formats) {
        if (formatCapacityInput < dxgiFormats.size())
            return XR_ERROR_SIZE_INSUFFICIENT;
        memcpy(formats, dxgiFormats.data(), dxgiFormats.size() * sizeof(int64_t));
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrCreateSwapchain(
    XrSession session, const XrSwapchainCreateInfo *createInfo, XrSwapchain *swapchain)
{
    // Bypass if no D3D session active
    if (g_session.api == D3DApi::None)
        return g_next.CreateSwapchain(session, createInfo, swapchain);

    // Translate DXGI format to VkFormat
    int64_t vkFormat = dxgi_to_vk(createInfo->format);
    if (vkFormat < 0) {
        LOG("Unknown DXGI format %ld, trying pass-through", (long)createInfo->format);
        vkFormat = createInfo->format;
    }

    XrSwapchainCreateInfo modifiedCI = *createInfo;
    modifiedCI.format = vkFormat;

    DBG("CreateSwapchain: %ux%u DXGI=%ld → VkFormat=%ld",
        createInfo->width, createInfo->height, (long)createInfo->format, (long)vkFormat);

    XrResult r = g_next.CreateSwapchain(session, &modifiedCI, swapchain);
    if (XR_FAILED(r)) return r;

    // Set up swapchain state
    SwapchainState sc;
    sc.handle = *swapchain;
    sc.width = createInfo->width;
    sc.height = createInfo->height;
    sc.vkFormat = vkFormat;

    // Enumerate real swapchain VkImages
    uint32_t imgCount = 0;
    g_next.EnumerateSwapchainImages(*swapchain, 0, &imgCount, nullptr);
    std::vector<XrSwapchainImageVulkanKHR> vkImages(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
    g_next.EnumerateSwapchainImages(*swapchain, imgCount, &imgCount,
                                     (XrSwapchainImageBaseHeader*)vkImages.data());

    sc.swapchainImages.resize(imgCount);
    for (uint32_t i = 0; i < imgCount; i++)
        sc.swapchainImages[i] = vkImages[i].image;

    if (g_session.api == D3DApi::D3D12) {
        // D3D12: wrap swapchain VkImages as ID3D12Resources (direct rendering, no blit)
        DXGI_FORMAT dxgiFmt = (DXGI_FORMAT)createInfo->format;
        sc.d3d12Resources.resize(imgCount);
        for (uint32_t i = 0; i < imgCount; i++) {
            HRESULT hr = d3d12_create_image_resource(
                g_session.d3d12Device, sc.swapchainImages[i],
                sc.width, sc.height, (unsigned int)dxgiFmt,
                &sc.d3d12Resources[i]);
            if (FAILED(hr)) {
                LOG("Failed to wrap VkImage %u as D3D12 resource: 0x%08x", i, (unsigned)hr);
                return XR_ERROR_RUNTIME_FAILURE;
            }
        }

        // Transition swapchain images from UNDEFINED to proper initial layout
        VkQueue queue = d3d12_acquire_vk_queue(g_session.d3d12Queue);
        if (queue) {
            VkCommandPool tmpPool = VK_NULL_HANDLE;
            VkCommandBuffer tmpCmd = VK_NULL_HANDLE;

            VkCommandPoolCreateInfo poolCI = {};
            poolCI.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            poolCI.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            poolCI.queueFamilyIndex = g_session.queueFamilyIndex;
            pfn_vkCreateCommandPool(g_session.vkDevice, &poolCI, nullptr, &tmpPool);

            VkCommandBufferAllocateInfo allocCI = {};
            allocCI.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocCI.commandPool = tmpPool;
            allocCI.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocCI.commandBufferCount = 1;
            pfn_vkAllocateCommandBuffers(g_session.vkDevice, &allocCI, &tmpCmd);

            VkCommandBufferBeginInfo beginCI = {};
            beginCI.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            beginCI.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            pfn_vkBeginCommandBuffer(tmpCmd, &beginCI);

            // Determine target layout based on format (depth vs color)
            bool isDepth = (vkFormat == VK_FORMAT_D32_SFLOAT ||
                            vkFormat == VK_FORMAT_D16_UNORM ||
                            vkFormat == VK_FORMAT_D24_UNORM_S8_UINT ||
                            vkFormat == VK_FORMAT_D32_SFLOAT_S8_UINT);
            VkImageLayout targetLayout = isDepth
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            VkImageAspectFlags aspect = isDepth
                ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
                : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT;

            std::vector<VkImageMemoryBarrier> initBarriers(imgCount);
            for (uint32_t i = 0; i < imgCount; i++) {
                initBarriers[i] = {};
                initBarriers[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                initBarriers[i].srcAccessMask = 0;
                initBarriers[i].dstAccessMask = isDepth
                    ? (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT)
                    : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                initBarriers[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                initBarriers[i].newLayout = targetLayout;
                initBarriers[i].image = sc.swapchainImages[i];
                initBarriers[i].subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            }

            pfn_vkCmdPipelineBarrier(tmpCmd,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                isDepth ? VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0, 0, nullptr, 0, nullptr,
                imgCount, initBarriers.data());

            pfn_vkEndCommandBuffer(tmpCmd);

            VkSubmitInfo submitCI = {};
            submitCI.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitCI.commandBufferCount = 1;
            submitCI.pCommandBuffers = &tmpCmd;
            pfn_vkQueueSubmit(queue, 1, &submitCI, VK_NULL_HANDLE);
            pfn_vkQueueWaitIdle(queue);

            pfn_vkDestroyCommandPool(g_session.vkDevice, tmpPool, nullptr);
            d3d12_release_vk_queue(g_session.d3d12Queue);
        }

        DBG("Swapchain %p: %u images wrapped as D3D12 resources", (void*)*swapchain, imgCount);
    } else {
        // D3D11: create proxy textures (app renders to these, layer blits to swapchain)
        DXGI_FORMAT dxgiFmt = (DXGI_FORMAT)createInfo->format;
        sc.proxyTextures.resize(imgCount);
        for (uint32_t i = 0; i < imgCount; i++) {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = sc.width;
            desc.Height = sc.height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = dxgiFmt;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

            HRESULT hr = g_session.d3d11Device->CreateTexture2D(&desc, nullptr, &sc.proxyTextures[i]);
            if (FAILED(hr)) {
                LOG("Failed to create proxy texture %u: 0x%08x", i, (unsigned)hr);
                return XR_ERROR_RUNTIME_FAILURE;
            }
        }
        DBG("Swapchain %p: %u images, proxy D3D11 textures created", (void*)*swapchain, imgCount);
    }
    g_swapchains[*swapchain] = std::move(sc);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrDestroySwapchain(XrSwapchain swapchain) {
    auto it = g_swapchains.find(swapchain);
    if (it != g_swapchains.end()) {
        for (auto *tex : it->second.proxyTextures)
            if (tex) tex->Release();
        for (auto *res : it->second.d3d12Resources)
            if (res) d3d12_resource_decref(res);
        g_swapchains.erase(it);
    }
    return g_next.DestroySwapchain(swapchain);
}

static XrResult XRAPI_CALL Layer_xrEnumerateSwapchainImages(
    XrSwapchain swapchain, uint32_t imageCapacityInput,
    uint32_t *imageCountOutput, XrSwapchainImageBaseHeader *images)
{
    auto it = g_swapchains.find(swapchain);
    if (it == g_swapchains.end()) {
        return g_next.EnumerateSwapchainImages(swapchain, imageCapacityInput, imageCountOutput, images);
    }

    auto &sc = it->second;
    uint32_t count = (uint32_t)sc.swapchainImages.size();
    *imageCountOutput = count;

    if (!images)
        return XR_SUCCESS;

    if (imageCapacityInput < count)
        return XR_ERROR_SIZE_INSUFFICIENT;

    if (g_session.api == D3DApi::D3D12) {
        auto *d3d12Images = (XrSwapchainImageD3D12KHR*)images;
        for (uint32_t i = 0; i < count; i++) {
            d3d12Images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
            d3d12Images[i].next = nullptr;
            d3d12Images[i].texture = sc.d3d12Resources[i];
        }
    } else {
        auto *d3d11Images = (XrSwapchainImageD3D11KHR*)images;
        for (uint32_t i = 0; i < count; i++) {
            d3d11Images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
            d3d11Images[i].next = nullptr;
            d3d11Images[i].texture = sc.proxyTextures[i];
        }
    }

    return XR_SUCCESS;
}

static XrResult XRAPI_CALL Layer_xrAcquireSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageAcquireInfo *acquireInfo, uint32_t *index)
{
    XrResult r = g_next.AcquireSwapchainImage(swapchain, acquireInfo, index);
    if (XR_SUCCEEDED(r)) {
        auto it = g_swapchains.find(swapchain);
        if (it != g_swapchains.end())
            it->second.acquiredIndex = *index;
    }
    return r;
}

static XrResult XRAPI_CALL Layer_xrReleaseSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageReleaseInfo *releaseInfo)
{
    auto it = g_swapchains.find(swapchain);
    if (it != g_swapchains.end()) {
        if (g_session.api == D3DApi::D3D12) {
            // D3D12: app rendered directly to the swapchain image.
            // Flush vkd3d's pending submissions and wait for completion.
            VkQueue queue = d3d12_acquire_vk_queue(g_session.d3d12Queue);
            if (queue) {
                pfn_vkQueueWaitIdle(queue);
                d3d12_release_vk_queue(g_session.d3d12Queue);
            }
        } else {
            // D3D11: blit from proxy texture to swapchain image
            blit_to_swapchain(it->second);
        }
    }
    return g_next.ReleaseSwapchainImage(swapchain, releaseInfo);
}

// ============================================================================
// Layer plumbing (negotiation, GetInstanceProcAddr, CreateApiLayerInstance)
// ============================================================================

// Interceptor lookup table
struct InterceptorEntry {
    const char *name;
    PFN_xrVoidFunction func;
};

static const InterceptorEntry g_interceptors[] = {
    {"xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction)Layer_xrEnumerateInstanceExtensionProperties},
    {"xrDestroyInstance", (PFN_xrVoidFunction)Layer_xrDestroyInstance},
    {"xrEnumerateViewConfigurationViews", (PFN_xrVoidFunction)Layer_xrEnumerateViewConfigurationViews},
    {"xrCreateSession", (PFN_xrVoidFunction)Layer_xrCreateSession},
    {"xrDestroySession", (PFN_xrVoidFunction)Layer_xrDestroySession},
    {"xrEnumerateSwapchainFormats", (PFN_xrVoidFunction)Layer_xrEnumerateSwapchainFormats},
    {"xrCreateSwapchain", (PFN_xrVoidFunction)Layer_xrCreateSwapchain},
    {"xrDestroySwapchain", (PFN_xrVoidFunction)Layer_xrDestroySwapchain},
    {"xrEnumerateSwapchainImages", (PFN_xrVoidFunction)Layer_xrEnumerateSwapchainImages},
    {"xrAcquireSwapchainImage", (PFN_xrVoidFunction)Layer_xrAcquireSwapchainImage},
    {"xrReleaseSwapchainImage", (PFN_xrVoidFunction)Layer_xrReleaseSwapchainImage},
    {"xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction)Layer_xrGetD3D11GraphicsRequirementsKHR},
    {"xrGetD3D12GraphicsRequirementsKHR", (PFN_xrVoidFunction)Layer_xrGetD3D12GraphicsRequirementsKHR},
    {nullptr, nullptr},
};

static XrResult XRAPI_CALL Layer_xrGetInstanceProcAddr(
    XrInstance instance, const char *name, PFN_xrVoidFunction *function)
{
    for (const auto *entry = g_interceptors; entry->name; entry++) {
        if (strcmp(entry->name, name) == 0) {
            *function = entry->func;
            return XR_SUCCESS;
        }
    }
    return g_next.GetInstanceProcAddr(instance, name, function);
}

static XrResult XRAPI_CALL Layer_xrCreateApiLayerInstance(
    const XrInstanceCreateInfo *info, const XrApiLayerCreateInfo *apiLayerInfo, XrInstance *instance)
{
    if (!apiLayerInfo || !apiLayerInfo->nextInfo ||
        strcmp(LAYER_NAME, apiLayerInfo->nextInfo->layerName) != 0)
        return XR_ERROR_INITIALIZATION_FAILED;

    PFN_xrGetInstanceProcAddr nextGetProc = apiLayerInfo->nextInfo->nextGetInstanceProcAddr;
    PFN_xrCreateApiLayerInstance nextCreate = apiLayerInfo->nextInfo->nextCreateApiLayerInstance;

    // Replace XR_KHR_D3D11_enable / XR_KHR_D3D12_enable with XR_KHR_vulkan_enable
    std::vector<const char*> extensions;
    bool addedVulkan = false;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++) {
        if (strcmp(info->enabledExtensionNames[i], XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0 ||
            strcmp(info->enabledExtensionNames[i], XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0) {
            if (!addedVulkan) {
                extensions.push_back(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
                addedVulkan = true;
            }
            LOG("Replaced %s → XR_KHR_vulkan_enable", info->enabledExtensionNames[i]);
        } else {
            extensions.push_back(info->enabledExtensionNames[i]);
        }
    }

    // Ensure vulkan_enable is in the list
    if (!addedVulkan) {
        for (auto *e : extensions) {
            if (strcmp(e, XR_KHR_VULKAN_ENABLE_EXTENSION_NAME) == 0)
                addedVulkan = true;
        }
        if (!addedVulkan)
            extensions.push_back(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
    }

    XrInstanceCreateInfo modifiedInfo = *info;
    modifiedInfo.enabledExtensionNames = extensions.data();
    modifiedInfo.enabledExtensionCount = (uint32_t)extensions.size();

    // Advance the layer chain
    XrApiLayerCreateInfo nextLayerInfo = *apiLayerInfo;
    nextLayerInfo.nextInfo = apiLayerInfo->nextInfo->next;

    XrResult r = nextCreate(&modifiedInfo, &nextLayerInfo, instance);
    if (XR_FAILED(r)) return r;

    g_instance = *instance;

    // Populate next dispatch
    g_next.GetInstanceProcAddr = nextGetProc;
    #define LOAD_NEXT(member, name) nextGetProc(*instance, name, (PFN_xrVoidFunction*)&g_next.member)
    LOAD_NEXT(DestroyInstance, "xrDestroyInstance");
    LOAD_NEXT(CreateSession, "xrCreateSession");
    LOAD_NEXT(DestroySession, "xrDestroySession");
    LOAD_NEXT(EnumerateSwapchainFormats, "xrEnumerateSwapchainFormats");
    LOAD_NEXT(CreateSwapchain, "xrCreateSwapchain");
    LOAD_NEXT(DestroySwapchain, "xrDestroySwapchain");
    LOAD_NEXT(EnumerateSwapchainImages, "xrEnumerateSwapchainImages");
    LOAD_NEXT(AcquireSwapchainImage, "xrAcquireSwapchainImage");
    LOAD_NEXT(ReleaseSwapchainImage, "xrReleaseSwapchainImage");
    LOAD_NEXT(EnumerateInstanceExtensionProperties, "xrEnumerateInstanceExtensionProperties");
    #undef LOAD_NEXT

    LOG("Layer initialized, instance=%p", (void*)*instance);
    return XR_SUCCESS;
}

// ============================================================================
// Exported entry point
// ============================================================================

extern "C" LAYER_EXPORT XRAPI_ATTR XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo *loaderInfo, const char *layerName,
    XrNegotiateApiLayerRequest *apiLayerRequest)
{
    if (!loaderInfo || !apiLayerRequest)
        return XR_ERROR_INITIALIZATION_FAILED;

    if (loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo))
        return XR_ERROR_INITIALIZATION_FAILED;

    if (apiLayerRequest->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
        apiLayerRequest->structSize != sizeof(XrNegotiateApiLayerRequest))
        return XR_ERROR_INITIALIZATION_FAILED;

    apiLayerRequest->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    apiLayerRequest->layerApiVersion = XR_MAKE_VERSION(1, 0, 0);
    apiLayerRequest->getInstanceProcAddr =
        reinterpret_cast<PFN_xrGetInstanceProcAddr>(Layer_xrGetInstanceProcAddr);
    apiLayerRequest->createApiLayerInstance =
        reinterpret_cast<PFN_xrCreateApiLayerInstance>(Layer_xrCreateApiLayerInstance);

    const char *env = getenv("DXVK_XR_LAYER_DEBUG");
    g_debug = env && (strcmp(env, "1") == 0 || strcmp(env, "true") == 0);

    LOG("Layer negotiated");
    return XR_SUCCESS;
}
