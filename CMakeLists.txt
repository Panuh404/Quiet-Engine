cmake_minimum_required(VERSION 3.28)

project(Quiet VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(QUIET_BUILD_SANDBOX  "Build Quiet Sandbox"      ON)
option(QUIET_BUILD_EDITOR   "Build Quiet Editor"       OFF)
option(QUIET_BUILD_LAUNCHER "Build Quiet Launcher"     OFF)
option(QUIET_BUILD_COOKER   "Build Quiet Asset Cooker" OFF)

# ------------------------------------------------------------------------------
# Output directories
# ------------------------------------------------------------------------------

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/Build/Binaries/Debug")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Build/Binaries/Release")

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/Build/Binaries/Debug")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Build/Binaries/Release")

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/Build/Binaries/Debug")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Build/Binaries/Release")

if(MSVC)
    set(CMAKE_PDB_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}/Build/Intermediate/Debug")
    set(CMAKE_PDB_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/Build/Intermediate/Release")
endif()

# Helpful fallback for single-config generators
if(NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/Build/Binaries")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/Build/Binaries")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/Build/Binaries")
endif()

# ------------------------------------------------------------------------------
# Dependencies
# ------------------------------------------------------------------------------

include(FetchContent)

# GLFW
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

# Assimp
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)

set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_NO_OWN_ZLIB OFF CACHE BOOL "" FORCE)

set(ASSIMP_BUILD_OBJ_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "" FORCE)

set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_NO_EXPORT ON CACHE BOOL "" FORCE)

FetchContent_Declare(
        glfw
        GIT_REPOSITORY  https://github.com/glfw/glfw.git
        GIT_TAG         3.4
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        spdlog
        GIT_REPOSITORY  https://github.com/gabime/spdlog.git
        GIT_TAG         v1.17.0
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        glm
        GIT_REPOSITORY  https://github.com/g-truc/glm.git
        GIT_TAG         1.0.3
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        imgui
        GIT_REPOSITORY  https://github.com/ocornut/imgui.git
        GIT_TAG         v1.91.9b-docking
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        imguizmo
        GIT_REPOSITORY  https://github.com/CedricGuillemet/ImGuizmo.git
        GIT_TAG         master
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        json
        GIT_REPOSITORY  https://github.com/nlohmann/json
        GIT_TAG         v3.12.0
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        assimp
        GIT_REPOSITORY  https://github.com/assimp/assimp.git
        GIT_TAG         v6.0.4
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        imgui_file_dialog
        GIT_REPOSITORY  https://github.com/aiekick/ImGuiFileDialog.git
        GIT_TAG         v0.6.7
)
FetchContent_Declare(
        stb
        GIT_REPOSITORY  https://github.com/nothings/stb.git
        GIT_TAG         master
        GIT_SHALLOW     TRUE
)
FetchContent_Declare(
        entt
        GIT_REPOSITORY  https://github.com/skypjack/entt.git
        GIT_TAG         v4.0.0
        GIT_SHALLOW     TRUE
)

# Jolt Physics
set(JPH_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# Quiet currently does not use LTO. Jolt's default LTO setting
# requires the parent application to use compatible LTO as well.
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)

# Match Quiet's normal C++ RTTI configuration.
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)

# Physics debug rendering will be integrated deliberately later.
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DISTRIBUTION OFF CACHE BOOL "" FORCE)

# Quiet does not use Jolt's internal profiler yet.
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DISTRIBUTION OFF CACHE BOOL "" FORCE)

# Not required by the runtime integration.
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

# Don't let third-party warnings block Quiet builds.
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)

# These are Jolt compute backends, not the regular rigid-body solver.
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)

# Keep floating-point exception handling under Quiet's control.
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        jolt_physics
        GIT_REPOSITORY  https://github.com/jrouwe/JoltPhysics.git
        GIT_TAG         v5.6.0
        GIT_SHALLOW     TRUE
        SOURCE_SUBDIR   Build
)

# miniaudio
set(MINIAUDIO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_INSTALL OFF CACHE BOOL "" FORCE)

# Quiet will add optional DSP/acoustic integrations deliberately.
set(MINIAUDIO_NO_EXTRA_NODES ON CACHE BOOL "" FORCE)

