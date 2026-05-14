// DXVK Vulkan interop interfaces
// Extracted from dxvk/src/dxgi/dxgi_interfaces.h (DXVK 2.7.x)
// These are private DXVK COM interfaces for accessing underlying Vulkan resources.

#pragma once

#include <windows.h>
#include <unknwn.h>
#include <d3d11_1.h>
#include <d3d11_3.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus

struct IDXGIVkInteropDevice;

// Provides access to the backing VkImage of a DXGI surface (D3D11 texture)
MIDL_INTERFACE("5546cf8c-77e7-4341-b05d-8d4d5000e77d")
IDXGIVkInteropSurface : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetDevice(IDXGIVkInteropDevice **ppDevice) = 0;

    // Get the VkImage handle, current layout, and optionally image create info
    virtual HRESULT STDMETHODCALLTYPE GetVulkanImageInfo(
        VkImage *pHandle,
        VkImageLayout *pLayout,
        VkImageCreateInfo *pInfo) = 0;
};

// Provides access to VkInstance/VkDevice and queue operations
MIDL_INTERFACE("e2ef5fa5-dc21-4af7-90c4-f67ef6a09323")
IDXGIVkInteropDevice : public IUnknown {
    virtual void STDMETHODCALLTYPE GetVulkanHandles(
        VkInstance *pInstance,
        VkPhysicalDevice *pPhysDev,
        VkDevice *pDevice) = 0;

    virtual void STDMETHODCALLTYPE GetSubmissionQueue(
        VkQueue *pQueue,
        uint32_t *pQueueFamilyIndex) = 0;

    virtual void STDMETHODCALLTYPE TransitionSurfaceLayout(
        IDXGIVkInteropSurface *pSurface,
        const VkImageSubresourceRange *pSubresources,
        VkImageLayout OldLayout,
        VkImageLayout NewLayout) = 0;

    virtual void STDMETHODCALLTYPE FlushRenderingCommands() = 0;
    virtual void STDMETHODCALLTYPE LockSubmissionQueue() = 0;
    virtual void STDMETHODCALLTYPE ReleaseSubmissionQueue() = 0;
};

// Extended interop: adds queue index and ability to wrap external VkImages
MIDL_INTERFACE("e2ef5fa5-dc21-4af7-90c4-f67ef6a09324")
IDXGIVkInteropDevice1 : public IDXGIVkInteropDevice {
    virtual void STDMETHODCALLTYPE GetSubmissionQueue1(
        VkQueue *pQueue,
        uint32_t *pQueueIndex,
        uint32_t *pQueueFamilyIndex) = 0;

    virtual HRESULT STDMETHODCALLTYPE CreateTexture2DFromVkImage(
        const D3D11_TEXTURE2D_DESC1 *pDesc,
        VkImage vkImage,
        ID3D11Texture2D **ppTexture2D) = 0;
};

// Access VkInstance from DXGI factory
MIDL_INTERFACE("4c5e1b0d-b0c8-4131-bfd8-9b2476f7f408")
IDXGIVkInteropFactory : public IUnknown {
    virtual void STDMETHODCALLTYPE GetVulkanInstance(
        VkInstance *pInstance,
        PFN_vkGetInstanceProcAddr *ppfnVkGetInstanceProcAddr) = 0;
};

__CRT_UUID_DECL(IDXGIVkInteropSurface, 0x5546cf8c, 0x77e7, 0x4341, 0xb0, 0x5d, 0x8d, 0x4d, 0x50, 0x00, 0xe7, 0x7d);
__CRT_UUID_DECL(IDXGIVkInteropDevice, 0xe2ef5fa5, 0xdc21, 0x4af7, 0x90, 0xc4, 0xf6, 0x7e, 0xf6, 0xa0, 0x93, 0x23);
__CRT_UUID_DECL(IDXGIVkInteropDevice1, 0xe2ef5fa5, 0xdc21, 0x4af7, 0x90, 0xc4, 0xf6, 0x7e, 0xf6, 0xa0, 0x93, 0x24);
__CRT_UUID_DECL(IDXGIVkInteropFactory, 0x4c5e1b0d, 0xb0c8, 0x4131, 0xbf, 0xd8, 0x9b, 0x24, 0x76, 0xf7, 0xf4, 0x08);

#endif // __cplusplus
