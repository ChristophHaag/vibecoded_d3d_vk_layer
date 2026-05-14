// VK_LAYER_DXVK_xr_extensions — Vulkan implicit layer that injects
// OpenXR-required extensions into DXVK's VkInstance/VkDevice creation.
//
// This allows DXVK's Vulkan device to be used with OpenXR runtimes that
// need external memory/semaphore/fence extensions for swapchain sharing.

#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ── Layer name ───────────────────────────────────────────────────────────────
static constexpr const char *LAYER_NAME = "VK_LAYER_DXVK_xr_extensions";

// ── Extensions to inject ─────────────────────────────────────────────────────
static const char *g_instance_extensions[] = {
    VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME,
    VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
};

static const char *g_device_extensions[] = {
    VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
    VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
    VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
    VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
    VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME,
    VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME,
};

// ── Per-instance dispatch ────────────────────────────────────────────────────
struct InstanceDispatch {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
    PFN_vkCreateDevice CreateDevice;
};

static std::mutex g_lock;
static std::unordered_map<void *, InstanceDispatch> g_instance_map;

// ── Per-device dispatch ──────────────────────────────────────────────────────
struct DeviceDispatch {
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkDestroyDevice DestroyDevice;
};

static std::unordered_map<void *, DeviceDispatch> g_device_map;

// Helper: get dispatch key from dispatchable object
static inline void *get_dispatch_key(const void *obj) {
    return *(void **)obj;
}

// ── vkCreateInstance ─────────────────────────────────────────────────────────
static VkResult VKAPI_CALL layer_vkCreateInstance(
    const VkInstanceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance)
{
    // Find the layer link info in the chain
    auto *chain_info = (VkLayerInstanceCreateInfo *)pCreateInfo->pNext;
    while (chain_info &&
           !(chain_info->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
             chain_info->function == VK_LAYER_LINK_INFO)) {
        chain_info = (VkLayerInstanceCreateInfo *)chain_info->pNext;
    }
    if (!chain_info)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr next_gipa = chain_info->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain_info->u.pLayerInfo = chain_info->u.pLayerInfo->pNext;

    auto next_create = (PFN_vkCreateInstance)next_gipa(VK_NULL_HANDLE, "vkCreateInstance");

    // Add our instance extensions (dedup against what's already requested)
    std::unordered_set<std::string> existing;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++)
        existing.insert(pCreateInfo->ppEnabledExtensionNames[i]);

    std::vector<const char *> all_exts(
        pCreateInfo->ppEnabledExtensionNames,
        pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount);

    for (auto ext : g_instance_extensions) {
        if (existing.find(ext) == existing.end())
            all_exts.push_back(ext);
    }

    VkInstanceCreateInfo modified = *pCreateInfo;
    modified.enabledExtensionCount = (uint32_t)all_exts.size();
    modified.ppEnabledExtensionNames = all_exts.data();

    VkResult result = next_create(&modified, pAllocator, pInstance);
    if (result != VK_SUCCESS)
        return result;

    // Store dispatch table
    InstanceDispatch disp = {};
    disp.GetInstanceProcAddr = next_gipa;
    disp.DestroyInstance = (PFN_vkDestroyInstance)next_gipa(*pInstance, "vkDestroyInstance");
    disp.EnumerateDeviceExtensionProperties = (PFN_vkEnumerateDeviceExtensionProperties)
        next_gipa(*pInstance, "vkEnumerateDeviceExtensionProperties");
    disp.CreateDevice = (PFN_vkCreateDevice)next_gipa(*pInstance, "vkCreateDevice");

    std::lock_guard lock(g_lock);
    g_instance_map[get_dispatch_key(*pInstance)] = disp;

    return VK_SUCCESS;
}

// ── vkDestroyInstance ────────────────────────────────────────────────────────
static void VKAPI_CALL layer_vkDestroyInstance(
    VkInstance instance, const VkAllocationCallbacks *pAllocator)
{
    void *key = get_dispatch_key(instance);
    InstanceDispatch disp;
    {
        std::lock_guard lock(g_lock);
        auto it = g_instance_map.find(key);
        if (it == g_instance_map.end()) return;
        disp = it->second;
        g_instance_map.erase(it);
    }
    disp.DestroyInstance(instance, pAllocator);
}

// ── vkCreateDevice ───────────────────────────────────────────────────────────
static VkResult VKAPI_CALL layer_vkCreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkDevice *pDevice)
{
    // Find layer link for device
    auto *chain_info = (VkLayerDeviceCreateInfo *)pCreateInfo->pNext;
    while (chain_info &&
           !(chain_info->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
             chain_info->function == VK_LAYER_LINK_INFO)) {
        chain_info = (VkLayerDeviceCreateInfo *)chain_info->pNext;
    }
    if (!chain_info)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr next_gipa = chain_info->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_gdpa = chain_info->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain_info->u.pLayerInfo = chain_info->u.pLayerInfo->pNext;

    auto next_create = (PFN_vkCreateDevice)next_gipa(VK_NULL_HANDLE, "vkCreateDevice");

    // Check which device extensions are actually supported
    void *inst_key = get_dispatch_key(physicalDevice);
    InstanceDispatch inst_disp;
    {
        std::lock_guard lock(g_lock);
        inst_disp = g_instance_map[inst_key];
    }

    uint32_t prop_count = 0;
    inst_disp.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &prop_count, nullptr);
    std::vector<VkExtensionProperties> props(prop_count);
    inst_disp.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &prop_count, props.data());

    std::unordered_set<std::string> supported;
    for (auto &p : props)
        supported.insert(p.extensionName);

    // Add extensions (dedup, only if supported)
    std::unordered_set<std::string> existing;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++)
        existing.insert(pCreateInfo->ppEnabledExtensionNames[i]);

    std::vector<const char *> all_exts(
        pCreateInfo->ppEnabledExtensionNames,
        pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount);

    for (auto ext : g_device_extensions) {
        if (existing.find(ext) == existing.end() && supported.find(ext) != supported.end())
            all_exts.push_back(ext);
    }

    VkDeviceCreateInfo modified = *pCreateInfo;
    modified.enabledExtensionCount = (uint32_t)all_exts.size();
    modified.ppEnabledExtensionNames = all_exts.data();

    VkResult result = next_create(physicalDevice, &modified, pAllocator, pDevice);
    if (result != VK_SUCCESS)
        return result;

    DeviceDispatch disp = {};
    disp.GetDeviceProcAddr = next_gdpa;
    disp.DestroyDevice = (PFN_vkDestroyDevice)next_gdpa(*pDevice, "vkDestroyDevice");

    std::lock_guard lock(g_lock);
    g_device_map[get_dispatch_key(*pDevice)] = disp;

    return VK_SUCCESS;
}

