cmake_minimum_required(VERSION 3.28)

# hive-client unit tests — convention: one binary per area, assert()-based,
# -UNDEBUG so assertions stay live in Release builds (same as hive-agent,
# hive-server and hive-worker tests).
#
# Test targets link hive_client_core (../CMakeLists.txt) — pure helpers
# factored out of HiveWindow/ApiClient. GUI behaviour is covered through
# the UiApi hooks (127.0.0.1:8481) instead of widget-level tests.

macro(hive_client_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE hive_client_core)
    target_compile_options(${name} PRIVATE -UNDEBUG)
    add_test(NAME ${name} COMMAND ${name})
endmacro()

hive_client_test(test_text_utils)
hive_client_test(test_thread_response)

# Upload wire-format regression (2026-09-17 locale/Content-Length bug) —
# needs ApiClient + an in-process OmniNet server, so not the pure-helper
# macro.
add_executable(test_upload_wire_format test_upload_wire_format.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/../src/ApiClient.cpp)
target_include_directories(test_upload_wire_format PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(test_upload_wire_format PRIVATE
    hive_client_core OmniNet nlohmann_json::nlohmann_json)
target_compile_options(test_upload_wire_format PRIVATE -UNDEBUG)
add_test(NAME test_upload_wire_format COMMAND test_upload_wire_format)

# Optional live GTK regression (requires a running client + GNOME AT-SPI).
# Not part of headless ctest; run `cmake --build build --target check-routines-ui`.
if(EXISTS "/usr/bin/python3")
    add_custom_target(check-messaging-ui
        COMMAND /usr/bin/python3
                ${CMAKE_CURRENT_SOURCE_DIR}/messaging_ui_regression.py
        DEPENDS hive-client
        USES_TERMINAL
        COMMENT "Checking exact-DM selection, composer input/send, drafts and retries")
    add_custom_target(check-routines-ui
        COMMAND /usr/bin/python3
                ${CMAKE_CURRENT_SOURCE_DIR}/routines_ui_regression.py
        DEPENDS hive-client
        USES_TERMINAL
        COMMENT "Checking Scheduled Tasks grouping, sizing, selection, and delete confirmation")
    add_custom_target(check-voice-back-ui
        COMMAND /usr/bin/python3
                ${CMAKE_CURRENT_SOURCE_DIR}/voice_back_ui_regression.py
        DEPENDS hive-client
        USES_TERMINAL
        COMMENT "Checking that voice Back navigation never cancels the agent")
    add_custom_target(check-master-volume-ui
        COMMAND /usr/bin/python3
                ${CMAKE_CURRENT_SOURCE_DIR}/master_volume_ui_regression.py
        DEPENDS hive-client
        USES_TERMINAL
        COMMENT "Checking app-wide master volume and non-stopping mute")
endif()

# 4K image resizing and byte-preserving small/non-image uploads.
add_executable(test_attachment_upload test_attachment_upload.cpp)
target_link_libraries(test_attachment_upload PRIVATE hive_client_attachments)
target_compile_options(test_attachment_upload PRIVATE -UNDEBUG)
add_test(NAME test_attachment_upload COMMAND test_attachment_upload)

find_program(HIVE_XVFB xvfb-run)
if(HIVE_XVFB)
    add_executable(test_cli_editor test_cli_editor.cpp)
    target_include_directories(test_cli_editor PRIVATE ../src ../../hive-common/include)
    target_link_libraries(test_cli_editor PRIVATE PkgConfig::GTKMM nlohmann_json::nlohmann_json)
    target_compile_options(test_cli_editor PRIVATE -UNDEBUG)
    add_test(NAME test_cli_editor COMMAND ${HIVE_XVFB} -a $<TARGET_FILE:test_cli_editor>)
    set_tests_properties(test_cli_editor PROPERTIES ENVIRONMENT "GDK_BACKEND=x11;GTK_A11Y=none")
endif()

# Exercise the same GLES shaders used by Android on headless Mesa builders.
pkg_check_modules(HALO_GL QUIET IMPORTED_TARGET egl glesv2)
if(HALO_GL_FOUND)
    add_executable(test_voice_halo test_voice_halo.cpp)
    target_include_directories(test_voice_halo PRIVATE ../../hive-common/include)
    target_link_libraries(test_voice_halo PRIVATE PkgConfig::HALO_GL)
    target_compile_options(test_voice_halo PRIVATE -UNDEBUG)
    add_test(NAME test_voice_halo COMMAND test_voice_halo)
    set_tests_properties(test_voice_halo PROPERTIES SKIP_RETURN_CODE 77
        ENVIRONMENT "EGL_PLATFORM=surfaceless;LIBGL_ALWAYS_SOFTWARE=1")
endif()

add_executable(test_video_player test_video_player.cpp ../src/VideoSource.cpp
    ../src/GstVideoPlayer.cpp ../src/ApiClient.cpp ../voice/src/AudioCommon.cpp)
target_include_directories(test_video_player PRIVATE ../voice/src)
target_link_libraries(test_video_player PRIVATE hive_client_core PkgConfig::GTKMM PkgConfig::GSTREAMER OmniNet)
target_compile_options(test_video_player PRIVATE -UNDEBUG)
add_test(NAME test_video_player COMMAND test_video_player)
