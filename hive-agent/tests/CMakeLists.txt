# hive-agent engine unit tests — ported from the daedalus suite when the
# engine merged in-tree (2026-09-09), adapted to the merged layout
# (namespace hive, src/-relative includes). Serper/demos/CLI-host tests
# were dropped: those components never made the merge.

include(FetchContent)
FetchContent_Declare(
    doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG        v2.5.3
)
FetchContent_MakeAvailable(doctest)

# Every test links the full engine archive plus doctest. The archive only
# contributes objects the test actually references, so builds stay fast.
# -UNDEBUG keeps assert()-based tests live in Release builds.
macro(hive_agent_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE hive_agent_core doctest::doctest)
    target_compile_options(${name} PRIVATE -UNDEBUG)
    add_test(NAME ${name} COMMAND ${name})
    # 77 = automake SKIP convention (live-LLM tests self-skip without the env gate)
    set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
endmacro()

hive_agent_test(test_background_process)
hive_agent_test(test_vault_files)
hive_agent_test(test_bash_background)
hive_agent_test(test_bash_output_sanitize)
hive_agent_test(test_bash_path_checker)
hive_agent_test(test_brain_tool)
hive_agent_test(test_ensure_directories)
hive_agent_test(test_http_session)
hive_agent_test(test_json_utf8)
hive_agent_test(test_logger)
hive_agent_test(test_mcp_client)
hive_agent_test(test_mcp_hub_hardening)
hive_agent_test(test_mcp_load_from_store)
hive_agent_test(test_mcp_proxied_tool)
hive_agent_test(test_mcp_servers_store)
hive_agent_test(test_mcp_seed)
hive_agent_test(test_mcp_manage_tools)
hive_agent_test(test_mcp_transport)
hive_agent_test(test_phase15_disabled_switches)
hive_agent_test(test_project_paths)
hive_agent_test(test_read_image_tool)
hive_agent_test(test_reply_accumulator)
hive_agent_test(test_secret_tools)
hive_agent_test(test_schema_sanitize)
hive_agent_test(test_searxng_search)
hive_agent_test(test_second_brain)
hive_agent_test(test_session_memory)
hive_agent_test(test_settings_for_home_vs_instance)
hive_agent_test(test_settings_store)
hive_agent_test(test_sink_call_id)
hive_agent_test(test_skill_auto_discovery)
hive_agent_test(test_skill_frontmatter)
hive_agent_test(test_skill_lazy_discovery)
hive_agent_test(test_sse_parser)
hive_agent_test(test_string_utils)
hive_agent_test(test_subprocess_timeout)
hive_agent_test(test_system_prompt_compose)
hive_agent_test(test_thread_pool)
hive_agent_test(test_tool_definitions)
hive_agent_test(test_service_tools)
hive_agent_test(test_tool_factory_dedup)
hive_agent_test(test_tool_progress)
# NetworkTool.cpp is a TEST FIXTURE (daedalus demos/example-tools): the
# progress-plumbing cases exercise HttpRequestTool, which lives there.
target_sources(test_tool_progress PRIVATE NetworkTool.cpp)
hive_agent_test(test_two_tier_rule)
target_compile_definitions(test_two_tier_rule PRIVATE
    TWO_TIER_SRC_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../src")
hive_agent_test(test_utf8)
hive_agent_test(test_xdg_paths)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    foreach(engine codex icarus kimi)
        add_test(NAME test_cli_${engine} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_sessions.py $<TARGET_FILE:hive-agent> ${engine})
        set_tests_properties(test_cli_${engine} PROPERTIES TIMEOUT 45)
    endforeach()
endif()
