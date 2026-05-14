cmake_minimum_required(VERSION 3.16)
project(vk_layer_dxvk_xr_ext LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Vulkan REQUIRED)

add_library(VkLayer_dxvk_xr_ext SHARED vk_layer.cpp)
target_link_libraries(VkLayer_dxvk_xr_ext PRIVATE Vulkan::Headers)
target_compile_options(VkLayer_dxvk_xr_ext PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Only export vkGetInstanceProcAddr and vkGetDeviceProcAddr
set_target_properties(VkLayer_dxvk_xr_ext PROPERTIES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
)

# Generate manifest with correct library path
set(VK_LAYER_LIBRARY_PATH "$<TARGET_FILE:VkLayer_dxvk_xr_ext>")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/VkLayer_dxvk_xr_ext.json.in
    ${CMAKE_CURRENT_BINARY_DIR}/VkLayer_dxvk_xr_ext.json.in
    @ONLY
)
# Use generator expression for the actual path
file(GENERATE
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/VkLayer_dxvk_xr_ext.json
    INPUT ${CMAKE_CURRENT_BINARY_DIR}/VkLayer_dxvk_xr_ext.json.in
)
