include(FindPkgConfig)

pkg_check_modules(VKD3D REQUIRED libvkd3d)
pkg_check_modules(VKD3D_UTILS REQUIRED libvkd3d-utils)
pkg_check_modules(SDL3 REQUIRED sdl3)
find_package(OpenXR REQUIRED)

# Shader compilation (same shaders as D3D11 example)
find_program(VKD3D_COMPILER vkd3d-compiler REQUIRED)

set(SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT}")

function(compile_hlsl SHADER_SOURCE PROFILE OUTPUT_VAR)
    get_filename_component(SHADER_NAME ${SHADER_SOURCE} NAME_WE)
    set(DXBC_FILE "${SHADER_OUT}/${SHADER_NAME}.dxbc")
    set(OUTPUT_FILE "${SHADER_OUT}/${SHADER_NAME}.h")

    add_custom_command(
        OUTPUT ${OUTPUT_FILE}
        COMMAND ${VKD3D_COMPILER} -b dxbc-tpf -p ${PROFILE} -o ${DXBC_FILE}
                "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER_SOURCE}"
        COMMAND ${CMAKE_COMMAND} -E chdir "${SHADER_OUT}"
                xxd -i "${SHADER_NAME}.dxbc" "${SHADER_NAME}.h"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER_SOURCE}"
        COMMENT "Compiling HLSL: ${SHADER_SOURCE} [${PROFILE}]"
        VERBATIM
    )
    set(${OUTPUT_VAR} ${OUTPUT_FILE} PARENT_SCOPE)
endfunction()

compile_hlsl(shaders/triangle_vs.hlsl vs_5_0 VS_HEADER)
compile_hlsl(shaders/triangle_ps.hlsl ps_5_0 PS_HEADER)

add_executable(d3d12_openxr_triangle
    main.cpp
    ${VS_HEADER}
    ${PS_HEADER}
)

target_include_directories(d3d12_openxr_triangle PRIVATE
    ${VKD3D_INCLUDE_DIRS}
    ${VKD3D_UTILS_INCLUDE_DIRS}
    ${SDL3_INCLUDE_DIRS}
    ${SHADER_OUT}
)

target_link_libraries(d3d12_openxr_triangle PRIVATE
    ${VKD3D_LIBRARIES}
    ${VKD3D_UTILS_LIBRARIES}
    ${SDL3_LIBRARIES}
    OpenXR::openxr_loader
)

target_compile_options(d3d12_openxr_triangle PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
)
