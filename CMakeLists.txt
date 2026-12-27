cmake_minimum_required(VERSION 3.20)

# Disable cesium-native tests and clang-tidy before adding it
set(CESIUM_TESTS_ENABLED OFF CACHE BOOL "" FORCE)
set(CESIUM_ENABLE_CLANG_TIDY OFF CACHE BOOL "" FORCE)
set(CESIUM_INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(CESIUM_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)

project(cesium-bgfx
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# ------------------------------------------------------------------------------
# 1. cesium-native (via CMake FetchContent)
# ------------------------------------------------------------------------------
FetchContent_Declare(
    cesium_native
    GIT_REPOSITORY https://github.com/CesiumGS/cesium-native.git
    GIT_TAG        c7d37dbf6f058e601f2a771df0afaac8e305e858 # v0.67.0-26-gc7d37dbf6
    GIT_SHALLOW    TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(cesium_native)

# ------------------------------------------------------------------------------
# 2. GLFW3 (prefer system package, fall back to FetchContent)
# ------------------------------------------------------------------------------
find_package(glfw3 3.3 QUIET)
if(NOT glfw3_FOUND)
    message(STATUS "System GLFW3 not found; fetching GLFW 3.4 via FetchContent")
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(glfw)
endif()

# ------------------------------------------------------------------------------
# 3. bgfx (via git submodule external/bgfx.cmake with shaderc tool enabled)
# ------------------------------------------------------------------------------
set(BGFX_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_TOOLS ON CACHE BOOL "" FORCE)
set(BGFX_BUILD_TOOLS_SHADER ON CACHE BOOL "" FORCE)
set(BGFX_BUILD_TOOLS_GEOMETRY OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_TOOLS_TEXTURE OFF CACHE BOOL "" FORCE)
set(BGFX_BUILD_TOOLS_BIN2C OFF CACHE BOOL "" FORCE)
set(BGFX_INSTALL OFF CACHE BOOL "" FORCE)

add_subdirectory(external/bgfx.cmake)

# Each streamed tile primitive owns a vertex buffer, an index buffer and up to
# a few textures. bgfx's default of 4096 handles each runs out at fine LOD with
# a large tile cache, and tiles would silently drop out. Handles are 16-bit.
target_compile_definitions(bgfx PRIVATE
    BGFX_CONFIG_MAX_VERTEX_BUFFERS=32768
    BGFX_CONFIG_MAX_INDEX_BUFFERS=32768
    BGFX_CONFIG_MAX_TEXTURES=32768
)

# ------------------------------------------------------------------------------
# 4. Shader Compilation (using bgfx's shaderc)
# ------------------------------------------------------------------------------
set(SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(BGFX_SHADER_INCLUDE_DIR "${CMAKE_BINARY_DIR}/_deps/bgfx-src/src")

# Helper function to compile a vertex + fragment shader pair for a given bgfx backend profile
function(compile_bgfx_shader_pair PROFILE_NAME PLATFORM PROFILE_VS PROFILE_FS SHADER_BASE)
    set(OUT_DIR "${SHADER_OUT_DIR}/${PROFILE_NAME}")
    file(MAKE_DIRECTORY "${OUT_DIR}")

    set(VS_IN  "${SHADER_SRC_DIR}/vs_${SHADER_BASE}.sc")
    set(FS_IN  "${SHADER_SRC_DIR}/fs_${SHADER_BASE}.sc")
    set(VARYING_DEF "${SHADER_SRC_DIR}/varying.def.sc")
    set(VS_OUT "${OUT_DIR}/vs_${SHADER_BASE}.bin")
    set(FS_OUT "${OUT_DIR}/fs_${SHADER_BASE}.bin")

    add_custom_command(
        OUTPUT "${VS_OUT}"
        COMMAND $<TARGET_FILE:shaderc>
            -f "${VS_IN}"
            -o "${VS_OUT}"
            --type v
            --platform ${PLATFORM}
            --profile ${PROFILE_VS}
            --varyingdef "${VARYING_DEF}"
            -i "${BGFX_SHADER_INCLUDE_DIR}"
        DEPENDS shaderc "${VS_IN}" "${VARYING_DEF}"
        COMMENT "Compiling vs_${SHADER_BASE}.sc (${PROFILE_NAME})"
        VERBATIM
    )

    add_custom_command(
        OUTPUT "${FS_OUT}"
        COMMAND $<TARGET_FILE:shaderc>
            -f "${FS_IN}"
            -o "${FS_OUT}"
            --type f
            --platform ${PLATFORM}
            --profile ${PROFILE_FS}
            --varyingdef "${VARYING_DEF}"
            -i "${BGFX_SHADER_INCLUDE_DIR}"
        DEPENDS shaderc "${FS_IN}" "${VARYING_DEF}"
        COMMENT "Compiling fs_${SHADER_BASE}.sc (${PROFILE_NAME})"
        VERBATIM
    )

    set(ALL_SHADER_OUTPUTS ${ALL_SHADER_OUTPUTS} "${VS_OUT}" "${FS_OUT}" PARENT_SCOPE)
endfunction()

function(compile_bgfx_shader_profile PROFILE_NAME PLATFORM PROFILE_VS PROFILE_FS)
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "tile")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "sky")
    set(ALL_SHADER_OUTPUTS ${ALL_SHADER_OUTPUTS} PARENT_SCOPE)
endfunction()

set(ALL_SHADER_OUTPUTS "")
if(WIN32)
    compile_bgfx_shader_profile("dx11"  windows s_5_0 s_5_0)
    compile_bgfx_shader_profile("spirv" linux   spirv spirv)
    compile_bgfx_shader_profile("glsl"  linux   430   430)
elseif(APPLE)
    compile_bgfx_shader_profile("metal" osx     metal metal)
    compile_bgfx_shader_profile("glsl"  osx     430   430)
else()
    compile_bgfx_shader_profile("glsl"  linux   430   430)
    compile_bgfx_shader_profile("spirv" linux   spirv spirv)
endif()

add_custom_target(compile_shaders ALL DEPENDS ${ALL_SHADER_OUTPUTS})

# ------------------------------------------------------------------------------
# 5. Main Executable
# ------------------------------------------------------------------------------
add_executable(cesium-bgfx
    src/main.cpp
    src/AppConfig.h
    src/BgfxContext.h
    src/BgfxContext.cpp
    src/ThreadPoolTaskProcessor.h
    src/ThreadPoolTaskProcessor.cpp
    src/BgfxPrepareRendererResources.h
    src/BgfxPrepareRendererResources.cpp
    src/GlobeCamera.h
    src/GlobeCamera.cpp
    src/SkyRenderer.h
    src/SkyRenderer.cpp
    src/TilePicker.h
    src/TilePicker.cpp
)

add_dependencies(cesium-bgfx compile_shaders)

target_compile_definitions(cesium-bgfx PRIVATE
    CESIUM_BGFX_SHADER_DIR="${SHADER_OUT_DIR}"
)

target_link_libraries(cesium-bgfx PRIVATE
    Cesium3DTilesSelection
    CesiumAsync
    CesiumCurl
    CesiumGeospatial
    CesiumGeometry
    CesiumGltf
    CesiumGltfContent
    CesiumImage
    CesiumRasterOverlays
    CesiumUtility
    bgfx
    bx
    bimg
    glfw
)

if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    target_link_libraries(cesium-bgfx PRIVATE ${X11_LIBRARIES} pthread dl)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(cesium-bgfx PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(cesium-bgfx PRIVATE /W4)
endif()

# ------------------------------------------------------------------------------
# 6. Tests (no window or GPU needed)
# ------------------------------------------------------------------------------
option(CESIUM_BGFX_BUILD_TESTS "Build cesium-bgfx unit tests" ON)
if(CESIUM_BGFX_BUILD_TESTS)
    enable_testing()
    add_executable(camera-test tests/camera_test.cpp src/GlobeCamera.cpp)
    target_include_directories(camera-test PRIVATE src)
    target_link_libraries(camera-test PRIVATE
        Cesium3DTilesSelection
        CesiumGeospatial
        glfw
    )
    add_test(NAME camera COMMAND camera-test)
endif()
