# Host build of the OpenGothic logic core.
#
# Upstream sources are copied out-of-tree into the build directory at configure
# time, then files from port/overlay replace matching upstream paths. Nothing
# under third_party/OpenGothic is modified.
set(OG_UPSTREAM "${CMAKE_SOURCE_DIR}/third_party/OpenGothic")
set(OG_OVERLAY  "${CMAKE_SOURCE_DIR}/port/overlay")
set(OG_SRC      "${CMAKE_CURRENT_BINARY_DIR}/upstream")

if (NOT EXISTS "${OG_UPSTREAM}/common/game/gamescript.cpp")
    message(FATAL_ERROR "OpenGothic submodule is not initialized at ${OG_UPSTREAM}")
endif ()

file(REMOVE_RECURSE "${OG_SRC}")
file(MAKE_DIRECTORY "${OG_SRC}")
file(COPY "${OG_UPSTREAM}/common" DESTINATION "${OG_SRC}")

if (EXISTS "${OG_OVERLAY}")
    file(GLOB_RECURSE OG_OVERLAY_FILES RELATIVE "${OG_OVERLAY}" "${OG_OVERLAY}/*")
    foreach (rel IN LISTS OG_OVERLAY_FILES)
        if (rel STREQUAL "README.md")
            continue()
        endif ()
        if (IS_DIRECTORY "${OG_OVERLAY}/${rel}")
            continue()
        endif ()
        get_filename_component(rel_dir "${rel}" DIRECTORY)
        file(MAKE_DIRECTORY "${OG_SRC}/${rel_dir}")
        configure_file("${OG_OVERLAY}/${rel}" "${OG_SRC}/${rel}" COPYONLY)
    endforeach ()
endif ()

