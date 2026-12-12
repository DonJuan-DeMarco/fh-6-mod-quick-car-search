cmake_minimum_required(VERSION 3.24)
project(fh6_quicksearch_dll LANGUAGES C CXX)

# In-game version of FH6 Quick Search: a version.dll proxy that draws the
# search inside the game's frame. Windows x64 only (the search test builds anywhere).

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redistributable needed

include(FetchContent)
# Pinned versions. SOURCE_SUBDIR points nowhere so only the sources are
# downloaded; we compile what we need ourselves. Offline builds can pass
# -DFETCHCONTENT_SOURCE_DIR_IMGUI=... (and _MINHOOK, _JSON).
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.91.9
                     GIT_SHALLOW TRUE SOURCE_SUBDIR none)
FetchContent_Declare(minhook GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git GIT_TAG v1.3.4
                     GIT_SHALLOW TRUE SOURCE_SUBDIR none)
FetchContent_Declare(json GIT_REPOSITORY https://github.com/nlohmann/json.git GIT_TAG v3.11.3
                     GIT_SHALLOW TRUE SOURCE_SUBDIR none)
FetchContent_MakeAvailable(json)

# ---- search test (any platform)
add_executable(search_test tests/search_test.cpp src/search.cpp)
target_include_directories(search_test PRIVATE ${json_SOURCE_DIR}/include)
enable_testing()
add_test(NAME search_matches_python
         COMMAND search_test ${CMAKE_CURRENT_SOURCE_DIR}/../data/cars.json
                             ${CMAKE_CURRENT_SOURCE_DIR}/tests/expected_rankings.json)

# ---- jump-to-car test (any platform): same fixtures and simulations as quicksearch/jump.py
add_executable(jump_test tests/jump_test.cpp src/jump.cpp src/search.cpp)
target_include_directories(jump_test PRIVATE ${json_SOURCE_DIR}/include)
add_test(NAME jump_matches_python COMMAND jump_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/expected_jump.json)

# ---- card pictures test (any platform): boxes, car names and pixels on the My Cars fixture
add_executable(view_test tests/view_test.cpp src/view.cpp src/jump.cpp src/search.cpp)
target_include_directories(view_test PRIVATE ${json_SOURCE_DIR}/include)
add_test(NAME view_cards COMMAND view_test ${CMAKE_CURRENT_SOURCE_DIR}/../data/cars.json
                                 ${CMAKE_CURRENT_SOURCE_DIR}/../tests/fixtures_mycars_winocr_lines.json)

if(NOT WIN32)
  return()
endif()

FetchContent_MakeAvailable(imgui minhook)

add_library(quicksearch_dll SHARED
  src/main.cpp src/proxy.cpp src/input.cpp src/gameinput.cpp src/winkeys.cpp src/dinput.cpp src/app.cpp src/overlay.cpp src/search.cpp src/jump.cpp
  src/live_jump.cpp src/ocr.cpp src/view.cpp src/screen_view.cpp
  src/version.def
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
  ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c
  ${minhook_SOURCE_DIR}/src/trampoline.c ${minhook_SOURCE_DIR}/src/hde/hde64.c)
set_target_properties(quicksearch_dll PROPERTIES OUTPUT_NAME version PREFIX "")
# C++/WinRT (Windows OCR in ocr.cpp) needs C++20 coroutines.
set_target_properties(quicksearch_dll PROPERTIES CXX_STANDARD 20)
# Build id in the log's first line, so we can tell which build a log came from.
set(QS_VERSION_BASE "0.2.1")
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE QS_GIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT QS_GIT)
  set(QS_GIT "unknown")
endif()
target_compile_definitions(quicksearch_dll PRIVATE QS_VERSION="${QS_VERSION_BASE}+${QS_GIT}")
target_include_directories(quicksearch_dll PRIVATE
  ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${minhook_SOURCE_DIR}/include ${json_SOURCE_DIR}/include)
target_compile_definitions(quicksearch_dll PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE
                           IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS
                           IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
# d3d12/dxgi are loaded at run time, but the ImGui DX12 backend calls
# D3D12SerializeRootSignature, and d3dcompiler for its shaders.
target_link_libraries(quicksearch_dll PRIVATE d3dcompiler dxguid)
if(MSVC)
  target_compile_options(quicksearch_dll PRIVATE /W3 /utf-8)
  target_link_libraries(quicksearch_dll PRIVATE windowsapp)   # WinRT activation for Windows.Media.Ocr
else()
  target_link_options(quicksearch_dll PRIVATE -static -static-libgcc -static-libstdc++)
  set_source_files_properties(${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/mingw_compat.h")
endif()

# Next to the DLL: the quicksearch folder with the car list, as in the release zip.
add_custom_command(TARGET quicksearch_dll POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:quicksearch_dll>/quicksearch
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/../data/cars.json
          $<TARGET_FILE_DIR:quicksearch_dll>/quicksearch/cars.json
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/config.example.json
          $<TARGET_FILE_DIR:quicksearch_dll>/quicksearch/config.example.json)

# Loads the built DLL like the game would and drives it with a test swap chain.
add_executable(smoke_test tests/smoke_test.cpp)
target_compile_definitions(smoke_test PRIVATE UNICODE _UNICODE NOMINMAX QS_VERSION_BASE="${QS_VERSION_BASE}")
target_link_libraries(smoke_test PRIVATE d3d12 dxgi dxguid)
if(NOT MSVC)
  target_link_options(smoke_test PRIVATE -municode -static)
endif()
add_test(NAME dll_smoke COMMAND smoke_test $<TARGET_FILE_DIR:quicksearch_dll>)
