// D3D12 interop API — thin wrappers around vkd3d functions.
// Separate header to avoid vkd3d/DXVK header conflicts.
#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>

// Forward declarations — these types are defined by either DXVK or vkd3d headers
// depending on which TU includes this. We use opaque pointers.
struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Resource;

VkDevice d3d12_get_vk_device(ID3D12Device *device);
VkPhysicalDevice d3d12_get_vk_physical_device(ID3D12Device *device);
VkInstance d3d12_get_vk_instance(ID3D12Device *device);
uint32_t d3d12_get_vk_queue_family_index(ID3D12CommandQueue *queue);
VkQueue d3d12_acquire_vk_queue(ID3D12CommandQueue *queue);
void d3d12_release_vk_queue(ID3D12CommandQueue *queue);

// AddRef/Release wrappers (cannot call COM methods on vkd3d objects through
// DXVK headers — different calling convention: vkd3d uses ms_abi, DXVK uses sysv)
void d3d12_device_addref(ID3D12Device *device);
void d3d12_device_release(ID3D12Device *device);
void d3d12_queue_addref(ID3D12CommandQueue *queue);
void d3d12_queue_release(ID3D12CommandQueue *queue);

// format is passed as uint32_t to avoid DXGI_FORMAT typedef conflicts
long d3d12_create_image_resource(
    ID3D12Device *device,
    VkImage vkImage,
    uint32_t width, uint32_t height,
    uint32_t format,
    ID3D12Resource **resource);

void d3d12_resource_decref(ID3D12Resource *resource);
