# ============================================================================
# hive-client — HiveMind 2.0 native Linux client (GTK4 / gtkmm4)
# Chat-first daily driver: agent roster, threads, approvals, live streaming.
# Target distro: Ubuntu 26.04 LTS (libgtkmm-4.0-dev).
# ============================================================================

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM REQUIRED IMPORTED_TARGET gtkmm-4.0)
# One persistent playbin/gtk4paintablesink for inline video attachments.
pkg_check_modules(GSTREAMER REQUIRED IMPORTED_TARGET gstreamer-1.0)

# Optional: WebKitGTK 6.0 — embeds the noVNC screen view (agent context
# menu → Computer). Without it the menu item falls back to the system
# browser.
pkg_check_modules(WEBKIT IMPORTED_TARGET webkitgtk-6.0)
if(WEBKIT_FOUND)
    message(STATUS "WebKitGTK ${WEBKIT_VERSION} found — embedded Computer view enabled")
endif()
find_package(nlohmann_json REQUIRED)

# ChimpFlow voice session, audio engines, portal shortcut and tests.
add_subdirectory(voice)

# Pure, GTK-loop-free helpers shared by the app and the unit tests.
pkg_check_modules(GLIBMM REQUIRED IMPORTED_TARGET glibmm-2.68)
add_library(hive_client_core STATIC src/text_utils.cpp)
target_include_directories(hive_client_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/hive-common/include
)
target_link_libraries(hive_client_core PUBLIC
    PkgConfig::GLIBMM
    nlohmann_json::nlohmann_json
)

# Binary upload preparation (including GdkPixbuf image resizing). No GTK
# main loop is required, so the same module is covered by a native test.
add_library(hive_client_attachments STATIC src/AttachmentUpload.cpp)
target_include_directories(hive_client_attachments PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(hive_client_attachments PUBLIC PkgConfig::GTKMM)

# Bundle the SVG icon/avatar set into the binary so the client is
# self-contained (no runtime data-dir lookup). CurrentColor icons are
# re-tinted at load time to match the active dark/light theme.
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
find_program(GLIB_COMPILE_SCHEMAS glib-compile-schemas REQUIRED)

# Build a compiled schema for development runs and isolated UI tests. The
# install rule below installs the XML and compiles it into the chosen prefix.
set(GSETTINGS_SCHEMA ${CMAKE_CURRENT_SOURCE_DIR}/data/org.hivemind.Client.gschema.xml)
set(GSETTINGS_SCHEMA_BUILD_DIR ${CMAKE_CURRENT_BINARY_DIR}/schemas)
file(MAKE_DIRECTORY ${GSETTINGS_SCHEMA_BUILD_DIR})
add_custom_command(
    OUTPUT ${GSETTINGS_SCHEMA_BUILD_DIR}/gschemas.compiled
    COMMAND ${GLIB_COMPILE_SCHEMAS}
            --targetdir=${GSETTINGS_SCHEMA_BUILD_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/data
    DEPENDS ${GSETTINGS_SCHEMA}
    COMMENT "Compiling Hive Dash GSettings schema")
add_custom_target(hive-client-schemas ALL
    DEPENDS ${GSETTINGS_SCHEMA_BUILD_DIR}/gschemas.compiled)
set(GRESOURCE_XML ${CMAKE_CURRENT_SOURCE_DIR}/data/hivemind.gresource.xml)
set(GRESOURCE_C   ${CMAKE_CURRENT_BINARY_DIR}/hivemind-resources.c)
file(GLOB GRESOURCE_DEPS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/data/icons/*.svg
     ${CMAKE_CURRENT_SOURCE_DIR}/data/avatars/*.svg)
add_custom_command(
    OUTPUT ${GRESOURCE_C}
    COMMAND ${GLIB_COMPILE_RESOURCES} ${GRESOURCE_XML}
            --target=${GRESOURCE_C} --generate-source --c-name hivemind
    DEPENDS ${GRESOURCE_XML} ${GRESOURCE_DEPS}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/data
    COMMENT "Bundling icons/avatars into GResource")

add_executable(hive-client
    src/main.cpp
    src/HiveApplication.cpp
    src/HiveWindow.cpp
    src/MediaPlayer.cpp
    src/GstVideoPlayer.cpp
    src/VideoSource.cpp
    src/ApiClient.cpp
    src/UiApi.cpp
    ${GRESOURCE_C}
)
add_dependencies(hive-client hive-client-schemas)

target_include_directories(hive-client PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(hive-client PRIVATE
    hive_client_core
    hive_client_attachments
    hive_voice_ui
    PkgConfig::GTKMM
    PkgConfig::GSTREAMER
    nlohmann_json::nlohmann_json
    OmniNet
)

if(WEBKIT_FOUND)
    target_compile_definitions(hive-client PRIVATE HIVEMIND_WITH_WEBKIT=1)
    target_link_libraries(hive-client PRIVATE PkgConfig::WEBKIT)
endif()

include(GNUInstallDirs)

install(TARGETS hive-client DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES ${GSETTINGS_SCHEMA}
        DESTINATION "${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas")
# Expand CMAKE_INSTALL_PREFIX at INSTALL time so `cmake --install --prefix`
# compiles the schema in the actual destination, not the configure-time one.
install(CODE "execute_process(
    COMMAND \"${GLIB_COMPILE_SCHEMAS}\"
            \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas\"
    COMMAND_ERROR_IS_FATAL ANY)")

# Desktop file is configured so Exec= carries the absolute install path;
# desktop sessions do not reliably have ~/.local/bin in PATH.
configure_file(data/org.hivemind.Client.desktop.in
               ${CMAKE_CURRENT_BINARY_DIR}/org.hivemind.Client.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.hivemind.Client.desktop
        DESTINATION "share/applications")
install(FILES data/icons/org.hivemind.Client.svg
        DESTINATION "share/icons/hicolor/scalable/apps")

# Main-client unit tests. Integrated voice tests live under voice/tests.
add_subdirectory(tests)
