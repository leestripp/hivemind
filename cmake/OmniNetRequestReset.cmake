# OmniNet revisions that reset only the query string retain decoded parameters
# between keep-alive requests. Compile a corrected copy until the dependency
# clears both. Never modify an OMNINET_LOCAL checkout or a fetched source tree.
function(hivemind_fix_request_reset)
    get_target_property(root OmniNet SOURCE_DIR)
    set(source "${root}/src/http/HttpRequest.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" code)
    string(REGEX MATCH "void Request::reset[(][)][^{]*[{][^}]*" reset "${code}")
    if(reset MATCHES "m_queryParams")
        return()
    endif()
    if(NOT reset MATCHES "m_queryString[.]clear[(][)];")
        message(FATAL_ERROR "Check OmniNet request reset against test_http_keepalive")
    endif()
    string(REPLACE "m_queryString.clear();" "m_queryString.clear();
    m_queryParams.params.clear();"
           corrected "${reset}")
    string(REPLACE "${reset}" "${corrected}" code "${code}")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/hive-omninet/HttpRequest.cpp")
    string(REPLACE "#include \"HttpRequest.h\"" "#include \"http/HttpRequest.h\"" code "${code}")
    file(CONFIGURE OUTPUT "${output}" CONTENT "${code}" @ONLY)
    get_target_property(sources OmniNet SOURCES)
    list(FILTER sources EXCLUDE REGEX "(^|/)src/http/HttpRequest[.]cpp$")
    set_property(TARGET OmniNet PROPERTY SOURCES "${sources}" "${output}")
endfunction()
hivemind_fix_request_reset()
