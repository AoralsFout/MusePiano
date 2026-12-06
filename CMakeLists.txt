cmake_minimum_required(VERSION 3.22)
project(MusePiano VERSION 1.2.0 LANGUAGES CXX RC)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "请使用 Visual Studio x64 工具链")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/W4>)

set(winui_dir "${CMAKE_CURRENT_BINARY_DIR}/winui")
set(winui_prepare "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare-winui.ps1")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${winui_prepare}")
if(NOT EXISTS "${winui_dir}/packages.cmake"
   OR NOT EXISTS "${winui_dir}/projection/winrt/Microsoft.UI.Xaml.h"
   OR NOT EXISTS "${winui_dir}/runtime/resources.pri"
   OR "${winui_prepare}" IS_NEWER_THAN "${winui_dir}/packages.cmake")
  execute_process(
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass -File "${winui_prepare}" "${winui_dir}"
    COMMAND_ERROR_IS_FATAL ANY
  )
endif()
include("${winui_dir}/packages.cmake")

add_library(piano STATIC src/model.cpp src/audio.cpp src/render.cpp)
target_include_directories(piano PUBLIC src)
target_link_libraries(piano PUBLIC d2d1 dwrite windowscodecs ole32 uuid mmdevapi avrt user32 gdi32 shell32)
add_library(piano_app STATIC src/app.cpp src/settings.cpp src/shell_ui.cpp)
target_include_directories(piano_app SYSTEM PRIVATE
  "${winui_dir}/projection" "${WINUI_EXPERIENCES}/include")
target_compile_options(piano_app PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/bigobj>)
target_link_libraries(piano_app PUBLIC piano comctl32 shcore PRIVATE dwmapi windowsapp
  "${WINUI_FOUNDATION}/lib/native/x64/Microsoft.WindowsAppRuntime.lib"
  "${WINUI_EXPERIENCES}/lib/native/x64/Microsoft.UI.Dispatching.lib")
add_executable(MusePiano WIN32 src/main.cpp src/app.rc)
target_link_libraries(MusePiano PRIVATE piano_app)
target_link_options(MusePiano PRIVATE "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")
target_sources(MusePiano PRIVATE "${winui_dir}/WinUI.manifest")
add_custom_target(winui_runtime ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${winui_dir}/runtime" "$<TARGET_FILE_DIR:MusePiano>"
  VERBATIM)
add_dependencies(MusePiano winui_runtime)
include(CTest)
if(BUILD_TESTING)
  add_executable(piano_checks tests/checks.cpp)
  target_link_libraries(piano_checks PRIVATE piano)
  add_test(NAME piano_checks COMMAND piano_checks)
  add_executable(desktop_checks tests/desktop.cpp)
  target_link_libraries(desktop_checks PRIVATE piano_app psapi winmm oleaut32)
  target_sources(desktop_checks PRIVATE "${winui_dir}/WinUI.manifest")
  add_dependencies(desktop_checks winui_runtime)
  add_test(NAME desktop_checks COMMAND desktop_checks $<TARGET_FILE:MusePiano>)
  set_tests_properties(desktop_checks PROPERTIES TIMEOUT 45)
endif()
install(TARGETS MusePiano RUNTIME DESTINATION .)
install(DIRECTORY "${winui_dir}/runtime/" DESTINATION .)
install(FILES README.md LICENSE DESTINATION .)
install(DIRECTORY docs/ DESTINATION docs)
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_FILE_NAME MusePiano-Windows-x64)
include(CPack)
