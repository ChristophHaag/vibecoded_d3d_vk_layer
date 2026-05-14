cmake_minimum_required(VERSION 3.16)
project(dxvk_openxr_sample CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FindPkgConfig)

pkg_check_modules(DXVK_D3D11 REQUIRED dxvk-d3d11)
pkg_check_modules(DXVK_DXGI REQUIRED dxvk-dxgi)
pkg_check_modules(SDL3 REQUIRED sdl3)

# Find vkd3d-compiler for HLSL → DXBC compilation
find_program(VKD3D_COMPILER vkd3d-compiler REQUIRED)

# Create shader output directory
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/shaders")

# Shader compilation function
function(compile_hlsl SHADER_SOURCE PROFILE OUTPUT_VAR)
    get_filename_component(SHADER_NAME ${SHADER_SOURCE} NAME_WE)
    set(DXBC_FILE "${CMAKE_BINARY_DIR}/shaders/${SHADER_NAME}.dxbc")
    set(OUTPUT_FILE "${CMAKE_BINARY_DIR}/shaders/${SHADER_NAME}.h")

    add_custom_command(
        OUTPUT ${OUTPUT_FILE}
        COMMAND ${VKD3D_COMPILER} -b dxbc-tpf -p ${PROFILE} -o ${DXBC_FILE} "${CMAKE_SOURCE_DIR}/${SHADER_SOURCE}"
        COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_BINARY_DIR}/shaders" xxd -i "${SHADER_NAME}.dxbc" "${SHADER_NAME}.h"
        DEPENDS ${CMAKE_SOURCE_DIR}/${SHADER_SOURCE}
        COMMENT "Compiling HLSL shader ${SHADER_SOURCE} with profile ${PROFILE}"
        VERBATIM
    )
    set(${OUTPUT_VAR} ${OUTPUT_FILE} PARENT_SCOPE)
endfunction()

compile_hlsl(shaders/triangle_vs.hlsl vs_5_0 VS_HEADER)
compile_hlsl(shaders/triangle_ps.hlsl ps_5_0 PS_HEADER)

add_executable(dxvk_openxr_sample
    main.cpp
    ${VS_HEADER}
    ${PS_HEADER}
)

target_include_directories(dxvk_openxr_sample PRIVATE
    ${DXVK_D3D11_INCLUDE_DIRS}
    ${DXVK_DXGI_INCLUDE_DIRS}
    ${SDL3_INCLUDE_DIRS}
    ${CMAKE_BINARY_DIR}/shaders
)

target_link_libraries(dxvk_openxr_sample PRIVATE
    ${DXVK_D3D11_LIBRARIES}
    ${DXVK_DXGI_LIBRARIES}
    ${SDL3_LIBRARIES}
)

target_compile_options(dxvk_openxr_sample PRIVATE -Wall -Wextra -Wno-unused-parameter)
