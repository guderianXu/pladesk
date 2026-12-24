add_library(remote_password_manager INTERFACE)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(REMOTE_SECRET REQUIRED IMPORTED_TARGET libsecret-1>=0.19)
    find_package(Qt6 6.4 REQUIRED COMPONENTS DBus Concurrent)
    target_sources(remote_password_manager INTERFACE src/security/PasswordManager.cpp)
    target_link_libraries(remote_password_manager INTERFACE
        Qt6::DBus Qt6::Concurrent PkgConfig::REMOTE_SECRET)
else()
    if(ANDROID AND REMOTE_FREERDP_ROOT)
        find_package(Qt6Keychain 0.14 REQUIRED NO_DEFAULT_PATH PATHS
            "${REMOTE_FREERDP_ROOT}/lib/cmake/Qt6Keychain"
            "${REMOTE_FREERDP_ROOT}/lib64/cmake/Qt6Keychain")
    else()
        find_package(Qt6Keychain 0.14 REQUIRED)
    endif()
    target_sources(remote_password_manager INTERFACE src/security/PasswordManagerQtKeychain.cpp)
    target_link_libraries(remote_password_manager INTERFACE Qt6Keychain::Qt6Keychain)
endif()
