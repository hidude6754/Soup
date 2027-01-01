cmake_minimum_required(VERSION 3.20)
project(Soup LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(SOUP_TEST "Build with the scripted UI test hook" OFF)

if(MINGW)
  # GCC links its own manifest into every program, which clashes with ours. Give it an empty one to find first.
  file(WRITE ${CMAKE_BINARY_DIR}/nomanifest/empty.cpp "")
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -c ${CMAKE_BINARY_DIR}/nomanifest/empty.cpp -o ${CMAKE_BINARY_DIR}/nomanifest/default-manifest.o)
  add_link_options(-B${CMAKE_BINARY_DIR}/nomanifest/)
endif()

set(IG third_party/imgui)
add_library(imgui STATIC ${IG}/imgui.cpp ${IG}/imgui_draw.cpp ${IG}/imgui_tables.cpp ${IG}/imgui_widgets.cpp
  ${IG}/imgui_impl_win32.cpp ${IG}/imgui_impl_dx11.cpp ${IG}/imgui_stdlib.cpp)
target_include_directories(imgui PUBLIC ${IG})
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000C)

add_executable(Soup WIN32 src/main.cpp src/ui.cpp src/common.cpp src/net.cpp src/sources.cpp src/gfx.cpp
  src/video.cpp src/engine.cpp src/library.cpp res/app.rc)
target_link_libraries(Soup PRIVATE imgui d3d11 dxgi d3dcompiler_47 dxguid mfplat mfuuid mf winhttp windowscodecs
  dwmapi ole32 oleaut32 uuid shell32 shlwapi gdi32 user32 advapi32 wtsapi32 imm32)
if(MINGW)
  target_compile_options(Soup PRIVATE -Wall -Wno-unknown-pragmas -Wno-missing-field-initializers)
  target_link_options(Soup PRIVATE -municode -static -s)
endif()
if(SOUP_TEST)
  target_compile_definitions(Soup PRIVATE SOUP_TEST)
endif()
target_include_directories(Soup PRIVATE src)

# Installer: SoupSetup.exe carries Soup.exe and Uninstall.exe inside it.
add_executable(Uninstall WIN32 src/setup.cpp res/setup.rc)
target_compile_definitions(Uninstall PRIVATE SOUP_UNINSTALL)
add_executable(SoupSetup WIN32 src/setup.cpp res/setup_payload.rc)
set_source_files_properties(res/setup_payload.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_BINARY_DIR}/Soup.exe;${CMAKE_BINARY_DIR}/Uninstall.exe;${CMAKE_SOURCE_DIR}/res/setup.rc")
add_dependencies(SoupSetup Soup Uninstall)
foreach(t Uninstall SoupSetup)
  target_include_directories(${t} PRIVATE src res ${CMAKE_BINARY_DIR})
  target_link_libraries(${t} PRIVATE imgui d3d11 dxgi d3dcompiler_47 dxguid dwmapi ole32 uuid shell32 shlwapi gdi32 user32 advapi32 imm32)
  if(MINGW)
    target_compile_options(${t} PRIVATE -Wall -Wno-missing-field-initializers)
    target_link_options(${t} PRIVATE -municode -static -s)
  endif()
endforeach()