# Initial Quiet audio support targets miniaudio's built-in
# WAV, FLAC and MP3 decoders. Vorbis/Opus can be added later.
set(MINIAUDIO_NO_LIBVORBIS ON CACHE BOOL "" FORCE)
set(MINIAUDIO_NO_LIBOPUS ON CACHE BOOL "" FORCE)

FetchContent_Declare(
        miniaudio
        GIT_REPOSITORY  https://github.com/mackron/miniaudio.git
        GIT_TAG         0.11.25
        GIT_SHALLOW     TRUE
)

# Lua
FetchContent_Declare(
        lua
        URL             https://www.lua.org/ftp/lua-5.4.9.tar.gz
        URL_HASH        SHA256=2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
)

# sol2
set(SOL2_TESTS OFF CACHE BOOL "" FORCE)
set(SOL2_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SOL2_INTEROP_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SOL2_DYNAMIC_LOADING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SOL2_SINGLE OFF CACHE BOOL "" FORCE)
set(SOL2_DOCS OFF CACHE BOOL "" FORCE)
set(SOL2_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        sol2
        GIT_REPOSITORY  https://github.com/ThePhD/sol2.git
        GIT_TAG         v3.5.0
        GIT_SHALLOW     TRUE
)

# meshoptimizer
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(MESHOPT_WERROR OFF CACHE BOOL "" FORCE)
set(MESHOPT_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        meshoptimizer
        GIT_REPOSITORY  https://github.com/zeux/meshoptimizer.git
        GIT_TAG         v1.2
        GIT_SHALLOW     TRUE
)

# Zstandard
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        zstd
        GIT_REPOSITORY  https://github.com/facebook/zstd.git
        GIT_TAG         v1.5.7
        GIT_SHALLOW     TRUE
        SOURCE_SUBDIR   build/cmake
)

block(SCOPE_FOR VARIABLES)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
    set(BUILD_SHARED_LIBS OFF)
    set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
    set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
    set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
            recastnavigation
            GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
            GIT_TAG 6dc1667f580357e8a2154c28b7867bea7e8ad3a7
            GIT_SUBMODULES ""
            EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(recastnavigation)
    include("${CMAKE_CURRENT_LIST_DIR}/Engine/cmake/DetourNavMeshAllocation.cmake")
endblock()

# KTX-Software
if(QUIET_BUILD_COOKER)
    set(KTX_FEATURE_TESTS OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_TOOLS OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_TOOLS_CTS OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_DOC OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_JNI OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_PY OFF CACHE BOOL "" FORCE)
    set(KTX_FEATURE_LOADTEST_APPS OFF CACHE STRING "" FORCE)

    set(LIBKTX_VERSION_FULL ON CACHE BOOL "" FORCE)
    set(LIBKTX_VERSION_READ_ONLY OFF CACHE BOOL "" FORCE)

    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
            ktx
            GIT_REPOSITORY  https://github.com/KhronosGroup/KTX-Software.git
            GIT_TAG         v4.4.2
            GIT_SHALLOW     TRUE
    )

    FetchContent_Populate(
            compressonator
            GIT_REPOSITORY  https://github.com/GPUOpen-Tools/compressonator.git
            GIT_TAG         V4.5.52
            GIT_SHALLOW     TRUE
    )

    # Quiet only needs Compressonator's CPU block codec layer.
    #
    # Do not add Compressonator's own top-level CMake project here:
    # its SDK also brings framework, file-I/O, applications, SIMD
    # build assumptions and other systems that Quiet does not need.
    add_library(
            Quiet_CompressonatorCore
            STATIC
            "${compressonator_SOURCE_DIR}/cmp_core/shaders/bc7_encode_kernel.cpp"
    )

    target_include_directories(
            Quiet_CompressonatorCore
            PUBLIC
            "${compressonator_SOURCE_DIR}/cmp_core/source"

            PRIVATE
            "${compressonator_SOURCE_DIR}/cmp_core/shaders"
    )

    if(MINGW)
        target_compile_options(
                Quiet_CompressonatorCore
                PRIVATE
                    -Wno-unknown-pragmas
                    -msse4.1
                    # Compressonator's BC7 encoder is extremely
                    # compute-heavy. Keep Quiet itself debuggable,
                    # but do not execute the third-party codec at -O0
                    # during Debug cooker builds.
                    $<$<CONFIG:Debug>:-O2>
        )
    endif()
