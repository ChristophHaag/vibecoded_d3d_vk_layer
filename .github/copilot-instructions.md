# Copilot Instructions

## Project Overview
D3D11 + OpenXR experiment on Linux using DXVK native. The app renders with D3D11
and submits frames to OpenXR via two layers:
1. Vulkan implicit layer (injects extensions into DXVK's device)
2. OpenXR API layer (translates D3D11 binding to Vulkan, blits rendered content)

## Build
```sh
cmake -B build -G Ninja
ninja -C build
```

## Key Concepts
- DXVK provides interop interfaces (IDXGIVkInteropDevice, etc.) in `layer/dxvk_interop.h`
- DXVK doesn't enable OpenXR-required Vulkan extensions → we inject them via VK_LAYER_DXVK_xr_extensions
- The OpenXR API layer translates XR_KHR_D3D11_enable → XR_KHR_vulkan_enable
- Image transfer: blit from DXVK's render target VkImage to OpenXR swapchain VkImage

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
- Must set DXVK_WSI_DRIVER=SDL3