# Upstream libraries used directly (no edits): Bullet3, dmusic, miniz.
set(DM_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(DM_ENABLE_ASAN OFF CACHE BOOL "" FORCE)
set(DM_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${OG_UPSTREAM}/lib/dmusic" "${CMAKE_CURRENT_BINARY_DIR}/dmusic" EXCLUDE_FROM_ALL)

set(BULLET2_MULTITHREADING ON CACHE BOOL "" FORCE)
set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE)
set(USE_GRAPHICAL_BENCHMARK OFF CACHE BOOL "" FORCE)
set(BUILD_BULLET2_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_OPENGL3_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_CPU_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_BULLET3 OFF CACHE BOOL "" FORCE)
add_subdirectory("${OG_UPSTREAM}/lib/bullet3" "${CMAKE_CURRENT_BINARY_DIR}/bullet3" EXCLUDE_FROM_ALL)

add_library(og_miniz STATIC "${OG_UPSTREAM}/lib/miniz/miniz.c")
target_include_directories(og_miniz PUBLIC "${OG_UPSTREAM}/lib/miniz")
target_compile_definitions(og_miniz PUBLIC MINIZ_NO_STDIO)

# Upstream logic is compiled as it is; the only exception is instancestorage.cpp,
# replaced below by the port's synchronous-upload copy for the CPU Tempest adapter.
file(GLOB_RECURSE OG_SOURCES "${OG_SRC}/common/*.cpp")
list(FILTER OG_SOURCES EXCLUDE REGEX "/graphics/instancestorage\\.cpp$")
list(FILTER OG_SOURCES EXCLUDE REGEX "/world/world\\.cpp$")

add_library(g3og STATIC
    ${OG_SOURCES}
    src/og_script.cpp)
set_target_properties(g3og PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(g3og
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${OG_SRC}/common"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/compat"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/game"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine/include"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/bullet3/src"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/miniz"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/rapidjson/include"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/TinySoundFont"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/edd-dbg/include"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/dmusic/include"
            "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/dmusic/src")
target_compile_definitions(g3og PRIVATE _USE_MATH_DEFINES DM_STATIC=1 MINIZ_NO_STDIO)
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(g3og PRIVATE -Wall -Wextra -include stdexcept)
elseif (MSVC)
    target_compile_options(g3og PRIVATE /FI stdexcept)
endif ()
target_link_libraries(g3og PUBLIC zenkit dmusic og_miniz BulletDynamics BulletCollision LinearMath)

set(TEMPEST_ENGINE "${OG_UPSTREAM}/lib/Tempest/Engine")
set(TEMPEST_PURE_SOURCES
    "${TEMPEST_ENGINE}/math/matrix.cpp"
    "${TEMPEST_ENGINE}/utility/dir.cpp"
    "${TEMPEST_ENGINE}/utility/textcodec.cpp"
    "${TEMPEST_ENGINE}/io/idevice.cpp"
    "${TEMPEST_ENGINE}/io/odevice.cpp"
    "${TEMPEST_ENGINE}/io/memreader.cpp"
    "${TEMPEST_ENGINE}/io/memwriter.cpp"
    "${TEMPEST_ENGINE}/io/rfile.cpp"
    "${TEMPEST_ENGINE}/io/wfile.cpp"
    "${TEMPEST_ENGINE}/exceptions/exception.cpp"
    "${TEMPEST_ENGINE}/gapi/abstractgraphicsapi.cpp"
    "${TEMPEST_ENGINE}/graphics/shader.cpp"
    "${TEMPEST_ENGINE}/graphics/texture2d.cpp"
    "${TEMPEST_ENGINE}/graphics/attachment.cpp"
    "${TEMPEST_ENGINE}/graphics/commandbuffer.cpp"
    "${TEMPEST_ENGINE}/graphics/videobuffer.cpp"
    "${TEMPEST_ENGINE}/graphics/descriptorarray.cpp"
    "${TEMPEST_ENGINE}/graphics/fence.cpp"
    "${TEMPEST_ENGINE}/graphics/renderpipeline.cpp"
    "${TEMPEST_ENGINE}/graphics/computepipeline.cpp"
    "${TEMPEST_ENGINE}/graphics/swapchain.cpp"
    "${TEMPEST_ENGINE}/graphics/accelerationstructure.cpp"
    "${TEMPEST_ENGINE}/graphics/encoder.cpp")

add_library(g3og_port OBJECT
    src/tempest_headless.cpp
    src/tempest_port_backend.cpp
    src/pak_vfs.cpp
    src/baked_world.cpp
    src/baked_model.cpp
    src/og_runtime.cpp
    src/og_world.cpp
    src/og_collision.cpp
    src/og_vob_collision.cpp
    src/og_loadstats.cpp
    src/og_terrain.cpp
    src/og_ui.cpp
    src/og_instancestorage.cpp
    src/og_presenter.cpp
    src/og_legacy.cpp
    ${TEMPEST_PURE_SOURCES})
set_target_properties(g3og_port PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(g3og_port PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/compat"
    "${OG_SRC}/common"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/game"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine/include"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/bullet3/src"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/miniz"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/rapidjson/include"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/TinySoundFont"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/dmusic/include"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/dmusic/src"
    "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/edd-dbg/include"
    "${CMAKE_SOURCE_DIR}/third_party/stb"
    "${CMAKE_SOURCE_DIR}/third_party/rg_etc1"
    "${CMAKE_SOURCE_DIR}/engine"
    "${CMAKE_SOURCE_DIR}/platform/host"
    "${CMAKE_SOURCE_DIR}/core/include")
target_link_libraries(g3og_port PUBLIC g3og g3soft rg_etc1)
if (WIN32)
    target_link_libraries(g3og_port PUBLIC shlwapi)
endif ()
target_compile_definitions(g3og_port PUBLIC _USE_MATH_DEFINES DM_STATIC=1 MINIZ_NO_STDIO)
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(g3og_port PRIVATE -Wall -Wextra -include stdexcept)
elseif (MSVC)
    target_compile_options(g3og_port PRIVATE /FI stdexcept)
endif ()

add_executable(g3ds-og-host host_main.cpp)
add_executable(g3ds-og-vbt bake_vob_tree.cpp)
target_compile_features(g3ds-og-vbt PRIVATE cxx_std_20)
target_link_libraries(g3ds-og-vbt PRIVATE zenkit og_miniz)
set_target_properties(g3ds-og-host PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_link_libraries(g3ds-og-host PRIVATE g3og_port)

add_executable(g3ds-og-pack tools/pak_pack.cpp)
set_target_properties(g3ds-og-pack PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(g3ds-og-pack PRIVATE "${CMAKE_SOURCE_DIR}/core/include")

if (G3DS_BUILD_TESTS)
    add_executable(test_og_script test_og_script.cpp)
    set_target_properties(test_og_script PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_link_libraries(test_og_script PRIVATE g3og)
    target_compile_options(test_og_script PRIVATE -Wall -Wextra)

    add_executable(test_og_backend
        test_og_backend.cpp
        "${CMAKE_SOURCE_DIR}/tools/bake/daedalus.cpp"
        "${CMAKE_SOURCE_DIR}/tools/bake/script_bake.cpp")
    set_target_properties(test_og_backend PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_include_directories(test_og_backend PRIVATE
        "${CMAKE_SOURCE_DIR}/tools/bake"
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}/core/include")
    target_link_libraries(test_og_backend PRIVATE g3og_port)
    target_compile_options(test_og_backend PRIVATE -Wall -Wextra)

    # Same Tempest adapter, but linked against the console PICA backend and
    # the mock3ds stand-in instead of the host gfx_soft rasterizer.
    add_executable(test_og_pica
        test_og_pica.cpp
        src/tempest_headless.cpp
        src/tempest_port_backend.cpp
        ${TEMPEST_PURE_SOURCES}
        "${CMAKE_SOURCE_DIR}/platform/3ds/gfx_c3d.cpp"
        "${CMAKE_SOURCE_DIR}/tests/mock3ds/mock3ds.cpp"
        "${CMAKE_SOURCE_DIR}/engine/trace.cpp")
    set_target_properties(test_og_pica PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_include_directories(test_og_pica PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/compat"
        "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine/include"
        "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/Tempest/Engine"
        "${CMAKE_SOURCE_DIR}/third_party/stb"
        "${CMAKE_SOURCE_DIR}/third_party/rg_etc1"
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}/core/include"
        "${CMAKE_SOURCE_DIR}/platform/3ds"
        "${CMAKE_SOURCE_DIR}/tests/mock3ds")
    target_compile_definitions(test_og_pica PRIVATE _USE_MATH_DEFINES)
    target_compile_options(test_og_pica PRIVATE -Wall -Wextra)
    target_link_libraries(test_og_pica PRIVATE rg_etc1)
    if (WIN32)
        target_link_libraries(test_og_pica PRIVATE shlwapi)
    endif ()
endif ()
