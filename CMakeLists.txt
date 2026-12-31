cmake_minimum_required(VERSION 3.20)

# Disable cesium-native tests and clang-tidy before adding it
set(CESIUM_TESTS_ENABLED OFF CACHE BOOL "" FORCE)
set(CESIUM_ENABLE_CLANG_TIDY OFF CACHE BOOL "" FORCE)
set(CESIUM_INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(CESIUM_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)

project(cesium_bgfx
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Everything is linked into a shared library as well as a static one, so all
# static dependencies (cesium-native, bgfx, ...) must be position independent.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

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
# 2. bgfx (via git submodule external/bgfx.cmake with shaderc tool enabled)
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
# 3. Shader Compilation (using bgfx's shaderc)
# ------------------------------------------------------------------------------
set(SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(BGFX_SHADER_INCLUDE_DIR "${CMAKE_BINARY_DIR}/_deps/bgfx-src/src")

# Helper: compiles one shader (VS_BASE/FS_BASE name the source, OUT_NAME the .bin)
# for a given bgfx backend profile. Extra arguments are shaderc --define values.
# When cross-compiling (e.g. Android) the shaderc target is built for the target
# and cannot run on the host; point this at a host-built shaderc instead.
set(CESIUM_BGFX_HOST_SHADERC "" CACHE FILEPATH "Host shaderc executable to use when cross-compiling")
if(CESIUM_BGFX_HOST_SHADERC)
    set(SHADERC_COMMAND "${CESIUM_BGFX_HOST_SHADERC}")
    set(SHADERC_DEPENDS "")
else()
    set(SHADERC_COMMAND "$<TARGET_FILE:shaderc>")
    set(SHADERC_DEPENDS shaderc)
endif()
# Where the compiled shaders are found at run time. Defaults to the build tree; set it
# when the binaries run elsewhere (e.g. a directory pushed to an Android device).
set(CESIUM_BGFX_RUNTIME_SHADER_DIR "${SHADER_OUT_DIR}" CACHE PATH "Run-time directory of the compiled shaders")
file(GLOB SHADER_HEADERS "${SHADER_SRC_DIR}/*.sh")
function(compile_bgfx_shader_stage STAGE PROFILE_NAME PLATFORM PROFILE SRC_NAME OUT_NAME)
    set(OUT_DIR "${SHADER_OUT_DIR}/${PROFILE_NAME}")
    file(MAKE_DIRECTORY "${OUT_DIR}")
    set(IN  "${SHADER_SRC_DIR}/${SRC_NAME}.sc")
    set(OUT "${OUT_DIR}/${OUT_NAME}.bin")
    set(VARYING_DEF "${SHADER_SRC_DIR}/varying.def.sc")
    set(DEFINE_ARGS "")
    if(ARGN)
        string(REPLACE ";" "\\;" DEFINES_JOINED "${ARGN}")
        list(JOIN ARGN ";" DEFINES_LIST)
        set(DEFINE_ARGS --define "${DEFINES_LIST}")
    endif()
    add_custom_command(
        OUTPUT "${OUT}"
        COMMAND ${SHADERC_COMMAND}
            -f "${IN}"
            -o "${OUT}"
            --type ${STAGE}
            --platform ${PLATFORM}
            --profile ${PROFILE}
            --varyingdef "${VARYING_DEF}"
            -i "${BGFX_SHADER_INCLUDE_DIR}"
            -i "${SHADER_SRC_DIR}"
            ${DEFINE_ARGS}
        DEPENDS ${SHADERC_DEPENDS} "${IN}" "${VARYING_DEF}" ${SHADER_HEADERS}
        COMMENT "Compiling ${OUT_NAME}.sc (${PROFILE_NAME})"
        VERBATIM
    )
    set(ALL_SHADER_OUTPUTS ${ALL_SHADER_OUTPUTS} "${OUT}" PARENT_SCOPE)
endfunction()

# A vertex + fragment shader pair whose sources are vs_<BASE>.sc / fs_<BASE>.sc.
function(compile_bgfx_shader_pair PROFILE_NAME PLATFORM PROFILE_VS PROFILE_FS SHADER_BASE)
    compile_bgfx_shader_stage(v ${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} "vs_${SHADER_BASE}" "vs_${SHADER_BASE}")
    compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_${SHADER_BASE}" "fs_${SHADER_BASE}")
    set(ALL_SHADER_OUTPUTS ${ALL_SHADER_OUTPUTS} PARENT_SCOPE)
endfunction()

function(compile_bgfx_shader_profile PROFILE_NAME PLATFORM PROFILE_VS PROFILE_FS)
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "tile")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "sky")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "vector")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "particle")
    # Point clouds: the same fragment shader with and without the eye-depth output of the EDL pass.
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "points")
    compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_points" "fs_points_edl" "POINTS_EDL=1")
    # Post passes: eye-dome lighting composite and the imagery split divider.
    compile_bgfx_shader_stage(v ${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} "vs_screen" "vs_screen")
    compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_edl" "fs_edl")
    compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_divider" "fs_divider")
    # Atmosphere clouds, shadow cascades, SSAO depth, and the post-processing chain.
    compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_clouds" "fs_clouds")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "shadow")
    compile_bgfx_shader_pair(${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} ${PROFILE_FS} "viewshed")
    compile_bgfx_shader_stage(v ${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} "vs_depth" "vs_depth")
    compile_bgfx_shader_stage(v ${PROFILE_NAME} ${PLATFORM} ${PROFILE_VS} "vs_post" "vs_post")
    foreach(PP_PASS bright down up ssao ssao_blur composite fxaa copy nightvision thermal edges)
        compile_bgfx_shader_stage(f ${PROFILE_NAME} ${PLATFORM} ${PROFILE_FS} "fs_pp_${PP_PASS}" "fs_pp_${PP_PASS}")
    endforeach()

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