endif()

FetchContent_MakeAvailable(
        glfw
        spdlog
        glm
        imgui
        imguizmo
        json
        assimp
        imgui_file_dialog
        stb
        entt
        miniaudio
        jolt_physics
        lua
        sol2
        meshoptimizer
        zstd
)

if(QUIET_BUILD_COOKER)
    set(BUILD_SHARED_LIBS OFF)

    FetchContent_MakeAvailable(ktx)

    # KTX-Software defines both _DEBUG and DEBUG in Debug builds.
    if(TARGET ktx AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(ktx PRIVATE $<$<CONFIG:Debug>:-UDEBUG>)
    endif()

    unset(BUILD_SHARED_LIBS)
endif()

# Assimp forces the MinGW runtime and winpthread to link statically when
# BUILD_SHARED_LIBS is disabled. Quiet intentionally uses the normal MinGW
# runtime DLLs instead, so remove Assimp's forced static-runtime flags.
#
# Keep -lwinpthread: Assimp requires it for minizip, but without -Bstatic it
# resolves through the normal MinGW runtime configuration.
if(WIN32 AND MINGW AND TARGET assimp)
    get_target_property(QUIET_ASSIMP_INTERFACE_LINK_LIBRARIES assimp INTERFACE_LINK_LIBRARIES)

    if(QUIET_ASSIMP_INTERFACE_LINK_LIBRARIES)
        list(REMOVE_ITEM QUIET_ASSIMP_INTERFACE_LINK_LIBRARIES
                "-static-libgcc"
                "-static-libstdc++"
                "-Wl,-Bstatic"
                "-lstdc++"
        )

        set_property(TARGET assimp PROPERTY INTERFACE_LINK_LIBRARIES "${QUIET_ASSIMP_INTERFACE_LINK_LIBRARIES}")
    endif()
endif()

# Lua ships as portable C sources without a native CMake library target.
# Quiet builds only the embeddable Lua library; lua.c and luac.c are the
# standalone interpreter/compiler frontends and are intentionally excluded.
add_library(Quiet_Lua STATIC
        ${lua_SOURCE_DIR}/src/lapi.c
        ${lua_SOURCE_DIR}/src/lauxlib.c
        ${lua_SOURCE_DIR}/src/lbaselib.c
        ${lua_SOURCE_DIR}/src/lcode.c
        ${lua_SOURCE_DIR}/src/lcorolib.c
        ${lua_SOURCE_DIR}/src/lctype.c
        ${lua_SOURCE_DIR}/src/ldblib.c
        ${lua_SOURCE_DIR}/src/ldebug.c
        ${lua_SOURCE_DIR}/src/ldo.c
        ${lua_SOURCE_DIR}/src/ldump.c
        ${lua_SOURCE_DIR}/src/lfunc.c
        ${lua_SOURCE_DIR}/src/lgc.c
        ${lua_SOURCE_DIR}/src/linit.c
        ${lua_SOURCE_DIR}/src/liolib.c
        ${lua_SOURCE_DIR}/src/llex.c
        ${lua_SOURCE_DIR}/src/lmathlib.c
        ${lua_SOURCE_DIR}/src/lmem.c
        ${lua_SOURCE_DIR}/src/loadlib.c
        ${lua_SOURCE_DIR}/src/lobject.c
        ${lua_SOURCE_DIR}/src/lopcodes.c
        ${lua_SOURCE_DIR}/src/loslib.c
        ${lua_SOURCE_DIR}/src/lparser.c
        ${lua_SOURCE_DIR}/src/lstate.c
        ${lua_SOURCE_DIR}/src/lstring.c
        ${lua_SOURCE_DIR}/src/lstrlib.c
        ${lua_SOURCE_DIR}/src/ltable.c
        ${lua_SOURCE_DIR}/src/ltablib.c
        ${lua_SOURCE_DIR}/src/ltm.c
        ${lua_SOURCE_DIR}/src/lundump.c
        ${lua_SOURCE_DIR}/src/lutf8lib.c
        ${lua_SOURCE_DIR}/src/lvm.c
        ${lua_SOURCE_DIR}/src/lzio.c
)

target_include_directories(Quiet_Lua PUBLIC ${lua_SOURCE_DIR}/src)

if(WIN32)
    target_compile_definitions(Quiet_Lua PRIVATE LUA_USE_WINDOWS)
elseif(APPLE)
    target_compile_definitions(Quiet_Lua PRIVATE LUA_USE_MACOSX)
elseif(UNIX)
    target_compile_definitions(Quiet_Lua PRIVATE LUA_USE_LINUX)
    target_link_libraries(Quiet_Lua PRIVATE ${CMAKE_DL_LIBS} m)
endif()

add_library(Quiet::Lua ALIAS Quiet_Lua)

find_package(Vulkan REQUIRED)

# ------------------------------------------------------------------------------
# Shared paths / helpers
# ------------------------------------------------------------------------------
set(QUIET_ENGINE_RESOURCES_DIR      "${CMAKE_SOURCE_DIR}/Engine/Resources")
set(QUIET_ENGINE_FONTS_DIR          "${QUIET_ENGINE_RESOURCES_DIR}/Fonts")
set(QUIET_ENGINE_TEXTURES_DIR       "${QUIET_ENGINE_RESOURCES_DIR}/Textures")
set(QUIET_ENGINE_SHADER_SOURCE_DIR  "${QUIET_ENGINE_RESOURCES_DIR}/Shaders")

function(quiet_copy_engine_resources target_name)
    if(NOT TARGET ${target_name})
        return()
    endif()

    if(EXISTS "${QUIET_ENGINE_FONTS_DIR}")
        add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/Resources/Fonts"
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${QUIET_ENGINE_FONTS_DIR}"
                "$<TARGET_FILE_DIR:${target_name}>/Resources/Fonts"
                COMMENT "Copying engine fonts for ${target_name}"
        )
    endif()

    if(EXISTS "${QUIET_ENGINE_TEXTURES_DIR}")
        add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/Resources/Textures"
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${QUIET_ENGINE_TEXTURES_DIR}"
                "$<TARGET_FILE_DIR:${target_name}>/Resources/Textures"
                COMMENT "Copying engine textures for ${target_name}"
        )
    endif()
