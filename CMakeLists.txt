cmake_minimum_required(VERSION 3.20)
project(RzLite CXX RC)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # single self-contained exe
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/W4 /permissive- /utf-8 /guard:cf $<$<CONFIG:Release>:/O1> $<$<CONFIG:Release>:/GL>)
add_link_options($<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF,ICF>)

add_library(core STATIC src/hid.cpp src/model.cpp src/session.cpp src/effects.cpp src/synapse.cpp src/api.cpp src/mcp.cpp src/batterylog.cpp)
target_link_libraries(core PUBLIC hid setupapi ole32 cfgmgr32 advapi32)

if(EXISTS "${CMAKE_SOURCE_DIR}/src/ui.cpp")
  add_executable(RzLite WIN32 src/main.cpp src/engine.cpp src/games.cpp src/activity.cpp src/ui.cpp res/app.rc)
  set_target_properties(RzLite PROPERTIES LINK_FLAGS "/MANIFEST:NO")
  target_link_libraries(RzLite core gdiplus comctl32 comdlg32 dwmapi uxtheme shell32 user32 gdi32 advapi32)
endif()

add_executable(rzctl tools/rzctl.cpp)
target_link_libraries(rzctl core)

enable_testing()
add_executable(rzlite_tests tests/tests.cpp)
target_link_libraries(rzlite_tests core)
add_test(NAME core COMMAND rzlite_tests)
add_executable(synimport tools/synimport.cpp)
target_link_libraries(synimport core)
set_source_files_properties(src/ui.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2>")   # preview pixel loops