// ── vkDestroyDevice ──────────────────────────────────────────────────────────
static void VKAPI_CALL layer_vkDestroyDevice(
    VkDevice device, const VkAllocationCallbacks *pAllocator)
{
    void *key = get_dispatch_key(device);
    DeviceDispatch disp;
    {
        std::lock_guard lock(g_lock);
        auto it = g_device_map.find(key);
        if (it == g_device_map.end()) return;
        disp = it->second;
        g_device_map.erase(it);
    }
    disp.DestroyDevice(device, pAllocator);
}

// Forward declaration
static PFN_vkVoidFunction VKAPI_CALL layer_vkGetDeviceProcAddr(VkDevice device, const char *pName);

// ── vkGetInstanceProcAddr / vkGetDeviceProcAddr ──────────────────────────────
static PFN_vkVoidFunction VKAPI_CALL layer_vkGetInstanceProcAddr(
    VkInstance instance, const char *pName)
{
    if (!strcmp(pName, "vkCreateInstance")) return (PFN_vkVoidFunction)layer_vkCreateInstance;
    if (!strcmp(pName, "vkDestroyInstance")) return (PFN_vkVoidFunction)layer_vkDestroyInstance;
    if (!strcmp(pName, "vkCreateDevice")) return (PFN_vkVoidFunction)layer_vkCreateDevice;
    if (!strcmp(pName, "vkDestroyDevice")) return (PFN_vkVoidFunction)layer_vkDestroyDevice;
    if (!strcmp(pName, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)layer_vkGetInstanceProcAddr;
    if (!strcmp(pName, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)layer_vkGetDeviceProcAddr;

    if (instance == VK_NULL_HANDLE)
        return nullptr;

    void *key = get_dispatch_key(instance);
    std::lock_guard lock(g_lock);
    auto it = g_instance_map.find(key);
    if (it == g_instance_map.end())
        return nullptr;
    return it->second.GetInstanceProcAddr(instance, pName);
}

static PFN_vkVoidFunction VKAPI_CALL layer_vkGetDeviceProcAddr(
    VkDevice device, const char *pName)
{
    if (!strcmp(pName, "vkDestroyDevice")) return (PFN_vkVoidFunction)layer_vkDestroyDevice;
    if (!strcmp(pName, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)layer_vkGetDeviceProcAddr;

    void *key = get_dispatch_key(device);
    std::lock_guard lock(g_lock);
    auto it = g_device_map.find(key);
    if (it == g_device_map.end())
        return nullptr;
    return it->second.GetDeviceProcAddr(device, pName);
}

// ── Layer enumerate functions (required for implicit layer) ──────────────────
static VkResult VKAPI_CALL layer_vkEnumerateInstanceLayerProperties(
    uint32_t *pPropertyCount, VkLayerProperties *pProperties)
{
    if (!pProperties) { *pPropertyCount = 1; return VK_SUCCESS; }
    if (*pPropertyCount < 1) return VK_INCOMPLETE;
    *pPropertyCount = 1;
    memset(pProperties, 0, sizeof(*pProperties));
    strncpy(pProperties->layerName, LAYER_NAME, VK_MAX_EXTENSION_NAME_SIZE - 1);
    strncpy(pProperties->description, "Injects OpenXR-required extensions into DXVK", VK_MAX_DESCRIPTION_SIZE - 1);
    pProperties->specVersion = VK_MAKE_VERSION(1, 3, 0);
    pProperties->implementationVersion = 1;
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL layer_vkEnumerateInstanceExtensionProperties(
    const char *pLayerName, uint32_t *pPropertyCount, VkExtensionProperties *pProperties)
{
    if (pLayerName && !strcmp(pLayerName, LAYER_NAME)) {
        *pPropertyCount = 0;
        return VK_SUCCESS;
    }
    return VK_ERROR_LAYER_NOT_PRESENT;
}

// ── Exported entry points ────────────────────────────────────────────────────
extern "C" {

__attribute__((visibility("default")))
PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *pName) {
    if (!strcmp(pName, "vkEnumerateInstanceLayerProperties"))
        return (PFN_vkVoidFunction)layer_vkEnumerateInstanceLayerProperties;
    if (!strcmp(pName, "vkEnumerateInstanceExtensionProperties"))
        return (PFN_vkVoidFunction)layer_vkEnumerateInstanceExtensionProperties;
    return layer_vkGetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *pName) {
    return layer_vkGetDeviceProcAddr(device, pName);
}

} // extern "C"