# Compile every shader for the backends the host cannot run too, to catch shader errors that only
# one backend's translator reports: Metal (MSL) and OpenGL ES 3.0 build on any host. (Direct3D
# needs Microsoft's compiler: the "dx11" profile above is built on Windows.) The results go to
# shaders/audit_*; they are checked, not loaded.
option(CESIUM_BGFX_AUDIT_BACKENDS "Also compile all shaders for Metal and OpenGL ES (a check, off by default)" OFF)
if(CESIUM_BGFX_AUDIT_BACKENDS)
    set(ALL_SHADER_OUTPUTS "")
    if(NOT APPLE)
        compile_bgfx_shader_profile("audit_metal" osx metal metal)
    endif()
    compile_bgfx_shader_profile("audit_essl" android 300_es 300_es)
    add_custom_target(compile_shaders_audit ALL DEPENDS ${ALL_SHADER_OUTPUTS})
endif()

# ------------------------------------------------------------------------------
# 4. Library (static and shared)
# ------------------------------------------------------------------------------
option(CESIUM_BGFX_BUILD_STATIC "Build the cesium_bgfx static library" ON)
option(CESIUM_BGFX_BUILD_SHARED "Build the cesium_bgfx shared library" ON)

set(CESIUM_BGFX_SOURCES
    src/GlobeViewerConfig.cpp
    src/AdaptiveQuality.cpp
    src/HardwareProbe.cpp
    src/BgfxContext.cpp
    src/BgfxPrepareRendererResources.cpp
    src/ControlSettings.cpp
    src/GlobeCamera.cpp
    src/MapProjection.cpp
    src/SceneMorph.cpp
    src/InputController.cpp
    src/GlobeViewer.cpp
    src/SkyRenderer.cpp
    src/ThreadPoolTaskProcessor.cpp
    src/TilePicker.cpp
    src/EntityManager.cpp
    src/EntityPicker.cpp
    src/EntityRenderer.cpp
    src/FontAtlas.cpp
    src/VectorMath.cpp
    src/VectorLoaders.cpp
    src/GeoJsonLoader.cpp
    src/KmlLoader.cpp
    src/CzmlLoader.cpp
    src/JulianDate.cpp
    src/Clock.cpp
    src/SolarEphemeris.cpp
    src/SampledPositionProperty.cpp
    src/Cesium3DTileStyle.cpp
    src/Clipping.cpp
    src/ImageryLayers.cpp
    src/AdvancedRenderer.cpp
    src/ShadowRenderer.cpp
    src/PostProcess.cpp
    src/EffectsPlanner.cpp
    src/ShadowCascades.cpp
    src/OceanState.cpp
    src/Fabric.cpp
    src/SpatialAnalysis.cpp
    src/AnalysisRenderer.cpp
    src/c_api.cpp
)

