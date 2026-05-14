cmake_minimum_required(VERSION 3.16)

include(FindPkgConfig)
pkg_check_modules(DXVK_D3D11 REQUIRED dxvk-d3d11)
pkg_check_modules(DXVK_DXGI REQUIRED dxvk-dxgi)
pkg_check_modules(VKD3D REQUIRED libvkd3d)
pkg_check_modules(VULKAN REQUIRED vulkan)
find_package(OpenXR REQUIRED)

add_library(XrApiLayer_dxvk_d3d_interop SHARED layer.cpp d3d12_interop.cpp)

# layer.cpp uses DXVK headers (windows.h, d3d11, d3d12, dxgi)
# d3d12_interop.cpp uses vkd3d headers (its own windows.h, d3d12)
# They cannot be mixed in one TU due to conflicting type definitions.

target_include_directories(XrApiLayer_dxvk_d3d_interop PRIVATE
    ${VULKAN_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# layer.cpp: DXVK headers
set_source_files_properties(layer.cpp PROPERTIES
    COMPILE_FLAGS "-isystem ${DXVK_D3D11_INCLUDE_DIRS} -isystem ${DXVK_DXGI_INCLUDE_DIRS}"
)
# d3d12_interop.cpp: vkd3d headers
set_source_files_properties(d3d12_interop.cpp PROPERTIES
    COMPILE_FLAGS "-isystem ${VKD3D_INCLUDE_DIRS}"
)

target_link_libraries(XrApiLayer_dxvk_d3d_interop PRIVATE
    ${DXVK_D3D11_LIBRARIES}
    ${DXVK_DXGI_LIBRARIES}
    ${VKD3D_LIBRARIES}
    ${VULKAN_LIBRARIES}
    OpenXR::openxr_loader
)

target_compile_options(XrApiLayer_dxvk_d3d_interop PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
    -fvisibility=hidden
)

set_target_properties(XrApiLayer_dxvk_d3d_interop PROPERTIES
    PREFIX ""
    CXX_STANDARD 17
)

# Generate manifest with correct library path
set(LAYER_LIBRARY_PATH "${CMAKE_CURRENT_BINARY_DIR}/XrApiLayer_dxvk_d3d_interop.so")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/XrApiLayer_dxvk_d3d_interop.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/XrApiLayer_dxvk_d3d_interop.json"
    @ONLY
)
