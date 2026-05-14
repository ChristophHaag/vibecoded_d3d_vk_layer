cmake_minimum_required(VERSION 3.16)
project(dxvk_openxr CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ── Layers (main product) ─────────────────────────────────────────────────────
add_subdirectory(vklayer)
add_subdirectory(layer)

# ── Examples ──────────────────────────────────────────────────────────────────
add_subdirectory(examples/d3d11_openxr_triangle)
add_subdirectory(examples/d3d12_openxr_triangle)