set(CESIUM_BGFX_PUBLIC_LIBS
    Cesium3DTilesSelection
    CesiumAsync
    CesiumGeospatial
    CesiumGeometry
    CesiumGltf
    CesiumGltfContent
    CesiumRasterOverlays
    CesiumUtility
    bgfx
    bx
)
set(CESIUM_BGFX_PRIVATE_LIBS
    CesiumCurl
    CesiumGltfReader
    CesiumImage
    CesiumVectorData
    bimg
)

function(cesium_bgfx_configure_library TARGET)
    target_sources(${TARGET} PRIVATE ${CESIUM_BGFX_SOURCES})
    target_include_directories(${TARGET} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    )
    target_compile_definitions(${TARGET} PRIVATE
        CESIUM_BGFX_DEFAULT_SHADER_DIR="${CESIUM_BGFX_RUNTIME_SHADER_DIR}"
    )
    # stb_truetype (label font atlas) and bgfx's built-in bitmap font.
    target_include_directories(${TARGET} PRIVATE
        "${CMAKE_BINARY_DIR}/_deps/bgfx-src/3rdparty/stb"
        "${CMAKE_BINARY_DIR}/_deps/bgfx-src/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(${TARGET}
        PUBLIC ${CESIUM_BGFX_PUBLIC_LIBS}
        PRIVATE ${CESIUM_BGFX_PRIVATE_LIBS}
    )
    # bgfx's GLES/Vulkan backends need the platform libraries on Android.
    if(ANDROID)
        target_link_libraries(${TARGET} PUBLIC EGL GLESv3 android log)
    endif()
    # Android's libc already provides pthread and dl (there is no libpthread).
    if(UNIX AND NOT APPLE AND NOT ANDROID)
        target_link_libraries(${TARGET} PRIVATE pthread dl)
    endif()
    add_dependencies(${TARGET} compile_shaders)
    # Only symbols marked CESIUM_BGFX_API are exported from our own code.
    set_target_properties(${TARGET} PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${TARGET} PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(${TARGET} PRIVATE /W4)
    endif()
endfunction()

if(NOT CESIUM_BGFX_BUILD_STATIC AND NOT CESIUM_BGFX_BUILD_SHARED)
    message(FATAL_ERROR "Enable at least one of CESIUM_BGFX_BUILD_STATIC / CESIUM_BGFX_BUILD_SHARED")
endif()

if(CESIUM_BGFX_BUILD_STATIC)
    add_library(cesium_bgfx_static STATIC)
    cesium_bgfx_configure_library(cesium_bgfx_static)
    target_compile_definitions(cesium_bgfx_static PUBLIC CESIUM_BGFX_STATIC_DEFINE)
    # On Windows the DLL's import library is also cesium_bgfx.lib: keep the two apart.
    if(WIN32)
        set_target_properties(cesium_bgfx_static PROPERTIES OUTPUT_NAME cesium_bgfx_static)
    else()
        set_target_properties(cesium_bgfx_static PROPERTIES OUTPUT_NAME cesium_bgfx)
    endif()
    add_library(cesium_bgfx::static ALIAS cesium_bgfx_static)
endif()

if(CESIUM_BGFX_BUILD_SHARED)
    add_library(cesium_bgfx_shared SHARED)
    cesium_bgfx_configure_library(cesium_bgfx_shared)
    # Gives the DLL/.so the export macro's cesium_bgfx_EXPORTS define.
    target_compile_definitions(cesium_bgfx_shared PRIVATE cesium_bgfx_EXPORTS)
    set_target_properties(cesium_bgfx_shared PROPERTIES
        OUTPUT_NAME cesium_bgfx
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
    )
    add_library(cesium_bgfx::shared ALIAS cesium_bgfx_shared)
endif()

# cesium_bgfx::cesium_bgfx: what applications should link. Prefers the shared
# library when BUILD_SHARED_LIBS is ON, otherwise the static one.
if(CESIUM_BGFX_BUILD_STATIC AND (NOT CESIUM_BGFX_BUILD_SHARED OR NOT BUILD_SHARED_LIBS))
    add_library(cesium_bgfx::cesium_bgfx ALIAS cesium_bgfx_static)
    set(CESIUM_BGFX_DEFAULT_TARGET cesium_bgfx_static)
else()
    add_library(cesium_bgfx::cesium_bgfx ALIAS cesium_bgfx_shared)
    set(CESIUM_BGFX_DEFAULT_TARGET cesium_bgfx_shared)
endif()

# ------------------------------------------------------------------------------
# 5. Tests
# ------------------------------------------------------------------------------
option(CESIUM_BGFX_BUILD_TESTS "Build cesium-bgfx tests" ON)
if(CESIUM_BGFX_BUILD_TESTS)
    enable_testing()

    # SDL3 is used by the tests only (tests/SdlWindow.h); the library has no
    # windowing dependency. Prefer a system package, else fetch it.
    find_package(SDL3 CONFIG QUIET)
    if(NOT SDL3_FOUND)
        message(STATUS "System SDL3 not found; fetching SDL3 via FetchContent")
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            SDL3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG        release-3.2.x
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(SDL3)
    endif()

    # Tests link the static library: bgfx is embedded in each cesium_bgfx
    # library, so an executable that also calls bgfx directly must share the
    # copy it gets from the static library.
    if(CESIUM_BGFX_BUILD_STATIC)
        set(CESIUM_BGFX_TEST_TARGET cesium_bgfx_static)
    else()
        set(CESIUM_BGFX_TEST_TARGET ${CESIUM_BGFX_DEFAULT_TARGET})
    endif()

    # Unit test (no window or GPU needed).
    add_executable(camera-test tests/camera_test.cpp)
    target_link_libraries(camera-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME camera COMMAND camera-test)

    # Scene modes: projections, morph factors, the camera on the flat map (no GPU).
    add_executable(scene-mode-test tests/scene_mode_test.cpp)
    target_link_libraries(scene-mode-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(scene-mode-test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME scene_mode COMMAND scene-mode-test)

    # Reversed-Z projection and depth conventions (no GPU).
    add_executable(reversed-z-test tests/reversed_z_test.cpp)
    target_link_libraries(reversed-z-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME reversed_z COMMAND reversed-z-test)

    # Feature ID lookup for picking, incl. feature ID textures (no GPU).
    add_executable(feature-id-test tests/feature_id_test.cpp)
    target_link_libraries(feature-id-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME feature_id COMMAND feature-id-test)

    # Vector data: loaders, triangulation, RTE math, entities, picking (no GPU).
    add_executable(vector-test tests/vector_test.cpp)
    target_link_libraries(vector-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(vector-test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME vector_data COMMAND vector-test)

    # Entity renderer on bgfx's no-op backend: lifecycle of every GPU resource.
    add_executable(entity-gpu-test tests/entity_gpu_test.cpp)
    target_include_directories(entity-gpu-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(entity-gpu-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(entity-gpu-test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME entity_gpu COMMAND entity-gpu-test ${CMAKE_CURRENT_BINARY_DIR})

    # Time-dynamic simulation: JulianDate, Clock, interpolation, CZML clock /
    # availability / orientation / path, viewer clock API, tracked camera (no GPU).
    add_executable(time-dynamic-test tests/time_dynamic_test.cpp)
    target_link_libraries(time-dynamic-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(time-dynamic-test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME time_dynamic COMMAND time-dynamic-test ${CMAKE_CURRENT_SOURCE_DIR}/tests/data)

    # Scene modes through the renderers on bgfx's no-op backend (no GPU).
    add_executable(scene-mode-gpu-test tests/scene_mode_gpu_test.cpp)
    target_include_directories(scene-mode-gpu-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(scene-mode-gpu-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(scene-mode-gpu-test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME scene_mode_gpu COMMAND scene-mode-gpu-test ${CMAKE_CURRENT_BINARY_DIR})

    # 3D Tiles styling language, clipping planes / polygons, imagery layers (no GPU).
    add_executable(style-test tests/style_test.cpp)
    target_link_libraries(style-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME style COMMAND style-test)

    add_executable(clipping-test tests/clipping_test.cpp)
    target_link_libraries(clipping-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME clipping COMMAND clipping-test)

    # Advanced renderer (style lookup, clipping, point clouds, EDL, divider) on the no-op backend.
    add_executable(advanced-gpu-test tests/advanced_gpu_test.cpp)
    target_include_directories(advanced-gpu-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(advanced-gpu-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumGltfReader)
    add_test(NAME advanced_gpu COMMAND advanced-gpu-test ${CMAKE_CURRENT_BINARY_DIR})

    # Phase 7: shadow cascade fitting, the effects plan, adaptive shedding, Fabric, ocean phases (no GPU).
    add_executable(effects-test tests/effects_test.cpp)
    target_include_directories(effects-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(effects-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME effects COMMAND effects-test)

    # Shadow maps, the post-processing chain, sky / clouds and the ocean on the no-op backend:
    # resize, toggling and shutdown must leave no framebuffer, texture or program behind.
    add_executable(effects-gpu-test tests/effects_gpu_test.cpp)
    target_include_directories(effects-gpu-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(effects-gpu-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME effects_gpu COMMAND effects-gpu-test ${CMAKE_CURRENT_BINARY_DIR})

    # Static audit of shader sampler slots, vertex texture fetches and uniform budgets (no GPU).
    add_executable(shader-audit-test tests/shader_audit_test.cpp)
    add_test(NAME shader_audit COMMAND shader-audit-test ${SHADER_SRC_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)

    # Headless renderer: backend conventions and capabilities (skipped without a Vulkan device).
    add_executable(backend-audit-test tests/backend_audit_test.cpp)
    target_link_libraries(backend-audit-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME backend_audit COMMAND backend-audit-test)
    set_tests_properties(backend_audit PROPERTIES SKIP_RETURN_CODE 77)

    # The C99 API: the header must compile as strict C99; the test drives an offscreen viewer
    # through it (skipped without a Vulkan device).
    add_executable(c-api-test tests/c_api_test.c)
    set_target_properties(c-api-test PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(c-api-test PRIVATE $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -pedantic>)
    target_link_libraries(c-api-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    if(NOT MSVC)
        target_link_libraries(c-api-test PRIVATE m)
    endif()
    set_target_properties(c-api-test PROPERTIES LINKER_LANGUAGE CXX)
    add_test(NAME c_api_prepare COMMAND visual-test --write-tileset ${CMAKE_CURRENT_BINARY_DIR}/c_api/tileset)
    set_tests_properties(c_api_prepare PROPERTIES FIXTURES_SETUP c_api_data)
    add_test(NAME c_api COMMAND c-api-test ${CMAKE_CURRENT_BINARY_DIR}/c_api/tileset/tileset.json ${CMAKE_CURRENT_BINARY_DIR}/c_api)
    set_tests_properties(c_api PROPERTIES FIXTURES_REQUIRED c_api_data SKIP_RETURN_CODE 77 TIMEOUT 240)

    # The shared library through Python's ctypes (examples/python), when Python 3 is available.
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_FOUND AND CESIUM_BGFX_BUILD_SHARED)
        add_test(NAME python_ctypes COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/python_ctypes_test.py
                 $<TARGET_FILE:cesium_bgfx_shared> ${CMAKE_CURRENT_BINARY_DIR}/c_api/tileset/tileset.json ${CMAKE_CURRENT_BINARY_DIR}/c_api)
        set_tests_properties(python_ctypes PROPERTIES FIXTURES_REQUIRED c_api_data SKIP_RETURN_CODE 77 TIMEOUT 240)
    endif()

    # Image comparison (SSIM / PSNR) and spatial analysis maths (no GPU).
    add_executable(image-compare-test tests/image_compare_test.cpp)
    target_link_libraries(image-compare-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumImage bimg)
    add_test(NAME image_compare COMMAND image-compare-test)

    add_executable(spatial-analysis-test tests/spatial_analysis_test.cpp)
    target_link_libraries(spatial-analysis-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME spatial_analysis COMMAND spatial-analysis-test)

    # Visual regression: offscreen (headless Vulkan) frames against golden images. Skipped
    # (exit code 77) where no Vulkan device, not even a software one, is available.
    add_executable(visual-test tests/visual_test.cpp)
    target_link_libraries(visual-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumImage bimg)
    foreach(VISUAL_SCENARIO tiles_overlay_reversedz pbr_shadows_atmosphere vectors_labels scene_columbus scene_2d terrain_analysis viewshed)
        add_test(NAME visual_${VISUAL_SCENARIO}
            COMMAND visual-test ${VISUAL_SCENARIO} ${CMAKE_CURRENT_BINARY_DIR}/visual
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden ${CMAKE_CURRENT_SOURCE_DIR}/tests/data)
        set_tests_properties(visual_${VISUAL_SCENARIO} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 240 LABELS visual)
    endforeach()

    add_executable(auto-quality-test tests/auto_quality_test.cpp)
    target_link_libraries(auto-quality-test PRIVATE ${CESIUM_BGFX_TEST_TARGET})
    add_test(NAME auto_quality COMMAND auto-quality-test)

    # Interactive viewer used to exercise the library end to end. It needs a
    # window, a GPU and (by default) network access, so it is not run by ctest.
    if(ANDROID)
        # SDL's Android activity loads libmain.so and calls its SDL_main.
        add_library(cesium-bgfx-viewer SHARED tests/viewer_test.cpp)
        set_target_properties(cesium-bgfx-viewer PROPERTIES OUTPUT_NAME main)
    else()
        add_executable(cesium-bgfx-viewer tests/viewer_test.cpp)
    endif()
    target_link_libraries(cesium-bgfx-viewer PRIVATE
        ${CESIUM_BGFX_TEST_TARGET}
        CesiumCurl
        CesiumImage
        SDL3::SDL3
    )

    # Control window of the desktop viewer: Dear ImGui drawn through SDL's software renderer into a
    # second window (see tests/ViewerPanel.h). Fetched from GitHub like SDL3; turn it off for an
    # offline configure. Not for Android, where the example app has its own native panel.
    option(CESIUM_BGFX_VIEWER_PANEL "Give the desktop viewer a control window (needs Dear ImGui)" ON)
    if(CESIUM_BGFX_VIEWER_PANEL AND NOT ANDROID)
        FetchContent_Declare(
            imgui
            GIT_REPOSITORY https://github.com/ocornut/imgui.git
            GIT_TAG        v1.91.9
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(imgui)
        add_library(cesium_bgfx_imgui STATIC
            ${imgui_SOURCE_DIR}/imgui.cpp
            ${imgui_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_SOURCE_DIR}/imgui_tables.cpp
            ${imgui_SOURCE_DIR}/imgui_widgets.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
        )
        target_include_directories(cesium_bgfx_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
        target_link_libraries(cesium_bgfx_imgui PUBLIC SDL3::SDL3)
        target_sources(cesium-bgfx-viewer PRIVATE tests/ViewerPanel.cpp)
        target_link_libraries(cesium-bgfx-viewer PRIVATE cesium_bgfx_imgui)
        target_compile_definitions(cesium-bgfx-viewer PRIVATE CESIUM_BGFX_VIEWER_PANEL=1)

        add_executable(viewer-panel-test tests/viewer_panel_test.cpp tests/ViewerPanel.cpp)
        target_link_libraries(viewer-panel-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumCurl CesiumImage cesium_bgfx_imgui)
        add_test(NAME viewer_panel COMMAND viewer-panel-test ${CMAKE_CURRENT_BINARY_DIR}/viewer_panel.bmp)
    endif()
    add_executable(thread-safety-test tests/thread_safety_test.cpp)
    target_link_libraries(thread-safety-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumCurl CesiumImage SDL3::SDL3)

    add_executable(runtime-settings-test tests/runtime_settings_test.cpp)
    target_link_libraries(runtime-settings-test PRIVATE ${CESIUM_BGFX_TEST_TARGET} CesiumCurl CesiumImage SDL3::SDL3)

    # Windows has no rpath: the executables need their DLLs (SDL3, and cesium_bgfx when shared) beside them.
    if(WIN32)
        foreach(DLL_USER cesium-bgfx-viewer thread-safety-test runtime-settings-test)
            add_custom_command(TARGET ${DLL_USER} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:${DLL_USER}> $<TARGET_FILE_DIR:${DLL_USER}>
                COMMAND_EXPAND_LISTS)
        endforeach()
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(cesium-bgfx-viewer PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(cesium-bgfx-viewer PRIVATE /W4)
    endif()
endif()
