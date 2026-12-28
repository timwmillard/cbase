cmake_minimum_required(VERSION 3.15)

# A release passes the tag's version, e.g. -DAPP_VERSION=1.2.0.
set(APP_VERSION "0.0.0" CACHE STRING "App version")
# basevis is a set of small apps, each visualising one part of base.h. The
# display name starts the package file names.
project(basevis VERSION ${APP_VERSION} LANGUAGES C)
set(APP_DISPLAY_NAME "Basevis")
set(CMAKE_C_STANDARD 11)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CUI build options (https://yappologistic.github.io/CUI/#/guide/getting-started)
if(APPLE)
    set(CUI_METAL ON CACHE BOOL "macOS: add the Metal renderer (cui_gpu_*)" FORCE)
endif()
add_subdirectory(deps/CUI)

set(BASEVIS_WARNINGS $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>)

# base.h's implementation and the helpers every app shares.
add_library(basevis_common STATIC src/deps.c src/common/vis.c)
target_include_directories(basevis_common PUBLIC deps src/common)
target_compile_options(basevis_common PRIVATE ${BASEVIS_WARNINGS})
target_link_libraries(basevis_common PUBLIC cui::cui)

# Packaging: `cpack` in a release build directory (make macos / windows / linux)
# puts every app below in one package:
#   macOS   Basevis-macOS.dmg       the apps and an Applications link
#   Windows Basevis-Windows.zip     the .exe files, run from anywhere
#   Linux   Basevis-Linux.tar.gz    a folder per app with its .desktop file
# The names carry no version, so releases/latest/download/<file> is a stable
# link; the version is the release's tag. Only the "app" component is
# packaged, which leaves out anything CUI installs.

# basevis_app(<name> <title> <sources>...): one windowed app. <title> is the
# name people see (macOS menu bar and Dock, Linux launcher).
function(basevis_app name title)
    add_executable(${name} ${ARGN})
    target_compile_options(${name} PRIVATE ${BASEVIS_WARNINGS})
    target_link_libraries(${name} PRIVATE basevis_common)
    cui_app_target(${name})
    if(MINGW)
        # One self-contained .exe: no libwinpthread-1.dll or libgcc DLL beside it.
        target_link_options(${name} PRIVATE -static)
    endif()
    if(APPLE)
        # A double-clickable bundle with a proper Dock entry, menu bar name and
        # Retina backing.
        set_target_properties(${name} PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/release/macos/Info.plist.in"
            MACOSX_BUNDLE_BUNDLE_NAME "${title}"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.example.${name}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
        install(TARGETS ${name} BUNDLE DESTINATION . COMPONENT app)
    elseif(WIN32)
        install(TARGETS ${name} RUNTIME DESTINATION . COMPONENT app)
    else()
        # Only libX11 is linked; OpenGL is opened at run time.
        set(APP_NAME ${name})
        set(APP_TITLE ${title})
        configure_file(${CMAKE_SOURCE_DIR}/release/linux/app.desktop.in
            ${CMAKE_BINARY_DIR}/${name}.desktop @ONLY)
        install(TARGETS ${name} RUNTIME DESTINATION ${name} COMPONENT app)
        install(FILES ${CMAKE_BINARY_DIR}/${name}.desktop
            DESTINATION ${name} COMPONENT app)
    endif()
endfunction()

basevis_app(arenavis "Arenavis"
    src/arenavis/main.c
    src/arenavis/tracker.c)

basevis_app(stringvis "Stringvis"
    src/stringvis/main.c
    src/stringvis/ops.c)

# Tests run without a window: ctest --test-dir build
enable_testing()
add_executable(tracker_test src/arenavis/tracker_test.c src/arenavis/tracker.c)
target_compile_options(tracker_test PRIVATE ${BASEVIS_WARNINGS})
target_link_libraries(tracker_test PRIVATE basevis_common)
add_test(NAME tracker_test COMMAND tracker_test)

add_executable(ops_test src/stringvis/ops_test.c src/stringvis/ops.c)
target_compile_options(ops_test PRIVATE ${BASEVIS_WARNINGS})
target_link_libraries(ops_test PRIVATE basevis_common)
add_test(NAME ops_test COMMAND ops_test)

# stringvis drawn to a PNG by the software renderer: no window, no GPU.
# A developer tool, so it is not installed or packaged.
add_executable(stringvis_shot src/stringvis/shot.c src/stringvis/ops.c)
target_include_directories(stringvis_shot PRIVATE src/stringvis)
target_compile_options(stringvis_shot PRIVATE ${BASEVIS_WARNINGS})
target_link_libraries(stringvis_shot PRIVATE basevis_common)
add_test(NAME stringvis_shot
         COMMAND stringvis_shot ${CMAKE_BINARY_DIR}/stringvis_shot_test.png
                 --steps 3,20,0 --home 2)

set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};app;/")
set(CPACK_PACKAGE_NAME "${APP_DISPLAY_NAME}")
set(CPACK_PACKAGE_VENDOR "${APP_DISPLAY_NAME}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
if(APPLE)
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-macOS")
    set(CPACK_GENERATOR "DragNDrop")
    set(CPACK_DMG_VOLUME_NAME "${APP_DISPLAY_NAME}")
    set(CPACK_DMG_FORMAT "UDZO")
elseif(WIN32)
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-Windows")
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-Linux")
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
