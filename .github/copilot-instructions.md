# Copilot Instructions

## Project Overview
D3D OpenXR experiment on Linux. The app renders with D3D11 (via DXVK native) or
D3D12 (via vkd3d) and submits frames to OpenXR via two layers:
1. Vulkan implicit layer (injects extensions into DXVK/vkd3d's device)
2. OpenXR API layer (translates D3D binding to Vulkan)

## Build
```sh
cmake -B build -G Ninja
ninja -C build
```

## Key Concepts
- DXVK provides interop interfaces (IDXGIVkInteropDevice, etc.) in `layer/dxvk_interop.h`
- vkd3d provides interop via `vkd3d_get_vk_device()` etc., wrapped in `layer/d3d12_interop.h`
- Neither DXVK nor vkd3d enables OpenXR-required Vulkan extensions → VK_LAYER_DXVK_xr_extensions injects them
- The OpenXR API layer translates XR_KHR_D3D11_enable / XR_KHR_D3D12_enable → XR_KHR_vulkan_enable
- D3D11: blit from DXVK proxy texture VkImage to OpenXR swapchain VkImage
- D3D12: swapchain VkImages wrapped as ID3D12Resource (no blit, direct rendering)

## ABI Pitfall
- vkd3d uses `__attribute__((ms_abi))` for COM methods; DXVK uses System V ABI
- COM calls on vkd3d objects MUST go through wrappers in `d3d12_interop.cpp`
- The two header sets (dxvk vs vkd3d) CANNOT coexist in one translation unit

## Style
- C++17, procedural, compact but readable
- No complex class hierarchies
- Oriented at ~/openxr-simple-example style
- Use system packages (pkg-config, find_package)
- Ninja for builds

## Environment
- Linux (Arch), GCC/Clang, AMD GPU (RADV)
- Monado OpenXR runtime
- DXVK native 2.7.1, SDL3 for WSI
- vkd3d 1.19 for D3D12
- Must set DXVK_WSI_DRIVER=SDL3 for D3D11 apps
