set(miniz_root "${CMAKE_SOURCE_DIR}/third_party/OpenGothic/lib/miniz")
add_library(miniz STATIC "${miniz_root}/miniz.c")
target_include_directories(miniz PUBLIC "${miniz_root}")
target_compile_definitions(miniz PUBLIC MINIZ_NO_STDIO)
