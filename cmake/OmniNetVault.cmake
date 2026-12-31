# OmniNet does not yet expose an address pin or certificate hostname in
# ClientConfig. Compile a local overlay just as for OmniNetRequestReset.
# Limit the stricter transport to a synchronous, thread-local vault exchange.
function(hivemind_vault_transport)
    get_target_property(root OmniNet SOURCE_DIR)
    set(source "${root}/src/http/HttpClient.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" code)
    set(connect "sock->connect(host, port_num);")
    set(read "out.append(reinterpret_cast<const char*>(buf), n);")
    foreach(needle IN ITEMS "${connect}" "${read}")
        string(FIND "${code}" "${needle}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "Review OmniNet vault address pin and response cap before upgrading")
        endif()
    endforeach()
    string(REPLACE "sock->setSNIHostname(host);" "sock->setSNIHostname(host);
            if (hive_vault_address) {
                if (!cfg.verify_tls ||
                    !X509_VERIFY_PARAM_set1_host(SSL_CTX_get0_param(tlsCtx->context()),
                                                host.c_str(), host.size()))
                    return std::unexpected(ClientError::TlsVerifyFailed);
            }" code "${code}")
    if(NOT code MATCHES "X509_VERIFY_PARAM_set1_host")
        message(FATAL_ERROR "OmniNet vault hostname verification unavailable")
    endif()
    string(REPLACE "${connect}" "sock->connect(hive_vault_address ? hive_vault_address : host, port_num);
            if (hive_vault_address) {
                sock->setSendTimeout(cfg.request_timeout);
                sock->setRecvTimeout(cfg.request_timeout);
            }" code "${code}")
    string(REPLACE "${read}" "if (hive_vault_address && out.size() + n > cfg.maxBufferSize) return {};
        ${read}" code "${code}")
    # Treat a remote TCP half-close after an empty TLS read as EOF. Some
    # origins omit TLS close_notify, so SSL_peek alone spins until timeout.
    string(REPLACE "if (socket.hasPeerClosed()) break;" "if (socket.hasPeerClosed()) break;
            if (hive_vault_address) {
                pollfd peer{socket.fd(), POLLRDHUP, 0};
                if (poll(&peer, 1, 0) > 0 && (peer.revents & (POLLRDHUP|POLLHUP))) break;
            }" code "${code}")
    string(REPLACE "if (use_timeout && now >= deadline) break;"
        "if (use_timeout && now >= deadline) { if (hive_vault_address) return {}; break; }" code "${code}")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/hive-omninet/HttpClient.cpp")
    file(CONFIGURE OUTPUT "${output}" CONTENT
        "#include <openssl/ssl.h>
        #include <poll.h>
        thread_local const char* hive_vault_address = nullptr;
        ${code}" @ONLY)
    get_target_property(sources OmniNet SOURCES)
    list(FILTER sources EXCLUDE REGEX "(^|/)src/http/HttpClient[.]cpp$")
    set_property(TARGET OmniNet PROPERTY SOURCES "${sources}" "${output}")
endfunction()
hivemind_vault_transport()
