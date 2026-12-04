cmake_minimum_required(VERSION 3.15)

# A release passes the tag's version, e.g. -DAPP_VERSION=1.2.0.
set(APP_VERSION "0.0.0" CACHE STRING "App version")
# The project name is the binary's name; the display name is what people see
# (macOS menu bar and Dock, Linux launcher) and starts the package file names.
project(app VERSION ${APP_VERSION} LANGUAGES C)
set(APP_DISPLAY_NAME "App")
set(APP_BUNDLE_ID "com.example.${PROJECT_NAME}")
set(CMAKE_C_STANDARD 11)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CUI build options (https://yappologistic.github.io/CUI/#/guide/getting-started)
if(APPLE)
    set(CUI_METAL ON CACHE BOOL "macOS: add the Metal renderer (cui_gpu_*)" FORCE)
endif()
add_subdirectory(deps/CUI)

add_executable(${PROJECT_NAME}
    src/main.c
    src/deps.c
)
target_include_directories(${PROJECT_NAME} PRIVATE deps)
target_link_libraries(${PROJECT_NAME} PRIVATE cui::cui)
cui_app_target(${PROJECT_NAME})

if(MINGW)
    # One self-contained .exe: no libwinpthread-1.dll or libgcc DLL beside it.
    target_link_options(${PROJECT_NAME} PRIVATE -static)
endif()

if(APPLE)
    # A double-clickable bundle with a proper Dock entry, menu bar name and
    # Retina backing.
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/release/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "${APP_DISPLAY_NAME}"
        MACOSX_BUNDLE_GUI_IDENTIFIER "${APP_BUNDLE_ID}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
endif()

# Packaging: `cpack` in a release build directory (make macos / windows / linux).
#   macOS   <Name>-macOS.dmg       the app and an Applications link
#   Windows <Name>-Windows.zip     the .exe, run from anywhere
#   Linux   <Name>-Linux.tar.gz    a folder with the binary and a .desktop file
# The names carry no version, so releases/latest/download/<file> is a stable
# link; the version is the release's tag. Only the "app" component is
# packaged, which leaves out anything CUI installs.
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};app;/")
set(CPACK_PACKAGE_NAME "${APP_DISPLAY_NAME}")
set(CPACK_PACKAGE_VENDOR "${APP_DISPLAY_NAME}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
if(APPLE)
    install(TARGETS ${PROJECT_NAME} BUNDLE DESTINATION . COMPONENT app)
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-macOS")
    set(CPACK_GENERATOR "DragNDrop")
    set(CPACK_DMG_VOLUME_NAME "${APP_DISPLAY_NAME}")
    set(CPACK_DMG_FORMAT "UDZO")
elseif(WIN32)
    install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION . COMPONENT app)
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-Windows")
    set(CPACK_GENERATOR "ZIP")
else()
    # Only libX11 is linked; OpenGL is opened at run time.
    configure_file(release/linux/app.desktop.in
        ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.desktop @ONLY)
    install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${PROJECT_NAME} COMPONENT app)
    install(FILES ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.desktop
        DESTINATION ${PROJECT_NAME} COMPONENT app)
    set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}-Linux")
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
