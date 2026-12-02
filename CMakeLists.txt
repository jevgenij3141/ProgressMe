cmake_minimum_required(VERSION 3.20)
project(ProgressMe VERSION 1.4.0 LANGUAGES C CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.8)
pkg_check_modules(JSON REQUIRED IMPORTED_TARGET json-glib-1.0)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)

set(ASSET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets")
set(RESOURCE_C "${CMAKE_CURRENT_BINARY_DIR}/resources.c")
file(GLOB UI_ICONS CONFIGURE_DEPENDS "${ASSET_DIR}/ui/*.png")
file(GLOB EVOLUTIONS CONFIGURE_DEPENDS "${ASSET_DIR}/evolutions/*.png")
add_custom_command(
    OUTPUT "${RESOURCE_C}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source
            --sourcedir "${ASSET_DIR}" --target "${RESOURCE_C}"
            "${ASSET_DIR}/resources.xml"
    DEPENDS assets/resources.xml assets/splash.png assets/icon.png assets/wallet.png ${UI_ICONS} ${EVOLUTIONS}
    VERBATIM)

add_executable(ProgressMe WIN32 src/main.cpp src/storage.cpp src/theme.cpp
    src/cloud.cpp src/cloud_platform.cpp src/statistics.cpp src/statistics_data.cpp src/i18n.cpp
    src/rewards.cpp src/rewards_ui.cpp "${RESOURCE_C}")
target_compile_features(ProgressMe PRIVATE cxx_std_20)
target_compile_definitions(ProgressMe PRIVATE
    GDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_8
    GDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_8)
target_link_libraries(ProgressMe PRIVATE PkgConfig::GTK4 PkgConfig::JSON)
if(MSVC)
    target_compile_options(ProgressMe PRIVATE /utf-8 /W4)
else()
    target_compile_options(ProgressMe PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>)
endif()
if(WIN32)
    target_link_libraries(ProgressMe PRIVATE winhttp bcrypt advapi32 shell32 ole32)
    enable_language(RC)
    target_sources(ProgressMe PRIVATE assets/windows.rc)
    set_property(SOURCE assets/windows.rc APPEND PROPERTY OBJECT_DEPENDS "${ASSET_DIR}/icon.ico")
    target_include_directories(ProgressMe PRIVATE "${ASSET_DIR}")
    if(MINGW)
        target_link_options(ProgressMe PRIVATE -municode)
    endif()
endif()
if(NOT WIN32)
    pkg_check_modules(CLOUD_SYSTEM REQUIRED IMPORTED_TARGET libcurl libsecret-1)
    target_link_libraries(ProgressMe PRIVATE PkgConfig::CLOUD_SYSTEM)
    pkg_check_modules(X11 QUIET IMPORTED_TARGET gtk4-x11 x11)
    if(X11_FOUND)
        target_compile_definitions(ProgressMe PRIVATE PME_X11)
        target_link_libraries(ProgressMe PRIVATE PkgConfig::X11)
    endif()
endif()
install(TARGETS ProgressMe RUNTIME DESTINATION bin)
if(UNIX)
    install(FILES assets/icon.png DESTINATION share/icons/hicolor/512x512/apps RENAME io.github.progressme.ProgressMe.png)
    install(FILES assets/io.github.progressme.ProgressMe.desktop DESTINATION share/applications)
    install(FILES assets/ui/ATTRIBUTION.txt assets/ui/COPYING_CCBYSA3 DESTINATION share/doc/ProgressMe)
endif()