endfunction()

# ------------------------------------------------------------------------------
# Subdirectories
# ------------------------------------------------------------------------------

add_subdirectory(Engine)

if(QUIET_BUILD_COOKER)
    add_subdirectory(Cooker)
endif()

if(QUIET_BUILD_LAUNCHER)
    add_subdirectory(Launcher)
endif()

if(QUIET_BUILD_SANDBOX)
    add_subdirectory(Sandbox)
endif()

if(QUIET_BUILD_EDITOR)
    add_subdirectory(Editor)
endif()


# ------------------------------------------------------------------------------
# Shader compilation
# ------------------------------------------------------------------------------
set(QUIET_SHADER_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/Build/Binaries/$<CONFIG>/Resources/Shaders")

file(GLOB QUIET_SHADER_SOURCES CONFIGURE_DEPENDS
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.vert"
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.frag"
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.comp"
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.geom"
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.tesc"
        "${QUIET_ENGINE_SHADER_SOURCE_DIR}/*.tese"
)

set(QUIET_SHADER_OUTPUTS)

foreach(SHADER ${QUIET_SHADER_SOURCES})
    get_filename_component(SHADER_NAME "${SHADER}" NAME)
    set(SHADER_OUTPUT "${QUIET_SHADER_OUTPUT_DIR}/${SHADER_NAME}.spv")

    add_custom_command(
            OUTPUT "${SHADER_OUTPUT}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${QUIET_SHADER_OUTPUT_DIR}"
            COMMAND "${Vulkan_GLSLC_EXECUTABLE}" "${SHADER}" -o "${SHADER_OUTPUT}"
            DEPENDS "${SHADER}"
            VERBATIM
    )

    list(APPEND QUIET_SHADER_OUTPUTS "${SHADER_OUTPUT}")
endforeach()

add_custom_target(Quiet_Shaders ALL DEPENDS ${QUIET_SHADER_OUTPUTS})

if(TARGET Quiet_Sandbox)
    add_dependencies(Quiet_Sandbox Quiet_Shaders)
endif()

if(TARGET Quiet_Editor)
    add_dependencies(Quiet_Editor Quiet_Shaders)
endif()

if(TARGET Quiet_Launcher AND TARGET Quiet_Editor)
    add_dependencies(Quiet_Launcher Quiet_Editor)
endif()