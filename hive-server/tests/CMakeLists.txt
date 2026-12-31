cmake_minimum_required(VERSION 3.28)

# hive-server unit tests — one binary per area, assert()-based.
# Tests link hivemind_core (defined in the parent hive-server/) which
# PUBLIC-propagates all include dirs and deps (OmniNet, sqlite3, curl,
# nlohmann_json).

macro(hivemind_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE hivemind_core)
    # Tests rely on assert(); Release builds define NDEBUG which compiles
    # every assert() away and turns the suite into a no-op. Undefine it for
    # test targets so assertions are always live.
    target_compile_options(${name} PRIVATE -UNDEBUG)
    add_test(NAME ${name} COMMAND ${name})
endmacro()

hivemind_test(test_agent_store)
hivemind_test(test_thread_store)
hivemind_test(test_thread_groups)
hivemind_test(test_delivery_store)
hivemind_test(test_migration_store)
hivemind_test(test_migration_routes)
hivemind_test(test_utf8_sanitize)
hivemind_test(test_routine_store)
hivemind_test(test_trigger_store)
hivemind_test(test_event_triggers)
hivemind_test(test_routine_bridge)
hivemind_test(test_agent_directory)
hivemind_test(test_files)
hivemind_test(test_vault)
hivemind_test(test_connector_store)
hivemind_test(test_worker_store)
hivemind_test(test_auth_store)
hivemind_test(test_secret_store)
hivemind_test(test_vault_request)
hivemind_test(test_roster_routes)
hivemind_test(test_http_keepalive)
hivemind_test(test_screen_routes)
hivemind_test(test_thread_nudges)
hivemind_test(test_message_stats)
hivemind_test(test_exec_audit)
hivemind_test(test_server_config)
hivemind_test(test_worker_channel)
hivemind_test(test_worker_telemetry)
hivemind_test(test_system_routes)

# Phase 65: loop-storm fan-in policy + mute/breaker
hivemind_test(test_fanin_policy)
hivemind_test(test_chat_throttle)
hivemind_test(test_agent_relay)
hivemind_test(test_cli_delivery)
hivemind_test(test_turn_attachments)
hivemind_test(test_watchdog_policy)
hivemind_test(test_thread_retirement)
hivemind_test(test_secret_create)
hivemind_test(test_secret_delete)
hivemind_test(test_secret_routes)

hivemind_test(test_share_store)

# Curated starter catalog only: no arbitrary installs or per-agent switches.
hivemind_test(test_skill_routes)

# Web API cache discipline (runs when Node.js is available on the build rig).
find_program(HIVEMIND_NODE_EXECUTABLE node)
if(HIVEMIND_NODE_EXECUTABLE)
    add_test(NAME test_web_api_no_store
        COMMAND ${HIVEMIND_NODE_EXECUTABLE} --test
                ${CMAKE_SOURCE_DIR}/web/tests/api_no_store.test.mjs)
    add_test(NAME test_web_agent_levels
        COMMAND ${HIVEMIND_NODE_EXECUTABLE} --test
                ${CMAKE_SOURCE_DIR}/web/tests/agent_levels.test.mjs)
endif()

find_program(HIVEMIND_PYTHON_EXECUTABLE python3)
if(HIVEMIND_PYTHON_EXECUTABLE)
    add_test(NAME test_video_relay
        COMMAND ${HIVEMIND_PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_video_relay.py
                $<TARGET_FILE:hive-server> $<TARGET_FILE:hive-worker>)
    add_test(NAME test_stage_agent_clis
        COMMAND ${HIVEMIND_PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_stage_agent_clis.py)
endif()
