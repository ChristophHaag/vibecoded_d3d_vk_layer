# DXVK OpenXR — Run D3D OpenXR apps on Linux

Translation layers that enable D3D11 (and eventually D3D12) OpenXR applications
to run on Linux via DXVK native, without any application modifications.

## Quick Start

```sh
cmake -B build -G Ninja
ninja -C build
./run-d3d11-xr.sh                            # run included triangle example
./run-d3d11-xr.sh /path/to/your/app [args]   # run any D3D11 OpenXR app
```

An OpenXR runtime must be active (e.g. Monado).

## How It Works

```
┌─────────────────────────────────────────────────────────────┐
│  D3D11/D3D12 App (XR_KHR_D3D11_enable, no Vulkan code)     │
├─────────────────────────────────────────────────────────────┤
│  OpenXR API Layer (XR_APILAYER_DXVK_d3d_interop)            │
│  - Advertises XR_KHR_D3D11_enable (D3D12 planned)           │
│  - Translates D3D binding → Vulkan binding via DXVK interop │
│  - Blits rendered content to OpenXR swapchain images         │
├─────────────────────────────────────────────────────────────┤
│  Vulkan Implicit Layer (VK_LAYER_DXVK_xr_extensions)        │
│  - Injects OpenXR-required extensions into DXVK's device    │
├─────────────────────────────────────────────────────────────┤
│  DXVK native ─── OpenXR Runtime (Monado, XR_KHR_vulkan)    │
└─────────────────────────────────────────────────────────────┘
```

The app uses standard D3D11 OpenXR APIs. Two layers handle the translation:

1. **Vulkan Implicit Layer** (`vklayer/`): DXVK doesn't enable external memory/semaphore
   extensions that OpenXR runtimes require. This layer intercepts `vkCreateInstance` and
   `vkCreateDevice` to inject them.

2. **OpenXR API Layer** (`layer/`): Intercepts OpenXR calls to translate D3D11 graphics
   binding to Vulkan. Creates proxy D3D11 textures for the app to render to, then blits
   (via Vulkan) to the real swapchain images on `xrReleaseSwapchainImage`.

## Dependencies

- DXVK native (`dxvk-d3d11`, `dxvk-dxgi` pkg-config)
- SDL3 (`sdl3` pkg-config) — for the example app
- Vulkan headers + loader (`vulkan` pkg-config)
- OpenXR loader (CMake `find_package(OpenXR)`)
- vkd3d-compiler + xxd — for shader compilation (example only)
- Ninja, CMake, GCC/Clang with C++17

On Arch Linux:
```sh
pacman -S dxvk-native sdl3 vulkan-headers vulkan-icd-loader openxr vkd3d ninja cmake
```

## Project Structure

```
├── run-d3d11-xr.sh              # Main entry point: enables layers, runs app
├── layer/                        # OpenXR API layer (D3D → Vulkan translation)
│   ├── layer.cpp                 # Interception + blit logic
│   ├── dxvk_interop.h           # DXVK COM interop interface declarations
│   └── XrApiLayer_dxvk_d3d_interop.json.in
├── vklayer/                      # Vulkan implicit layer (extension injection)
│   ├── vk_layer.cpp
│   └── VkLayer_dxvk_xr_ext.json.in
└── examples/
    └── d3d11_openxr_triangle/    # Minimal D3D11+OpenXR example
        ├── main.cpp
        └── shaders/
```

## Environment Variables

The `run-d3d11-xr.sh` script sets these automatically:

| Variable | Value | Purpose |
|----------|-------|---------|
| `VK_INSTANCE_LAYERS` | `VK_LAYER_DXVK_xr_extensions` | Inject Vulkan extensions |
| `VK_LAYER_PATH` | `build/vklayer` | Vulkan layer manifest location |
| `XR_ENABLE_API_LAYERS` | `XR_APILAYER_DXVK_d3d_interop` | Enable OpenXR API layer |
| `XR_API_LAYER_PATH` | `build/layer` | OpenXR layer manifest location |
| `DXVK_WSI_DRIVER` | `SDL3` | DXVK windowing backend |

## Status

- [x] D3D11 support (`XR_KHR_D3D11_enable`)
- [ ] D3D12 support (`XR_KHR_D3D12_enable`)
- [ ] Timeline semaphore synchronization (currently uses queue wait idle)
- [ ] Multi-session support
