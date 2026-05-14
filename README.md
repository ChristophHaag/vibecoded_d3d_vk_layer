# DXVK OpenXR — Run D3D OpenXR apps on Linux

Translation layers that enable D3D11 and D3D12 OpenXR applications to run on
Linux via DXVK native (D3D11) or vkd3d (D3D12), without any application modifications.

## Quick Start

```sh
cmake -B build -G Ninja
ninja -C build

# D3D11 apps (via DXVK)
./run-d3d11-xr.sh                            # run included D3D11 triangle example
./run-d3d11-xr.sh /path/to/your/app [args]   # run any D3D11 OpenXR app

# D3D12 apps (via vkd3d)
./run-d3d12-xr.sh                            # run included D3D12 triangle example
./run-d3d12-xr.sh /path/to/your/app [args]   # run any D3D12 OpenXR app
```

An OpenXR runtime must be active (e.g. Monado).

## How It Works

```
┌─────────────────────────────────────────────────────────────┐
│  D3D11/D3D12 App (XR_KHR_D3D11/D3D12_enable, no Vulkan)    │
├─────────────────────────────────────────────────────────────┤
│  OpenXR API Layer (XR_APILAYER_DXVK_d3d_interop)            │
│  - Advertises XR_KHR_D3D11_enable + XR_KHR_D3D12_enable    │
│  - Translates D3D binding → Vulkan binding                  │
│  - D3D11: blits proxy textures to swapchain images          │
│  - D3D12: wraps swapchain VkImages as ID3D12Resources       │
├─────────────────────────────────────────────────────────────┤
│  Vulkan Implicit Layer (VK_LAYER_DXVK_xr_extensions)        │
│  - Injects OpenXR-required extensions into the Vk device    │
├─────────────────────────────────────────────────────────────┤
│  DXVK / vkd3d ─── OpenXR Runtime (Monado, XR_KHR_vulkan)   │
└─────────────────────────────────────────────────────────────┘
```

The app uses standard D3D OpenXR APIs. Two layers handle the translation:

1. **Vulkan Implicit Layer** (`vklayer/`): Neither DXVK nor vkd3d enables external
   memory/semaphore extensions that OpenXR runtimes require. This layer intercepts
   `vkCreateInstance` and `vkCreateDevice` to inject them.

2. **OpenXR API Layer** (`layer/`): Intercepts OpenXR calls to translate D3D graphics
   bindings to Vulkan.
   - **D3D11** (DXVK): Creates proxy textures for the app to render to, then blits
     to the real swapchain images on `xrReleaseSwapchainImage`.
   - **D3D12** (vkd3d): Wraps swapchain VkImages directly as `ID3D12Resource` via
     `vkd3d_create_image_resource()`. No blit needed — app renders directly to
     OpenXR swapchain images.

## Dependencies

- DXVK native (`dxvk-d3d11`, `dxvk-dxgi` pkg-config) — for D3D11 path
- vkd3d (`libvkd3d`, `libvkd3d-utils` pkg-config) — for D3D12 path
- SDL3 (`sdl3` pkg-config) — for the example apps
- Vulkan headers + loader (`vulkan` pkg-config)
- OpenXR loader (CMake `find_package(OpenXR)`)
- vkd3d-compiler + xxd — for shader compilation (examples only)
- Ninja, CMake, GCC/Clang with C++17

On Arch Linux:
```sh
pacman -S dxvk-native vkd3d sdl3 vulkan-headers vulkan-icd-loader openxr ninja cmake
```

## Project Structure

```
├── run-d3d11-xr.sh              # Enable layers + run D3D11 apps
├── run-d3d12-xr.sh              # Enable layers + run D3D12 apps
├── layer/                        # OpenXR API layer (D3D → Vulkan translation)
│   ├── layer.cpp                 # Interception logic (both D3D11/D3D12)
│   ├── dxvk_interop.h           # DXVK COM interop interface declarations
│   ├── d3d12_interop.h/.cpp     # vkd3d interop wrappers (isolated TU)
│   └── XrApiLayer_dxvk_d3d_interop.json.in
├── vklayer/                      # Vulkan implicit layer (extension injection)
│   ├── vk_layer.cpp
│   └── VkLayer_dxvk_xr_ext.json.in
└── examples/
    ├── d3d11_openxr_triangle/    # Minimal D3D11+OpenXR example (DXVK)
    │   ├── main.cpp
    │   └── shaders/
    └── d3d12_openxr_triangle/    # Minimal D3D12+OpenXR example (vkd3d)
        ├── main.cpp
        └── shaders/
```

## Environment Variables

The `run-d3d11-xr.sh` / `run-d3d12-xr.sh` scripts set these automatically:

| Variable | Value | Purpose |
|----------|-------|---------|
| `VK_INSTANCE_LAYERS` | `VK_LAYER_DXVK_xr_extensions` | Inject Vulkan extensions |
| `VK_LAYER_PATH` | `build/vklayer` | Vulkan layer manifest location |
| `XR_ENABLE_API_LAYERS` | `XR_APILAYER_DXVK_d3d_interop` | Enable OpenXR API layer |
| `XR_API_LAYER_PATH` | `build/layer` | OpenXR layer manifest location |
| `DXVK_WSI_DRIVER` | `SDL3` | DXVK windowing backend (D3D11 only) |
| `DXVK_XR_LAYER_DEBUG` | `1` | Enable verbose debug logging (optional) |

## Status

- [x] D3D11 support (`XR_KHR_D3D11_enable`) via DXVK native
- [x] D3D12 support (`XR_KHR_D3D12_enable`) via vkd3d
- [ ] Timeline semaphore synchronization (currently uses queue wait idle)
- [ ] Multi-session support
