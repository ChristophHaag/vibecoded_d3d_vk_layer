// D3D12 interop via vkd3d — compiled separately to avoid header conflicts with DXVK.
// vkd3d and DXVK both provide Windows type definitions that cannot coexist.

#include <cstdio>
#include <cstring>
#include <cstdlib>

#include <vkd3d.h>
#include <vkd3d/vkd3d_d3d12.h>
#include <vulkan/vulkan.h>

#include "d3d12_interop.h"

VkDevice d3d12_get_vk_device(ID3D12Device *device) {
    return vkd3d_get_vk_device(device);
}

VkPhysicalDevice d3d12_get_vk_physical_device(ID3D12Device *device) {
    return vkd3d_get_vk_physical_device(device);
}

VkInstance d3d12_get_vk_instance(ID3D12Device *device) {
    struct vkd3d_instance *inst = vkd3d_instance_from_device(device);
    return vkd3d_instance_get_vk_instance(inst);
}

uint32_t d3d12_get_vk_queue_family_index(ID3D12CommandQueue *queue) {
    return vkd3d_get_vk_queue_family_index(queue);
}

VkQueue d3d12_acquire_vk_queue(ID3D12CommandQueue *queue) {
    return vkd3d_acquire_vk_queue(queue);
}

void d3d12_release_vk_queue(ID3D12CommandQueue *queue) {
    vkd3d_release_vk_queue(queue);
}

long d3d12_create_image_resource(
    ID3D12Device *device,
    VkImage vkImage,
    uint32_t width, uint32_t height,
    uint32_t format,
    ID3D12Resource **resource)
{
    struct vkd3d_image_resource_create_info info = {};
    info.type = VKD3D_STRUCTURE_TYPE_IMAGE_RESOURCE_CREATE_INFO;
    info.vk_image = vkImage;
    info.desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    info.desc.Width = width;
    info.desc.Height = height;
    info.desc.DepthOrArraySize = 1;
    info.desc.MipLevels = 1;
    info.desc.Format = (DXGI_FORMAT)format;
    info.desc.SampleDesc.Count = 1;
    info.desc.SampleDesc.Quality = 0;
    info.desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    info.flags = VKD3D_RESOURCE_INITIAL_STATE_TRANSITION;
    info.present_state = D3D12_RESOURCE_STATE_RENDER_TARGET;

    return vkd3d_create_image_resource(device, &info, resource);
}

void d3d12_resource_decref(ID3D12Resource *resource) {
    vkd3d_resource_decref(resource);
}

void d3d12_device_addref(ID3D12Device *device) {
    device->AddRef();
}

void d3d12_device_release(ID3D12Device *device) {
    device->Release();
}

void d3d12_queue_addref(ID3D12CommandQueue *queue) {
    queue->AddRef();
}

void d3d12_queue_release(ID3D12CommandQueue *queue) {
    queue->Release();
}
