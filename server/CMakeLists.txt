cmake_minimum_required(VERSION 3.21)

project(PlaDeskServer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Boost 1.74 REQUIRED COMPONENTS system)
find_package(OpenSSL 3.0 REQUIRED)
find_package(SQLite3 REQUIRED)

add_library(remote_agent_crypto
    ../protocol/cpp/AgentCrypto.cpp
    ../protocol/cpp/AgentCrypto.h
)
target_include_directories(remote_agent_crypto PUBLIC ../protocol/cpp)
target_link_libraries(remote_agent_crypto PUBLIC OpenSSL::Crypto)

add_library(remote_server_core
    src/AccountStore.cpp
    src/ApiService.cpp
    src/BoostJson.cpp
    src/Config.cpp
    src/CredentialHasher.cpp
    src/DeviceStore.cpp
    src/ServerIdentity.cpp
    src/TurnCredentialService.cpp
)
target_include_directories(remote_server_core PUBLIC include)
target_link_libraries(remote_server_core
    PUBLIC
        Boost::system
        OpenSSL::Crypto
        SQLite::SQLite3
        remote_agent_crypto
)
target_compile_definitions(remote_server_core PUBLIC BOOST_ASIO_NO_DEPRECATED)

add_executable(pladesk-server
    src/HttpServer.cpp
    src/main.cpp
)
target_link_libraries(pladesk-server PRIVATE remote_server_core)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(remote_agent_crypto PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    target_compile_options(remote_server_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    target_compile_options(pladesk-server PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(remote_server_tests tests/ServerTests.cpp)
    target_link_libraries(remote_server_tests PRIVATE remote_server_core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(remote_server_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    endif()
    add_test(NAME remote_server_tests COMMAND remote_server_tests)

    get_filename_component(REMOTE_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" DIRECTORY)
    if(EXISTS "${REMOTE_REPOSITORY_ROOT}/scripts/deploy-self-hosted.sh")
        find_program(BASH_PROGRAM bash REQUIRED)
        add_test(
            NAME remote_deployment_script_syntax
            COMMAND "${BASH_PROGRAM}" -n
                "${REMOTE_REPOSITORY_ROOT}/scripts/deploy-self-hosted.sh"
                "${REMOTE_REPOSITORY_ROOT}/scripts/reset-self-hosted-password.sh"
                "${REMOTE_REPOSITORY_ROOT}/scripts/backup-self-hosted.sh"
                "${REMOTE_REPOSITORY_ROOT}/deploy/self-hosted/install-native.sh"
        )
        add_test(
            NAME remote_deployment_help
            COMMAND "${BASH_PROGRAM}"
                "${REMOTE_REPOSITORY_ROOT}/scripts/deploy-self-hosted.sh" --help
        )
    endif()
endif()

install(TARGETS pladesk-server RUNTIME DESTINATION bin)
