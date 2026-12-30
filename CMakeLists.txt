cmake_minimum_required(VERSION 3.20)
project(corpus_analyzer VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (MSVC)
    add_compile_options(/utf-8) # UI strings are UTF-8 (Portuguese accents)
endif()

include(FetchContent)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

FetchContent_Declare(
    miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 3.0.2
)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(miniz)

FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
)
FetchContent_MakeAvailable(Catch2)

FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glfw)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.8
)
FetchContent_MakeAvailable(imgui)

add_library(corpus_core STATIC
    src/app_paths.cpp
    src/cli.cpp
    src/txt_extractor.cpp
    src/epub_extractor.cpp
    src/pdf_extractor.cpp
    src/extractor.cpp
    src/word_list.cpp
    src/linguistics.cpp
    src/vocab_store.cpp
    src/tts.cpp
    src/analyzer.cpp
    src/markdown_writer.cpp
)

target_include_directories(corpus_core PUBLIC include)
target_link_libraries(corpus_core PUBLIC miniz)
if (WIN32)
    target_link_libraries(corpus_core PUBLIC shell32)
endif()

if (MSVC)
    target_compile_options(corpus_core PRIVATE /W4)
else()
    target_compile_options(corpus_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(corpus-analyzer src/main.cpp)
target_link_libraries(corpus-analyzer PRIVATE corpus_core)
if (MINGW)
    target_link_options(corpus-analyzer PRIVATE -static)
endif()

add_executable(corpus-analyzer-gui
    src/gui_main.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(corpus-analyzer-gui PRIVATE
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${imgui_SOURCE_DIR}/misc/cpp
)
target_link_libraries(corpus-analyzer-gui PRIVATE
    corpus_core
    glfw
    opengl32
)
if (WIN32)
    target_link_libraries(corpus-analyzer-gui PRIVATE comdlg32 gdi32)
endif()
if (MINGW)
    target_link_options(corpus-analyzer-gui PRIVATE -static -mwindows)
endif()

enable_testing()
add_executable(corpus_tests tests/test_analyzer.cpp)
target_link_libraries(corpus_tests PRIVATE corpus_core Catch2::Catch2WithMain)
if (MINGW)
    target_link_options(corpus_tests PRIVATE -static)
endif()

include(CTest)
add_test(NAME corpus_unit_tests COMMAND corpus_tests)
