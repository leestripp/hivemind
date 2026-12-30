# HiveMind CLI supervisor, MCP bridge and local tools.
find_package(SQLite3 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PNG REQUIRED libpng)
pkg_check_modules(JPEG REQUIRED libjpeg)
pkg_check_modules(POPPLER REQUIRED poppler-cpp)

# Explicit source manifest keeps optional adapters and tests out of the runtime.
set(HIVE_AGENT_SOURCES
    src/api/HttpSession.cpp
    src/cli/KimiSession.cpp
    src/cli/RpcSession.cpp
    src/cli/Supervisor.cpp
    src/cli/Transport.cpp
    src/core/BackgroundProcessManager.cpp
    src/core/FileIO.cpp
    src/core/ImageProcessor.cpp
    src/core/Logger.cpp
    src/core/McpSeed.cpp
    src/core/ReplyAccumulator.cpp
    src/core/SecondBrain.cpp
    src/core/SessionMemory.cpp
    src/core/SettingsStore.cpp
    src/core/SkillManager.cpp
    src/core/Subprocess.cpp
    src/core/SystemPromptBuilder.cpp
    src/core/ThreadPool.cpp
    src/core/utils.cpp
    src/library/AgentSink.cpp
    src/library/ErrorKind.cpp
    src/library/LibraryToolContext.cpp
    src/library/LogLevel.cpp
    src/library/default_paths.cpp
    src/library/paths.cpp
    src/library/project_paths.cpp
    src/mcp/HttpMcpTransport.cpp
    src/mcp/McpClient.cpp
    src/mcp/McpServerManager.cpp
    src/mcp/SchemaSanitize.cpp
    src/mcp/StdioMcpTransport.cpp
    src/tools/BashChainer.cpp
    src/tools/BashCommandExecutor.cpp
    src/tools/BashPathChecker.cpp
    src/tools/BashTool.cpp
    src/tools/BrainTool.cpp
    src/tools/BrowserTools.cpp
    src/tools/HtmlToText.cpp
    src/tools/McpManageTools.cpp
    src/tools/McpProxiedTool.cpp
    src/tools/MemoryTool.cpp
    src/tools/PDFTool.cpp
    src/tools/ReadImageTool.cpp
    src/tools/SanitizedOutputStream.cpp
    src/tools/SearxngSearch.cpp
    src/tools/SearxngSearchTool.cpp
    src/tools/SecretTools.cpp
    src/tools/ServiceTools.cpp
    src/tools/SkillTool.cpp
    src/tools/ToolFactory.cpp
    src/tools/ToolFilter.cpp
    src/tools/ToolHandler.cpp
    src/tools/WebFetch.cpp
    src/tools/WebFetchTool.cpp
    src/tools/WebSearch.cpp
    src/tools/WebSearchTool.cpp)

configure_file(src/core/version.h.in
               ${CMAKE_CURRENT_BINARY_DIR}/core/version.h @ONLY)

# Engine as a static lib so unit tests link the same objects the binary
# ships (tests live in hive-agent/tests/). Includes/deps are PUBLIC so
# test targets inherit them.
add_library(hive_agent_core STATIC ${HIVE_AGENT_SOURCES})
target_compile_definitions(hive_agent_core PUBLIC GIT_VERSION="${GIT_VERSION}")
target_include_directories(hive_agent_core PUBLIC
    src ${CMAKE_SOURCE_DIR}/hive-common/include ${CMAKE_CURRENT_BINARY_DIR} ${SQLite3_INCLUDE_DIRS}
    ${PNG_INCLUDE_DIRS} ${JPEG_INCLUDE_DIRS} ${POPPLER_INCLUDE_DIRS})
target_link_libraries(hive_agent_core PUBLIC
    OmniNet
    nlohmann_json::nlohmann_json
    OpenSSL::SSL OpenSSL::Crypto
    ${SQLite3_LIBRARIES}
    ${PNG_LIBRARIES} ${JPEG_LIBRARIES} ${POPPLER_LIBRARIES})

add_executable(hive-agent src/main.cpp)
target_link_libraries(hive-agent PRIVATE hive_agent_core)
install(TARGETS hive-agent DESTINATION "bin")

add_subdirectory(tests)
