add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE g3tools g3soft)
target_compile_options(test_core PRIVATE ${G3DS_WARNINGS})
add_test(NAME core COMMAND test_core ${CMAKE_CURRENT_BINARY_DIR})

# Ogg Vorbis / RIFF detection, decoding and the voice/music bakers (small fixture: tests/ogg_tone.oga).
add_executable(test_audio_bake test_audio_bake.cpp)
target_link_libraries(test_audio_bake PRIVATE g3tools)
target_compile_definitions(test_audio_bake PRIVATE G3DS_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(test_audio_bake PRIVATE ${G3DS_WARNINGS})
add_test(NAME audio_bake COMMAND test_audio_bake ${CMAKE_CURRENT_BINARY_DIR})

# Credits STXT / video SRT raw entries, credit FNT files and media textures (synthetic fixtures).
add_executable(test_media_bake test_media_bake.cpp)
target_link_libraries(test_media_bake PRIVATE g3tools)
target_compile_options(test_media_bake PRIVATE ${G3DS_WARNINGS})
add_test(NAME media_bake COMMAND test_media_bake ${CMAKE_CURRENT_BINARY_DIR})

add_executable(test_script test_script.cpp)
target_link_libraries(test_script PRIVATE g3tools)
target_compile_options(test_script PRIVATE ${G3DS_WARNINGS})
if (G3DS_WITH_ZENKIT)
    target_compile_definitions(test_script PRIVATE G3DS_WITH_ZENKIT=1)
endif ()
add_test(NAME script COMMAND test_script ${CMAKE_CURRENT_BINARY_DIR})

if (TARGET test_og_script)
    add_test(NAME opengothic_script COMMAND test_og_script)
endif ()

if (TARGET g3ds-og-host)
    # Skips (exit 0 with SKIP line) when Gothic data is not installed.
    add_test(NAME opengothic_host COMMAND g3ds-og-host --out ${CMAKE_CURRENT_BINARY_DIR}/og_world.png)
endif ()

if (TARGET test_og_backend)
    add_test(NAME opengothic_backend COMMAND test_og_backend ${CMAKE_CURRENT_BINARY_DIR}/og_backend.png
             -g ${CMAKE_CURRENT_BINARY_DIR}/og_pakvfs_root)
endif ()

if (TARGET test_og_pica)
    add_test(NAME opengothic_pica COMMAND test_og_pica)
endif ()

# The console backend (platform/3ds/gfx_c3d.cpp) against a stand-in for libctru
# and citro3d that checks which buffer and which memory the GPU owns when.
add_executable(test_frames test_frames.cpp mock3ds/mock3ds.cpp ${CMAKE_SOURCE_DIR}/platform/3ds/gfx_c3d.cpp)
target_include_directories(test_frames PRIVATE mock3ds ${CMAKE_SOURCE_DIR}/platform/3ds)
target_link_libraries(test_frames PRIVATE g3tools g3engine)
target_compile_options(test_frames PRIVATE ${G3DS_WARNINGS})
add_test(NAME frames COMMAND test_frames ${CMAKE_CURRENT_BINARY_DIR})

# A real data.pak through the console's graphics code (not a test: run it by hand, see pica_replay.cpp).
add_executable(pica_replay pica_replay.cpp mock3ds/mock3ds.cpp ${CMAKE_SOURCE_DIR}/platform/3ds/gfx_c3d.cpp)
target_include_directories(pica_replay PRIVATE mock3ds ${CMAKE_SOURCE_DIR}/platform/3ds)
target_link_libraries(pica_replay PRIVATE g3tools g3engine)
target_compile_options(pica_replay PRIVATE ${G3DS_WARNINGS})

# Full chain through the command-line tools: bake -> data.pak -> runtime -> frame.
add_test(NAME e2e_synth
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/e2e.sh synth $<TARGET_FILE:g3ds-bake> $<TARGET_FILE:g3ds-host>
                 ${CMAKE_CURRENT_BINARY_DIR}/e2e_synth)

if (G3DS_WITH_ZENKIT)
    # Writes two small worlds in ZenGin's own formats (.ZEN, .MSH, .MRM, .MDH,
    # .MDM, .MDL, -C.TEX) and checks that the importer reads them back correctly.
    add_executable(test_zen test_zen.cpp)
    set_target_properties(test_zen PROPERTIES CXX_STANDARD 20)
    target_link_libraries(test_zen PRIVATE g3tools zenkit)
    target_include_directories(test_zen SYSTEM PRIVATE $<TARGET_PROPERTY:zenkit,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_options(test_zen PRIVATE ${G3DS_WARNINGS})
    # ZenKit's checkout carries a few genuine game files for its own tests; the
    # importer is run on them too. They are read in place, never copied here.
    add_test(NAME zen_import COMMAND test_zen ${CMAKE_CURRENT_BINARY_DIR}/zen_fixture ${zenkit_SOURCE_DIR}/tests/samples)

    add_test(NAME e2e_zen
             COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/e2e.sh zen $<TARGET_FILE:g3ds-bake> $<TARGET_FILE:g3ds-host>
                     ${CMAKE_CURRENT_BINARY_DIR}/e2e_zen ${CMAKE_CURRENT_BINARY_DIR}/zen_fixture)
    set_tests_properties(e2e_zen PROPERTIES DEPENDS zen_import)
endif ()

# The interface's language table against the texts the code holds (lang.h): a text
# without a translation, a key twice, a lost %-conversion. No build of the game
# needed: it reads engine/ itself.
find_package(Python3 COMPONENTS Interpreter QUIET)
if (Python3_Interpreter_FOUND)
    add_test(NAME language_table
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/check_lang.py ${CMAKE_SOURCE_DIR})
endif ()
