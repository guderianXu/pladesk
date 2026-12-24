cmake_minimum_required(VERSION 3.21)
get_filename_component(project_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(READ "${project_root}/CMakeLists.txt" project_cmake)
if(NOT project_cmake MATCHES "project\\(PlaDesk VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)")
    message(FATAL_ERROR "Cannot determine PlaDesk version from CMakeLists.txt")
endif()
set(package_version "${CMAKE_MATCH_1}")
if(NOT DEFINED BUILD_DIR)
    set(BUILD_DIR "${project_root}/build-windows-cross-0.5.0")
endif()
if(NOT DEFINED DEPS_DIR)
    set(DEPS_DIR "${project_root}/.deps/windows-x64-qt6111/x64-mingw-dynamic-release")
endif()
if(NOT DEFINED OUTPUT_DIR)
    set(OUTPUT_DIR "${BUILD_DIR}/package-runtime-${package_version}")
endif()
if(NOT DEFINED INSTALLER_OUTPUT)
    set(INSTALLER_OUTPUT "${project_root}/dist/PlaDesk-Setup-${package_version}.exe")
endif()
foreach(required "${BUILD_DIR}/pladesk.exe" "${BUILD_DIR}/pladesk-updater.exe"
                 "${BUILD_DIR}/pladesk-host-service.exe"
                 "${BUILD_DIR}/pladesk-agent-host.exe"
                 "${BUILD_DIR}/pladesk-session-host.exe"
                 "${BUILD_DIR}/pladesk-install.exe"
                 "${BUILD_DIR}/pladesk-uninstall.exe"
                 "${BUILD_DIR}/CMakeCache.txt"
                 "${DEPS_DIR}/Qt6/plugins/platforms/qwindows.dll"
                 "${DEPS_DIR}/Qt6/plugins/imageformats/qjpeg.dll"
                 "${DEPS_DIR}/Qt6/qml/QtQuick/qmldir"
                 "${project_root}/.deps/windows-gamepad/ViGEmBus_1.22.0_x64_x86_arm64.exe"
                 "${project_root}/.deps/windows-gamepad/ViGEmBus-LICENSE"
                 "${project_root}/.deps/windows-gamepad/ViGEmClient/LICENSE"
                 "${project_root}/assets/icons/io.remote.rdp.ico"
                 "${BUILD_DIR}/remote-server.json"
                 "${BUILD_DIR}/personal-server-ca.pem"
                 "${BUILD_DIR}/pladesk-release.json")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "Missing Windows runtime input: ${required}")
    endif()
endforeach()
if(EXISTS "${OUTPUT_DIR}" OR EXISTS "${INSTALLER_OUTPUT}")
    message(FATAL_ERROR "Refusing to overwrite an existing package staging/output path")
endif()
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
foreach(executable pladesk.exe pladesk-updater.exe pladesk-host-service.exe pladesk-agent-host.exe
                   pladesk-session-host.exe pladesk-install.exe pladesk-uninstall.exe)
    file(COPY "${BUILD_DIR}/${executable}" DESTINATION "${OUTPUT_DIR}")
endforeach()
file(GLOB runtime_dlls "${DEPS_DIR}/bin/*.dll")
file(COPY ${runtime_dlls} DESTINATION "${OUTPUT_DIR}")
file(COPY "${DEPS_DIR}/Qt6/plugins" "${DEPS_DIR}/Qt6/qml" DESTINATION "${OUTPUT_DIR}")
file(COPY "${project_root}/packaging/windows/qt.conf" DESTINATION "${OUTPUT_DIR}")
file(COPY "${BUILD_DIR}/remote-server.json"
          "${BUILD_DIR}/personal-server-ca.pem"
          "${BUILD_DIR}/pladesk-release.json"
     DESTINATION "${OUTPUT_DIR}")
file(STRINGS "${BUILD_DIR}/CMakeCache.txt" compiler_cache_entry
    REGEX "^CMAKE_CXX_COMPILER:[^=]*=")
if(NOT compiler_cache_entry)
    message(FATAL_ERROR "Cannot determine the compiler used for this Windows build")
endif()
string(REGEX REPLACE "^CMAKE_CXX_COMPILER:[^=]*=" "" mingw_cxx "${compiler_cache_entry}")
if(NOT EXISTS "${mingw_cxx}")
    message(FATAL_ERROR "Windows build compiler no longer exists: ${mingw_cxx}")
