if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(password_test_sources tests/tst_passwordmanager.cpp
        src/security/CredentialStore.cpp src/security/CredentialStore.h
        src/agent/AgentIdentityVault.cpp src/agent/AgentIdentityVault.h)
    foreach(target remote_password_tests remote_password_session_tests)
        qt_add_executable(${target} ${password_test_sources})
        target_include_directories(${target} PRIVATE src)
        target_link_libraries(${target} PRIVATE Qt6::Core Qt6::Test)
        if(REMOTE_PLANUX_DESKTOP AND target STREQUAL "remote_password_session_tests")
            add_test(NAME ${target} COMMAND ${target} rejectInvalidInput unavailableSession)
        else()
            add_test(NAME ${target} COMMAND ${target})
        endif()
    endforeach()
    target_compile_definitions(remote_password_tests PRIVATE REMOTE_TEST_MEMORY_STORE)
    target_link_libraries(remote_password_session_tests PRIVATE remote_password_manager)
    set_tests_properties(remote_password_session_tests PROPERTIES
        ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null/pladesk-no-bus;XDG_RUNTIME_DIR=/dev/null/no-session")
endif()
