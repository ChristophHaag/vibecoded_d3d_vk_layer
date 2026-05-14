# Copilot Instructions

## Project Overview
D3D OpenXR experiment on Linux. Apps render with D3D11 (via DXVK native) or
D3D12 (via vkd3d) and submit frames to OpenXR via two translation layers.
No application modifications required — the layers handle everything transparently.

## Architecture

```
┌──────────────────────────────────────────────────────────┐
│  D3D App (XR_KHR_D3D11_enable or XR_KHR_D3D12_enable)   │
├──────────────────────────────────────────────────────────┤
│  OpenXR API Layer (XR_APILAYER_DXVK_d3d_interop)         │
│  layer/layer.cpp — intercepts OpenXR calls               │
│  layer/d3d12_interop.cpp — vkd3d bridge (isolated TU)    │
├──────────────────────────────────────────────────────────┤
│  Vulkan Implicit Layer (VK_LAYER_DXVK_xr_extensions)     │
│  vklayer/vk_layer.cpp — injects Vulkan extensions        │
├──────────────────────────────────────────────────────────┤
│  DXVK / vkd3d → Vulkan → OpenXR Runtime (Monado)        │
└──────────────────────────────────────────────────────────┘
```

## Build
```sh
cmake -B build -G Ninja
ninja -C build
```

## Run
```sh
./run-d3d11-xr.sh    # D3D11 example (or pass your own app)
./run-d3d12-xr.sh    # D3D12 example
```

## Key Technical Details

### D3D11 Path (DXVK)
- Uses IDXGIVkInteropDevice / IDXGIVkInteropDevice1 from `dxvk_interop.h`
- Gets Vulkan handles (VkInstance, VkPhysicalDevice, VkDevice) from DXVK
- Creates proxy D3D11 textures → app renders to these
- On xrReleaseSwapchainImage: blit (vkCmdCopyImage) from proxy to real swapchain
- Requires DXVK_WSI_DRIVER=SDL3

### D3D12 Path (vkd3d)
- Uses vkd3d interop API (vkd3d_get_vk_device, vkd3d_create_image_resource, etc.)
- Wraps swapchain VkImages directly as ID3D12Resource — no blit needed
- App renders directly to OpenXR swapchain images
- On xrReleaseSwapchainImage: acquire vkd3d queue + vkQueueWaitIdle

### Critical ABI Issue (vkd3d vs DXVK)
- vkd3d defines `STDMETHODCALLTYPE` as `__attribute__((ms_abi))` — COM methods use MS ABI
- DXVK defines `STDMETHODCALLTYPE` as empty — COM methods use System V ABI
- **NEVER** call COM methods on vkd3d objects from code compiled with DXVK headers
- All cross-ABI calls go through wrappers in `d3d12_interop.cpp`
- The two header sets CANNOT coexist in one translation unit

### D3D12 Apps Must Define
- `WIDL_EXPLICIT_AGGREGATE_RETURNS` — fixes struct-returning COM method ABI
- `INITGUID` — generates IID constant data (otherwise: linker errors)
- `INFINITE (~0u)` — not defined by vkd3d headers

### Vulkan Layer Purpose
- DXVK/vkd3d don't enable external memory/semaphore/fence Vulkan extensions
- OpenXR runtimes require these for swapchain image sharing
- The implicit layer intercepts vkCreateInstance/vkCreateDevice to inject them
- Only adds extensions that are actually supported by the driver

## What's Done
- [x] D3D11 support (XR_KHR_D3D11_enable) via DXVK native + proxy texture blit
- [x] D3D12 support (XR_KHR_D3D12_enable) via vkd3d + direct image wrapping
- [x] Vulkan implicit layer for extension injection
- [x] Format table (~70 DXGI↔VkFormat mappings including BC1-7, depth, packed)
- [x] Initial layout transitions for D3D12 swapchain images
- [x] MSAA clamp (xrEnumerateViewConfigurationViews intercepted)
- [x] Smart bypass for non-D3D sessions
- [x] D3D11 example app (animated rainbow triangle)
- [x] D3D12 example app (animated rainbow triangle via vkd3d)
- [x] Run scripts (run-d3d11-xr.sh, run-d3d12-xr.sh)
- [x] Debug logging (DXVK_XR_LAYER_DEBUG=1)

## What's NOT Done (Known Gaps)
- [ ] **Timeline semaphore sync** — currently uses vkQueueWaitIdle (CPU stall).
      Ideal: timeline semaphore signal on Vulkan side, fence wait on D3D side.
      Complex on Linux: needs fd-based semaphore export + vkd3d internal coordination.
- [ ] **xrEndFrame interception** — needed for depth swapchain submission
      (XR_KHR_composition_layer_depth), quad/cylinder/equirect layers.
      Currently we don't intercept xrEndFrame at all.
- [ ] **Multi-session support** — global `g_session` state only supports one session.
- [ ] **Adapter LUID validation** — we return a dummy LUID from GraphicsRequirements.
      Should ideally validate that DXVK/vkd3d device matches runtime's expected GPU.
- [ ] **XR_KHR_vulkan_enable2** — only supports vulkan_enable (v1), not v2.
- [ ] **D3D11 direct rendering** — currently always blits. Could potentially use
      CreateTexture2DFromVkImage if DXVK exposes it for external images (it does via
      IDXGIVkInteropDevice1, but initial layout/usage constraints may prevent it).

## File Map
```
layer/
  layer.cpp              — Main OpenXR API layer (~1000 lines)
  d3d12_interop.h        — Forward decls + wrapper prototypes
  d3d12_interop.cpp      — vkd3d wrappers (separate TU, ms_abi)
  dxvk_interop.h         — IDXGIVkInteropDevice interfaces
  CMakeLists.txt         — Per-file -isystem flags for header isolation

vklayer/
  vk_layer.cpp           — Vulkan implicit layer (extension injection)
  VkLayer_dxvk_xr_ext.json.in

examples/
  d3d11_openxr_triangle/ — D3D11 + OpenXR example using DXVK
  d3d12_openxr_triangle/ — D3D12 + OpenXR example using vkd3d

run-d3d11-xr.sh         — Sets env vars, runs D3D11 apps
run-d3d12-xr.sh         — Sets env vars, runs D3D12 apps
```

## Style Guidelines
- C++17, procedural, compact but readable
- No complex class hierarchies
- Oriented at ~/openxr-simple-example style
- Use system packages (pkg-config, find_package)
- Use Ninja for builds
- Confirm each project stage works before proceeding to next

## Environment
- Linux (Arch), GCC/Clang, AMD GPU (RADV)
- Monado OpenXR runtime
- DXVK native 2.7.1 (pkg-config: dxvk-d3d11, dxvk-dxgi)
- vkd3d 1.19 (pkg-config: libvkd3d, libvkd3d-utils)
- SDL3 3.4.8 (pkg-config: sdl3)
- OpenXR loader 1.1.59

## Debugging Tips
- `DXVK_XR_LAYER_DEBUG=1` — enables verbose layer logging
- `VK_LOADER_DEBUG=all` — Vulkan loader debug info
- `XR_LOADER_DEBUG=all` — OpenXR loader debug info
- Check stderr for `[d3d-xr]` prefixed messages