endif()
foreach(runtime libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll)
    execute_process(COMMAND "${mingw_cxx}" "-print-file-name=${runtime}"
        OUTPUT_VARIABLE runtime_path OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(NOT EXISTS "${runtime_path}")
        message(FATAL_ERROR "Missing MinGW runtime: ${runtime}")
    endif()
    file(COPY "${runtime_path}" DESTINATION "${OUTPUT_DIR}")
endforeach()
file(GLOB license_files "${DEPS_DIR}/share/*/copyright")
foreach(license IN LISTS license_files)
    get_filename_component(port_directory "${license}" DIRECTORY)
    get_filename_component(port "${port_directory}" NAME)
    file(COPY "${license}" DESTINATION "${OUTPUT_DIR}/licenses/${port}")
endforeach()
file(COPY "${project_root}/packaging/windows/README.txt" DESTINATION "${OUTPUT_DIR}")
file(MAKE_DIRECTORY "${OUTPUT_DIR}/drivers" "${OUTPUT_DIR}/licenses/ViGEmClient"
                    "${OUTPUT_DIR}/licenses/ViGEmBus")
file(COPY "${project_root}/.deps/windows-gamepad/ViGEmClient/LICENSE"
    DESTINATION "${OUTPUT_DIR}/licenses/ViGEmClient")
file(COPY "${project_root}/.deps/windows-gamepad/ViGEmBus-LICENSE"
    DESTINATION "${OUTPUT_DIR}/licenses/ViGEmBus")
file(COPY "${project_root}/packaging/windows/install-host-service.ps1"
          "${project_root}/packaging/windows/uninstall-host-service.ps1"
          "${project_root}/packaging/windows/verify-pladesk-capabilities.ps1"
     DESTINATION "${OUTPUT_DIR}")
file(WRITE "${OUTPUT_DIR}/version.txt" "${package_version}\n")
find_program(PYTHON_EXECUTABLE NAMES python3 python REQUIRED)
execute_process(
    COMMAND "${PYTHON_EXECUTABLE}" "${project_root}/scripts/check-windows-runtime.py" "${OUTPUT_DIR}"
    RESULT_VARIABLE runtime_check_result
    OUTPUT_VARIABLE runtime_check_output
    ERROR_VARIABLE runtime_check_error)
if(NOT runtime_check_result EQUAL 0)
    message(FATAL_ERROR
        "Windows PE runtime closure check failed:\n${runtime_check_output}${runtime_check_error}")
endif()
string(STRIP "${runtime_check_output}" runtime_check_output)
message(STATUS "${runtime_check_output}")
# The official ViGEmBus setup is a separately executed, production-signed
# third-party installer. Its pinned archive is SHA-512-verified by the
# bootstrap script; it is deliberately added after PlaDesk's own PE closure
# check because its delay-load table belongs to that independent installer.
file(COPY
    "${project_root}/.deps/windows-gamepad/ViGEmBus_1.22.0_x64_x86_arm64.exe"
    DESTINATION "${OUTPUT_DIR}/drivers")
# The IDD cannot be cross-built with MinGW. A separately produced and
# production-signed WDK package may be injected into this installer. Omitting it
# is fail-closed: the Agent detects no driver and never advertises a virtual
# display.
if(DEFINED REMOTE_IDD_PACKAGE_DIR AND NOT REMOTE_IDD_PACKAGE_DIR STREQUAL "")
    foreach(idd_file RemoteIddDriver.dll RemoteIddDriver.inf RemoteIddDriver.cat)
        if(NOT EXISTS "${REMOTE_IDD_PACKAGE_DIR}/${idd_file}")
            message(FATAL_ERROR "Incomplete RemoteIdd package: missing ${idd_file}")
        endif()
    endforeach()
    file(MAKE_DIRECTORY "${OUTPUT_DIR}/drivers/RemoteIdd")
    file(COPY
        "${REMOTE_IDD_PACKAGE_DIR}/RemoteIddDriver.dll"
        "${REMOTE_IDD_PACKAGE_DIR}/RemoteIddDriver.inf"
        "${REMOTE_IDD_PACKAGE_DIR}/RemoteIddDriver.cat"
        DESTINATION "${OUTPUT_DIR}/drivers/RemoteIdd")
else()
    message(STATUS "No signed RemoteIdd package supplied; virtual-display capability stays disabled")
endif()
find_program(MAKENSIS_EXECUTABLE NAMES makensis REQUIRED)
get_filename_component(installer_parent "${INSTALLER_OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${installer_parent}")
execute_process(
    COMMAND "${MAKENSIS_EXECUTABLE}"
        "-DREMOTE_VERSION=${package_version}"
        "-DREMOTE_RUNTIME_DIR=${OUTPUT_DIR}"
        "-DREMOTE_OUTPUT=${INSTALLER_OUTPUT}"
        "-DREMOTE_ICON=${project_root}/assets/icons/io.remote.rdp.ico"
        "${project_root}/packaging/windows/PlaDeskInstaller.nsi"
    RESULT_VARIABLE installer_result
    OUTPUT_VARIABLE installer_output
    ERROR_VARIABLE installer_error)
if(NOT installer_result EQUAL 0 OR NOT EXISTS "${INSTALLER_OUTPUT}")
    message(FATAL_ERROR "NSIS installer build failed:\n${installer_output}${installer_error}")
endif()
file(SHA256 "${INSTALLER_OUTPUT}" checksum)
file(SIZE "${INSTALLER_OUTPUT}" installer_size)
message(STATUS "Windows installer: ${INSTALLER_OUTPUT} (${installer_size} bytes)")
message(STATUS "SHA-256: ${checksum}")
