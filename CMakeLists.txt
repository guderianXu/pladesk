cmake_minimum_required(VERSION 3.21)

project(PlaDesk VERSION 0.8.15 LANGUAGES CXX)

include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(ANDROID)
    set(REMOTE_BUILD_TESTS_DEFAULT OFF)
else()
    set(REMOTE_BUILD_TESTS_DEFAULT ON)
endif()
option(REMOTE_BUILD_TESTS "Build unit tests" ${REMOTE_BUILD_TESTS_DEFAULT})
set(REMOTE_FREERDP_ROOT "" CACHE PATH
    "Optional standalone FreeRDP installation prefix (for example an H.264-enabled build)")
set(REMOTE_LIBDATACHANNEL_ROOT "" CACHE PATH
    "Optional libdatachannel installation prefix for native Agent transport")
option(REMOTE_ENABLE_AGENT_TRANSPORT "Enable the native Agent ICE/DTLS transport when available" ON)
set(REMOTE_WINDOWS_RUNTIME_ABI "remote-win64-runtime-2026.09-host-v2" CACHE STRING
    "Compatibility identifier for complete Windows installer updates")
set(REMOTE_RELEASE_CHANNEL "stable" CACHE STRING "Published release channel")
math(EXPR REMOTE_VERSION_CODE
    "${PROJECT_VERSION_MAJOR} * 10000 + ${PROJECT_VERSION_MINOR} * 100 + ${PROJECT_VERSION_PATCH}")
configure_file(packaging/pladesk-release.json.in
    "${CMAKE_CURRENT_BINARY_DIR}/pladesk-release.json" @ONLY)
set(REMOTE_WINDOWS_GAMEPAD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.deps/windows-gamepad" CACHE PATH
    "Pinned ViGEmClient source and signed ViGEmBus installer used by Windows builds")

# The endpoint and public deployment CA are data files, not executable constants.
# Keep build-tree runs useful while allowing an installed trust bundle to be
# replaced without recompiling PlaDesk.
set(REMOTE_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/config/remote-server.json")
set(REMOTE_CA_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/certs/personal-server-ca.pem")
if(NOT EXISTS "${REMOTE_CONFIG_FILE}" AND NOT EXISTS "${REMOTE_CA_FILE}")
    message(STATUS "Using the example Agent configuration (remote.example)")
    set(REMOTE_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/example/remote-server.json")
    set(REMOTE_CA_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/example/personal-server-ca.pem")
elseif(NOT EXISTS "${REMOTE_CONFIG_FILE}" OR NOT EXISTS "${REMOTE_CA_FILE}")
    message(FATAL_ERROR "Provide both the local Agent configuration and its CA certificate")
endif()
configure_file("${REMOTE_CONFIG_FILE}"
    "${CMAKE_CURRENT_BINARY_DIR}/remote-server.json" COPYONLY)
configure_file("${REMOTE_CA_FILE}"
    "${CMAKE_CURRENT_BINARY_DIR}/personal-server-ca.pem" COPYONLY)

if(WIN32)
    if(NOT EXISTS "${REMOTE_WINDOWS_GAMEPAD_ROOT}/ViGEmClient/CMakeLists.txt" OR
       NOT EXISTS "${REMOTE_WINDOWS_GAMEPAD_ROOT}/ViGEmBus_1.22.0_x64_x86_arm64.exe")
        message(FATAL_ERROR
            "Windows gamepad dependencies are missing. Run scripts/bootstrap-windows-gamepad.sh")
    endif()
    # ViGEmClient is linked statically into PlaDesk. Only the signed bus driver
    # remains an installer prerequisite on the controlled Windows computer.
    add_subdirectory("${REMOTE_WINDOWS_GAMEPAD_ROOT}/ViGEmClient"
        "${CMAKE_CURRENT_BINARY_DIR}/vigem-client" EXCLUDE_FROM_ALL)
    set_target_properties(ViGEmClient PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(ViGEmClient PUBLIC setupapi)
endif()

if(REMOTE_FREERDP_ROOT)
    get_filename_component(REMOTE_FREERDP_ROOT "${REMOTE_FREERDP_ROOT}" ABSOLUTE)
    message(STATUS "PlaDesk: using standalone FreeRDP from ${REMOTE_FREERDP_ROOT}")
    if(ANDROID)
        list(APPEND CMAKE_FIND_ROOT_PATH "${REMOTE_FREERDP_ROOT}")
    endif()
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 QuickDialogs2)
if(WIN32)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
endif()
find_package(OpenSSL 3.0 REQUIRED)
if(REMOTE_ENABLE_AGENT_TRANSPORT)
    if(NOT REMOTE_LIBDATACHANNEL_ROOT)
        if(ANDROID AND EXISTS
           "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-android/arm64-android")
            set(REMOTE_LIBDATACHANNEL_ROOT
                "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-android/arm64-android")
        elseif(MINGW AND EXISTS
               "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-windows/x64-mingw-dynamic-release")
            # The Windows Agent transport is intentionally isolated from the
            # host Qt prefix; Qt's own package config selects host tools.
            set(REMOTE_LIBDATACHANNEL_ROOT
                "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-windows/x64-mingw-dynamic-release")
        elseif(WIN32 AND EXISTS
               "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-windows/x64-windows")
            set(REMOTE_LIBDATACHANNEL_ROOT
                "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-windows/x64-windows")
        elseif(UNIX AND NOT APPLE AND EXISTS
               "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-x64/x64-linux")
            set(REMOTE_LIBDATACHANNEL_ROOT
                "${CMAKE_CURRENT_SOURCE_DIR}/.deps/agent-transport-x64/x64-linux")
        endif()
    endif()
    if(REMOTE_LIBDATACHANNEL_ROOT)
        list(PREPEND CMAKE_PREFIX_PATH "${REMOTE_LIBDATACHANNEL_ROOT}")
        if(ANDROID)
            list(APPEND CMAKE_FIND_ROOT_PATH "${REMOTE_LIBDATACHANNEL_ROOT}")
        endif()
    endif()
    find_package(LibDataChannel CONFIG QUIET)
endif()
set(REMOTE_HAS_LIBDATACHANNEL_MEDIA FALSE)
if(TARGET LibDataChannel::LibDataChannel)
    get_target_property(REMOTE_LIBDATACHANNEL_DEFINITIONS LibDataChannel::LibDataChannel
        INTERFACE_COMPILE_DEFINITIONS)
    foreach(REMOTE_LIBDATACHANNEL_DEFINITION IN LISTS REMOTE_LIBDATACHANNEL_DEFINITIONS)
        if(REMOTE_LIBDATACHANNEL_DEFINITION MATCHES "^RTC_ENABLE_MEDIA=1$")
            set(REMOTE_HAS_LIBDATACHANNEL_MEDIA TRUE)
        endif()
    endforeach()
    if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
        # Headers default RTC_ENABLE_MEDIA to one if the consumer omits the
        # exported definition, so checking headers alone can produce a binary
        # that compiles but cannot link.  Link a real media-handler probe.
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_LIBRARIES LibDataChannel::LibDataChannel)
        check_cxx_source_compiles("#include <memory>
            #include <rtc/rtc.hpp>
            int main() {
                auto cfg = std::make_shared<rtc::RtpPacketizationConfig>(1, \"remote\", 102, 90000);
                auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, cfg);
                packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
                packetizer->addToChain(std::make_shared<rtc::PliHandler>([] {}));
                auto receiver = std::make_shared<rtc::RtcpReceivingSession>();
                receiver->addToChain(std::make_shared<rtc::H264RtpDepacketizer>());
                return 0;
            }" REMOTE_LIBDATACHANNEL_MEDIA_LINKS)
        unset(CMAKE_REQUIRED_LIBRARIES)
        if(NOT REMOTE_LIBDATACHANNEL_MEDIA_LINKS)
            set(REMOTE_HAS_LIBDATACHANNEL_MEDIA FALSE)
            message(WARNING "PlaDesk: libdatachannel exports RTC_ENABLE_MEDIA=1 but its media/SRTP symbols do not link; disabling RTP path")
        else()
            message(STATUS "PlaDesk: libdatachannel media=1/SRTP symbols verified")
        endif()
    endif()
    if(NOT REMOTE_HAS_LIBDATACHANNEL_MEDIA)
        message(STATUS "PlaDesk: libdatachannel media disabled; Agent video keeps DataChannel fallback")
    endif()
endif()
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.6)
    qt_policy(SET QTP0002 NEW)
endif()
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8)
    # Qt 6.8+ requires a qmldir for each nested QML component directory.
    # Let Qt generate these resource entries so packaged Windows builds use
    # the same component lookup rules as Linux and Android.
    qt_policy(SET QTP0004 NEW)
endif()
if(ANDROID AND REMOTE_FREERDP_ROOT)
    find_package(Qt6Keychain 0.14 REQUIRED NO_DEFAULT_PATH PATHS
        "${REMOTE_FREERDP_ROOT}/lib/cmake/Qt6Keychain"
        "${REMOTE_FREERDP_ROOT}/lib64/cmake/Qt6Keychain")
else()
    find_package(Qt6Keychain 0.14 REQUIRED)
endif()
if(REMOTE_FREERDP_ROOT)
    find_package(WinPR 3 REQUIRED NO_DEFAULT_PATH PATHS
        "${REMOTE_FREERDP_ROOT}/lib/cmake/WinPR3"
        "${REMOTE_FREERDP_ROOT}/lib64/cmake/WinPR3")
    find_package(FreeRDP 3 REQUIRED NO_DEFAULT_PATH PATHS
        "${REMOTE_FREERDP_ROOT}/lib/cmake/FreeRDP3"
        "${REMOTE_FREERDP_ROOT}/lib64/cmake/FreeRDP3")
    find_package(FreeRDP-Client 3 REQUIRED NO_DEFAULT_PATH PATHS
        "${REMOTE_FREERDP_ROOT}/lib/cmake/FreeRDP-Client3"
        "${REMOTE_FREERDP_ROOT}/lib64/cmake/FreeRDP-Client3")
else()
    find_package(WinPR 3 REQUIRED)
    find_package(FreeRDP 3 REQUIRED)
    find_package(FreeRDP-Client 3 REQUIRED)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6 6.4 REQUIRED COMPONENTS DBus)
    find_package(X11 QUIET)
    find_path(REMOTE_XTEST_INCLUDE_DIR NAMES X11/extensions/XTest.h)
    find_library(REMOTE_XTEST_LIBRARY NAMES Xtst)
    if(TARGET X11::X11 AND REMOTE_XTEST_INCLUDE_DIR AND REMOTE_XTEST_LIBRARY)
        set(REMOTE_HAS_XTEST_INPUT TRUE)
    endif()

    # Qt 6.4's Wayland platform plugin does not implement QWindow's keyboard
    # grab API. Generate the compositor-native shortcuts-inhibit protocol so
    # Super/Win shortcuts can be routed to the focused remote desktop instead.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(REMOTE_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
        pkg_check_modules(REMOTE_PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
        pkg_check_modules(REMOTE_LIBEI QUIET IMPORTED_TARGET libei-1.0)
    endif()
    find_program(REMOTE_WAYLAND_SCANNER NAMES wayland-scanner)
    find_path(REMOTE_WAYLAND_PROTOCOLS_DIR
        NAMES unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml
        PATHS /usr/share/wayland-protocols /usr/local/share/wayland-protocols)
    if(TARGET PkgConfig::REMOTE_WAYLAND_CLIENT
       AND TARGET Qt6::GuiPrivate
       AND REMOTE_WAYLAND_SCANNER
       AND REMOTE_WAYLAND_PROTOCOLS_DIR)
        enable_language(C)
        set(REMOTE_WAYLAND_SHORTCUT_PROTOCOL_XML
            "${REMOTE_WAYLAND_PROTOCOLS_DIR}/unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml")
        set(REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR
            "${CMAKE_CURRENT_BINARY_DIR}/generated/wayland")
        set(REMOTE_WAYLAND_SHORTCUT_PROTOCOL_HEADER
            "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}/keyboard-shortcuts-inhibit-client-protocol.h")
        set(REMOTE_WAYLAND_SHORTCUT_PROTOCOL_CODE
            "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}/keyboard-shortcuts-inhibit-protocol.c")
        file(MAKE_DIRECTORY "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}")
        add_custom_command(
            OUTPUT
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_HEADER}"
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_CODE}"
            COMMAND "${REMOTE_WAYLAND_SCANNER}" client-header
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_XML}"
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_HEADER}"
            COMMAND "${REMOTE_WAYLAND_SCANNER}" private-code
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_XML}"
                "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_CODE}"
            DEPENDS "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_XML}"
            VERBATIM)
        set(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT TRUE)
        set(REMOTE_WAYLAND_DMABUF_XML
            "${REMOTE_WAYLAND_PROTOCOLS_DIR}/stable/linux-dmabuf/linux-dmabuf-v1.xml")
        if(EXISTS "${REMOTE_WAYLAND_DMABUF_XML}")
            set(REMOTE_WAYLAND_DMABUF_HEADER "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}/linux-dmabuf-client-protocol.h")
            set(REMOTE_WAYLAND_DMABUF_CODE "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}/linux-dmabuf-protocol.c")
            add_custom_command(OUTPUT "${REMOTE_WAYLAND_DMABUF_HEADER}" "${REMOTE_WAYLAND_DMABUF_CODE}"
                COMMAND "${REMOTE_WAYLAND_SCANNER}" client-header "${REMOTE_WAYLAND_DMABUF_XML}" "${REMOTE_WAYLAND_DMABUF_HEADER}"
                COMMAND "${REMOTE_WAYLAND_SCANNER}" private-code "${REMOTE_WAYLAND_DMABUF_XML}" "${REMOTE_WAYLAND_DMABUF_CODE}"
                DEPENDS "${REMOTE_WAYLAND_DMABUF_XML}" VERBATIM)
            set(REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK TRUE)
        endif()
    endif()
endif()

# Agent codec acceleration is optional: all unsupported builds retain JPEG.
set(REMOTE_FFMPEG_HWCODEC_TARGETS)
set(REMOTE_FFMPEG_AUDIO_TARGETS)
find_package(FFmpeg CONFIG QUIET)
find_package(FFMPEG CONFIG QUIET)
if(TARGET FFmpeg::avcodec AND TARGET FFmpeg::avutil AND TARGET FFmpeg::swscale)
    set(REMOTE_FFMPEG_HWCODEC_TARGETS FFmpeg::avcodec FFmpeg::avutil FFmpeg::swscale)
elseif(TARGET FFMPEG::avcodec AND TARGET FFMPEG::avutil AND TARGET FFMPEG::swscale)
    set(REMOTE_FFMPEG_HWCODEC_TARGETS FFMPEG::avcodec FFMPEG::avutil FFMPEG::swscale)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(REMOTE_FFMPEG_HWCODEC QUIET IMPORTED_TARGET
            libavcodec libavutil libswscale)
        if(TARGET PkgConfig::REMOTE_FFMPEG_HWCODEC)
            set(REMOTE_FFMPEG_HWCODEC_TARGETS PkgConfig::REMOTE_FFMPEG_HWCODEC)
        endif()
    endif()
endif()
if(TARGET FFmpeg::avcodec AND TARGET FFmpeg::avutil AND TARGET FFmpeg::swresample)
    set(REMOTE_FFMPEG_AUDIO_TARGETS FFmpeg::avcodec FFmpeg::avutil FFmpeg::swresample)
elseif(TARGET FFMPEG::avcodec AND TARGET FFMPEG::avutil AND TARGET FFMPEG::swresample)
    set(REMOTE_FFMPEG_AUDIO_TARGETS FFMPEG::avcodec FFMPEG::avutil FFMPEG::swresample)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(REMOTE_FFMPEG_AUDIO QUIET IMPORTED_TARGET
            libavcodec libavutil libswresample)
        if(TARGET PkgConfig::REMOTE_FFMPEG_AUDIO)
            set(REMOTE_FFMPEG_AUDIO_TARGETS PkgConfig::REMOTE_FFMPEG_AUDIO)
        endif()
    endif()
endif()
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(ALSA QUIET)
endif()

# Keep Qt's host tools aligned with the selected Qt libraries. This matters on
# developer machines that also expose another Qt installation through PATH.
get_target_property(REMOTE_QT_MOC_EXECUTABLE Qt6::moc IMPORTED_LOCATION)
if(REMOTE_QT_MOC_EXECUTABLE)
    get_filename_component(REMOTE_QT_HOST_LIBEXECS "${REMOTE_QT_MOC_EXECUTABLE}" DIRECTORY)
    get_filename_component(REMOTE_QT_HOST_ROOT "${REMOTE_QT_HOST_LIBEXECS}" DIRECTORY)
    set(REMOTE_QT_HOST_BINS "${REMOTE_QT_HOST_ROOT}/bin")
    foreach(REMOTE_QT_TOOL qmltyperegistrar qmlimportscanner qmlcachegen)
        if(TARGET Qt6::${REMOTE_QT_TOOL}
           AND EXISTS "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}")
            set_target_properties(Qt6::${REMOTE_QT_TOOL} PROPERTIES
                IMPORTED_LOCATION "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}"
                IMPORTED_LOCATION_NONE "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}"
                IMPORTED_LOCATION_DEBUG "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}"
                IMPORTED_LOCATION_RELEASE "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}"
                IMPORTED_LOCATION_RELWITHDEBINFO "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}"
                IMPORTED_LOCATION_MINSIZEREL "${REMOTE_QT_HOST_LIBEXECS}/${REMOTE_QT_TOOL}")
        endif()
    endforeach()
    if(TARGET Qt6::qmllint AND EXISTS "${REMOTE_QT_HOST_BINS}/qmllint")
        set_target_properties(Qt6::qmllint PROPERTIES
            IMPORTED_LOCATION "${REMOTE_QT_HOST_BINS}/qmllint"
            IMPORTED_LOCATION_NONE "${REMOTE_QT_HOST_BINS}/qmllint"
            IMPORTED_LOCATION_DEBUG "${REMOTE_QT_HOST_BINS}/qmllint"
            IMPORTED_LOCATION_RELEASE "${REMOTE_QT_HOST_BINS}/qmllint"
            IMPORTED_LOCATION_RELWITHDEBINFO "${REMOTE_QT_HOST_BINS}/qmllint"
            IMPORTED_LOCATION_MINSIZEREL "${REMOTE_QT_HOST_BINS}/qmllint")
    endif()
endif()

qt_standard_project_setup(REQUIRES 6.4)

add_library(remote_agent_crypto STATIC
    protocol/cpp/AgentCrypto.cpp
    protocol/cpp/AgentCrypto.h
    protocol/cpp/AgentPacketCodec.cpp
    protocol/cpp/AgentPacketCodec.h
)
target_include_directories(remote_agent_crypto PUBLIC protocol/cpp)
target_link_libraries(remote_agent_crypto PUBLIC OpenSSL::Crypto)

set(REMOTE_AGENT_ACCOUNT_SOURCES
    src/agent/AgentGamepadBackend.cpp src/agent/AgentGamepadBackend.h
    src/agent/AgentDeviceModel.cpp src/agent/AgentDeviceModel.h
    src/agent/AgentAccountController.cpp src/agent/AgentAccountController.h
    src/agent/AgentSessionController.cpp src/agent/AgentSessionController.h
)
set(REMOTE_AGENT_INPUT_SOURCES
    src/agent/AgentWindowsKeyMap.h
    src/agent/AgentGamepadChannel.cpp src/agent/AgentGamepadChannel.h
    src/agent/AgentGamepadProtocol.cpp src/agent/AgentGamepadProtocol.h
    src/agent/AgentInputProtocol.cpp src/agent/AgentInputProtocol.h
    src/agent/AgentInputInjector.cpp src/agent/AgentInputInjector.h
    src/agent/AgentInputChannel.cpp src/agent/AgentInputChannel.h
    src/agent/AgentQtInputMapper.cpp src/agent/AgentQtInputMapper.h
    src/agent/AgentWaylandTextInput.cpp src/agent/AgentWaylandTextInput.h
)
set(REMOTE_AGENT_MEDIA_SOURCES
    src/agent/AgentAudioProtocol.cpp src/agent/AgentAudioProtocol.h
    src/agent/AgentAudioJitterBuffer.cpp src/agent/AgentAudioJitterBuffer.h
    src/agent/AgentAudioCodec.cpp src/agent/AgentAudioCodec.h
    src/agent/AgentAudioDevice.cpp src/agent/AgentAudioDevice.h
    src/agent/AgentAudioSession.cpp src/agent/AgentAudioSession.h
    src/agent/AgentClipboardProtocol.cpp src/agent/AgentClipboardProtocol.h
    src/agent/AgentClipboardChannel.cpp src/agent/AgentClipboardChannel.h
    src/agent/AgentFileTransferProtocol.cpp src/agent/AgentFileTransferProtocol.h
    src/agent/AgentFileTransferController.cpp src/agent/AgentFileTransferController.h
    src/agent/AgentProductionComponents.cpp src/agent/AgentProductionComponents.h
    src/agent/AgentMediaCodec.cpp src/agent/AgentMediaCodec.h
    src/agent/AgentRemoteRuntime.cpp src/agent/AgentRemoteRuntime.h
)

set(REMOTE_APP_SOURCES
    src/main.cpp
    src/config/ServerConfiguration.cpp
    src/config/ServerConfiguration.h
    src/update/UpdateController.cpp
    src/update/UpdateController.h
    src/update/UpdateManifest.cpp
    src/update/UpdateManifest.h
    src/update/WindowsUpdateTarget.h
    src/agent/AgentSessionHandshake.cpp
    src/agent/AgentSessionHandshake.h
    src/agent/AgentApiClient.cpp
    src/agent/AgentApiClient.h
    src/agent/AgentIdentityVault.cpp
    src/agent/AgentIdentityVault.h
    src/agent/AgentScreenCapture.cpp
    src/agent/AgentScreenCapture.h
    src/agent/AgentVideoProtocol.cpp
    src/agent/AgentVideoProtocol.h
    src/agent/AgentDesktopStream.cpp
    src/agent/AgentDesktopStream.h
    src/agent/AgentTransport.cpp
    src/agent/AgentTransport.h
    src/agent/AgentRtpVideoTransport.cpp
    src/agent/AgentRtpVideoTransport.h
    ${REMOTE_AGENT_ACCOUNT_SOURCES}
    ${REMOTE_AGENT_INPUT_SOURCES}
    ${REMOTE_AGENT_MEDIA_SOURCES}
    src/core/ConnectionRequest.cpp
    src/core/ConnectionRequest.h
    src/core/ConnectionProfileModel.cpp
    src/core/ConnectionProfileModel.h
    src/core/ClipboardTextCodec.cpp
    src/core/ClipboardTextCodec.h
    src/core/ClipboardMimeCodec.cpp
    src/core/ClipboardMimeCodec.h
    src/core/ClipboardPayload.h
    src/core/FramePacer.cpp
    src/core/FramePacer.h
    src/core/NetworkQualityMonitor.cpp
    src/core/NetworkQualityMonitor.h
    src/core/RemoteDisplaySizing.cpp
    src/core/RemoteDisplaySizing.h
    src/core/SessionController.cpp
    src/core/SessionController.h
    src/diagnostics/BenchmarkRunner.cpp
    src/diagnostics/BenchmarkRunner.h
    src/rdp/FreeRdpBackend.cpp
    src/rdp/FreeRdpBackend.h
    src/rdp/RdpFileClipboard.cpp
    src/rdp/RdpFileClipboard.h
    src/rdp/FreeRdpClientBootstrap.cpp
    src/rdp/FreeRdpClientBootstrap.h
    src/rdp/DisplayLayoutRequestGate.cpp
    src/rdp/DisplayLayoutRequestGate.h
    src/rdp/RdpInputFocus.cpp
    src/rdp/RdpInputFocus.h
    src/rdp/ReconnectPolicy.h
    src/rdp/FrameBoundaryTracker.cpp
    src/rdp/FrameBoundaryTracker.h
    src/rdp/FallbackFrameCoalescer.cpp
    src/rdp/FallbackFrameCoalescer.h
    src/platform/KeyboardCapture.cpp
    src/platform/KeyboardCapture.h
    src/platform/WindowPresentationPolicy.cpp
    src/platform/WindowPresentationPolicy.h
    src/platform/WindowPresentationGuard.cpp
    src/platform/WindowPresentationGuard.h
    src/platform/WaylandVulkanDevice.cpp
    src/platform/WaylandVulkanDevice.h
    src/render/RemoteFrameGeometry.cpp
    src/render/RemoteFrameGeometry.h
    src/render/MobilePointerGesture.cpp
    src/render/MobilePointerGesture.h
    src/render/RdpWheelInput.cpp
    src/render/RdpWheelInput.h
    src/render/RemoteFrameItem.cpp
    src/render/RemoteFrameItem.h
    src/security/CredentialStore.cpp
    src/security/CredentialStore.h
    src/security/CertificateTrustStore.cpp
    src/security/CertificateTrustStore.h
    src/ui/Theme.h
    src/ui/ApplicationIcon.cpp
    src/ui/ApplicationIcon.h
)

if(UNIX AND NOT APPLE AND NOT ANDROID)
    # Linux deployment uses Qt's recursive QML import scanner. Give the target
    # a source directory that cannot contain build trees or old release files.
    add_subdirectory(cmake/pladesk-app)
    target_sources(pladesk PRIVATE ${REMOTE_APP_SOURCES})
    # The PlaDesk module itself is still generated at the top-level build
    # directory, so qmllint needs that explicit import root after isolation.
    set(REMOTE_QML_IMPORT_PATH_OPTION IMPORT_PATH "${CMAKE_BINARY_DIR}")
else()
    # Qt's Android finalizer and the cross-Windows metatype extractor both need
    # the executable and QML module to be created in the same directory.
    qt_add_executable(pladesk ${REMOTE_APP_SOURCES})
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID AND TARGET Qt6::DBus AND
   TARGET PkgConfig::REMOTE_PIPEWIRE)
    target_sources(pladesk PRIVATE
        src/agent/AgentWaylandHeadlessPolicy.h
        src/agent/AgentWaylandPortal.cpp
        src/agent/AgentWaylandPortal.h
        src/agent/AgentWaylandPipeWireCapture.cpp
        src/agent/AgentWaylandPipeWireCapture.h
        src/agent/AgentLinuxInputCodes.cpp
        src/agent/AgentLinuxInputCodes.h
        src/agent/AgentWaylandEisInput.cpp
        src/agent/AgentWaylandEisInput.h)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_WAYLAND_PORTAL=1)
    target_link_libraries(pladesk PRIVATE Qt6::DBus PkgConfig::REMOTE_PIPEWIRE)
    if(TARGET PkgConfig::REMOTE_LIBEI)
        target_compile_definitions(pladesk PRIVATE REMOTE_HAS_LIBEI=1)
        target_link_libraries(pladesk PRIVATE PkgConfig::REMOTE_LIBEI)
        message(STATUS "PlaDesk: Wayland Portal input uses persistent libei/EIS")
    else()
        message(WARNING "PlaDesk: libei unavailable; Wayland Portal input uses D-Bus fallback")
    endif()
    message(STATUS "PlaDesk: Ubuntu Wayland Portal/PipeWire controlled endpoint enabled")
else()
    message(STATUS "PlaDesk: Wayland controlled endpoint unavailable")
endif()

if(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY=1)
    target_sources(pladesk PRIVATE
        "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_HEADER}"
        "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_CODE}")
    target_include_directories(pladesk PRIVATE "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}")
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT=1)
    target_link_libraries(pladesk PRIVATE Qt6::GuiPrivate PkgConfig::REMOTE_WAYLAND_CLIENT)
    message(STATUS "PlaDesk: native Wayland shortcut capture enabled")
else()
    message(STATUS "PlaDesk: native Wayland shortcut capture unavailable")
endif()

function(remote_enable_wayland_vulkan_affinity target)
    if(REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK)
        target_sources(${target} PRIVATE "${REMOTE_WAYLAND_DMABUF_HEADER}" "${REMOTE_WAYLAND_DMABUF_CODE}")
        target_include_directories(${target} PRIVATE "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}")
        target_compile_definitions(${target} PRIVATE REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK=1)
        target_link_libraries(${target} PRIVATE PkgConfig::REMOTE_WAYLAND_CLIENT)
    endif()
endfunction()
remote_enable_wayland_vulkan_affinity(pladesk)

target_compile_definitions(pladesk PRIVATE
    REMOTE_APP_VERSION="${PROJECT_VERSION}"
    REMOTE_WINDOWS_RUNTIME_ABI="${REMOTE_WINDOWS_RUNTIME_ABI}")

if(ANDROID)
    set(REMOTE_PLATFORM_QML qml/AndroidMain.qml)
    # Qt 6.6 cross-build qmllint combines the host tool's built-in Qt types
    # with the target ABI's QML tree. QuickDialogs2 is consequently reported
    # twice even though both copies come from the same Qt release. Replace the
    # generated lint target below so only this known import diagnostic is
    # informational; QML compilation and every other lint category stay hard.
    set(REMOTE_QML_MODULE_LINT_OPTION NO_LINT)
else()
    # Keep the Android shell in desktop resources as well so designers and
    # tests can exercise it with --mobile-preview without an Android device.
    set(REMOTE_PLATFORM_QML
        qml/Main.qml
        qml/AndroidMain.qml)
endif()

set(REMOTE_QML_FILES
    ${REMOTE_PLATFORM_QML}
    qml/components/AppButton.qml
    qml/components/WindowChrome.qml
    qml/components/AppCheckBox.qml
    qml/components/LabeledField.qml
    qml/components/StatusPill.qml
    qml/components/AgentDashboard.qml
    qml/components/AgentTelemetryOverlay.qml
    qml/components/MobileDisplayPopup.qml
    qml/components/MobileToolButton.qml
    qml/components/AgentDeviceCard.qml
    qml/components/AgentFileTransferPanel.qml
    qml/components/ConnectionModeSwitch.qml
    qml/components/SavedConnectionsPopup.qml
    qml/components/CertificateTrustDialog.qml
    qml/components/RdpFullscreenDock.qml)

qt_add_qml_module(pladesk
    URI PlaDesk
    VERSION 1.0
    RESOURCE_PREFIX /
    NO_CACHEGEN
    ${REMOTE_QML_MODULE_LINT_OPTION}
    ${REMOTE_QML_IMPORT_PATH_OPTION}
    DEPENDENCIES QtQuick
    QML_FILES
        ${REMOTE_QML_FILES}
)

if(ANDROID)
    get_filename_component(REMOTE_QT_TARGET_PREFIX "${Qt6_DIR}/../../.." ABSOLUTE)
    add_custom_target(remote_qmllint
        COMMAND $<TARGET_FILE:Qt6::qmllint>
            --import info
            --bare
            -I "${CMAKE_CURRENT_BINARY_DIR}"
            -I "${REMOTE_QT_TARGET_PREFIX}/qml"
            --resource "${CMAKE_CURRENT_BINARY_DIR}/.rcc/qmake_Remote.qrc"
            --resource "${CMAKE_CURRENT_BINARY_DIR}/.rcc/remote_raw_qml_0.qrc"
            ${REMOTE_QML_FILES}
        DEPENDS remote_qmltyperegistration remote_tooling
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        VERBATIM)
endif()

target_include_directories(pladesk PRIVATE src src/core src/agent src/render src/diagnostics src/ui)
if(WIN32)
    set(REMOTE_WINDOWS_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/io.remote.rdp.ico")
    configure_file(packaging/windows/pladesk.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/pladesk-icon.rc" @ONLY)
    target_sources(pladesk PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/pladesk-icon.rc"
        src/host/WindowsHostPresence.cpp
        src/ui/WindowsTrayController.cpp
        src/ui/WindowsTrayController.h
        src/host/WindowsHostPresence.h
        src/host/WindowsSecureDesktopClient.cpp
        src/host/WindowsSecureDesktopClient.h
        src/host/WindowsSecureDesktopShared.h
        src/platform/WindowsVirtualDisplayClient.cpp
        src/platform/WindowsVirtualDisplayClient.h
        src/platform/WindowsVirtualDisplayProtocol.h)
    set_target_properties(pladesk PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_libraries(pladesk PRIVATE advapi32 d3d11 dxgi wtsapi32)

    add_executable(pladesk-install WIN32 src/setup/WindowsSetupLauncher.cpp)
    target_compile_definitions(pladesk-install PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN REMOTE_SETUP_UNINSTALL=0)
    target_link_libraries(pladesk-install PRIVATE advapi32 shell32)

    add_executable(pladesk-uninstall WIN32 src/setup/WindowsSetupLauncher.cpp)
    target_compile_definitions(pladesk-uninstall PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN REMOTE_SETUP_UNINSTALL=1)
    target_link_libraries(pladesk-uninstall PRIVATE advapi32 shell32)

    # Headless Windows service and its per-session desktop host. Packaging and
    # runtime media bridging remain explicit release gates below.
    add_executable(pladesk-host-service WIN32
        src/host/WindowsHostServiceMain.cpp
        src/host/WindowsHostIpc.cpp
        src/host/WindowsHostIpc.h
        src/host/WindowsHostProtocol.cpp
        src/host/WindowsHostProtocol.h
        src/host/WindowsHostStateMachine.cpp
        src/host/WindowsHostStateMachine.h
        src/host/WindowsHostSessionSelector.cpp
        src/host/WindowsHostSessionSelector.h
        src/host/WindowsVirtualDisplayDeviceHost.cpp
        src/host/WindowsVirtualDisplayDeviceHost.h
    )
    target_include_directories(pladesk-host-service PRIVATE src)
    target_compile_definitions(pladesk-host-service PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
    target_link_libraries(pladesk-host-service PRIVATE
        advapi32 bcrypt userenv wtsapi32 shell32)

    add_executable(pladesk-session-host WIN32
        src/host/WindowsSessionHostMain.cpp
        src/host/WindowsSecureDesktopServer.cpp
        src/host/WindowsSecureDesktopServer.h
        src/host/WindowsSecureDesktopShared.h
        src/host/WindowsHostIpc.cpp
        src/host/WindowsHostIpc.h
        src/host/WindowsHostProtocol.cpp
        src/host/WindowsHostProtocol.h
        src/host/WindowsHostStateMachine.cpp
        src/host/WindowsHostStateMachine.h
        src/agent/AgentWindowsKeyMap.h
    )
    target_include_directories(pladesk-session-host PRIVATE src)
    target_compile_definitions(pladesk-session-host PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
    target_link_libraries(pladesk-session-host PRIVATE
        advapi32 gdi32 userenv wtsapi32 shell32)

    add_executable(pladesk-agent-host WIN32
        src/host/WindowsAgentHostMain.cpp
        src/config/ServerConfiguration.cpp
        src/config/ServerConfiguration.h
        src/host/WindowsHostIpc.cpp
        src/host/WindowsHostIpc.h
        src/host/WindowsHostPresence.cpp
        src/host/WindowsHostPresence.h
        src/host/WindowsSecureDesktopClient.cpp
        src/host/WindowsSecureDesktopClient.h
        src/host/WindowsSecureDesktopShared.h
        src/host/WindowsHostProtocol.cpp
        src/host/WindowsHostProtocol.h
        src/platform/WindowsVirtualDisplayClient.cpp
        src/platform/WindowsVirtualDisplayClient.h
        src/platform/WindowsVirtualDisplayProtocol.h
        src/agent/AgentApiClient.cpp
        src/agent/AgentApiClient.h
        src/agent/AgentIdentityVault.cpp
        src/agent/AgentIdentityVault.h
        src/agent/AgentSessionHandshake.cpp
        src/agent/AgentSessionHandshake.h
        src/agent/AgentScreenCapture.cpp
        src/agent/AgentScreenCapture.h
        src/agent/AgentVideoProtocol.cpp
        src/agent/AgentVideoProtocol.h
        src/agent/AgentDesktopStream.cpp
        src/agent/AgentDesktopStream.h
        src/agent/AgentTransport.cpp
        src/agent/AgentTransport.h
        src/agent/AgentRtpVideoTransport.cpp
        src/agent/AgentRtpVideoTransport.h
        ${REMOTE_AGENT_ACCOUNT_SOURCES}
        ${REMOTE_AGENT_INPUT_SOURCES}
        ${REMOTE_AGENT_MEDIA_SOURCES}
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
        src/core/ClipboardMimeCodec.cpp
        src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
    )
    target_include_directories(pladesk-agent-host PRIVATE src src/agent protocol/cpp)
    target_compile_definitions(pladesk-agent-host PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN REMOTE_HAS_SECURE_DESKTOP_BRIDGE=1
        REMOTE_APP_VERSION="${PROJECT_VERSION}")
    target_link_libraries(pladesk-agent-host PRIVATE
        Qt6::Core Qt6::Gui Qt6::Network Qt6Keychain::Qt6Keychain
        remote_agent_crypto winpr d3d11 dxgi wtsapi32 advapi32 shell32 userenv
        ole32 uuid winmm)
    target_compile_definitions(pladesk-agent-host PRIVATE REMOTE_HAS_VIGEM_GAMEPAD=1)
    target_link_libraries(pladesk-agent-host PRIVATE ViGEmClient::ViGEmClient setupapi)
    if(TARGET LibDataChannel::LibDataChannel)
        target_compile_definitions(pladesk-agent-host PRIVATE REMOTE_HAS_LIBDATACHANNEL=1)
        if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
            target_compile_definitions(pladesk-agent-host PRIVATE REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
        endif()
        target_link_libraries(pladesk-agent-host PRIVATE LibDataChannel::LibDataChannel)
    endif()
    if(REMOTE_FFMPEG_HWCODEC_TARGETS)
        target_compile_definitions(pladesk-agent-host PRIVATE REMOTE_HAS_FFMPEG_HWCODEC=1)
        target_link_libraries(pladesk-agent-host PRIVATE ${REMOTE_FFMPEG_HWCODEC_TARGETS})
    endif()
    if(REMOTE_FFMPEG_AUDIO_TARGETS)
        target_compile_definitions(pladesk-agent-host PRIVATE REMOTE_HAS_FFMPEG_AUDIO=1)
        target_link_libraries(pladesk-agent-host PRIVATE ${REMOTE_FFMPEG_AUDIO_TARGETS})
    endif()
    if(MINGW)
        # The LocalSystem service and Winlogon helper must remain launchable
        # before any user-scoped Qt runtime directory is available.
        target_link_options(pladesk-host-service PRIVATE -static -static-libgcc -static-libstdc++)
        target_link_options(pladesk-session-host PRIVATE -static -static-libgcc -static-libstdc++)
        target_link_options(pladesk-install PRIVATE -static -static-libgcc -static-libstdc++)
        target_link_options(pladesk-uninstall PRIVATE -static -static-libgcc -static-libstdc++)
    elseif(MSVC)
        set_property(TARGET pladesk-install pladesk-uninstall PROPERTY MSVC_RUNTIME_LIBRARY
            "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()

    add_executable(pladesk-updater WIN32 src/update/WindowsUpdateHelper.cpp)
    target_compile_definitions(pladesk-updater PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
    target_link_libraries(pladesk-updater PRIVATE advapi32 bcrypt shell32 userenv)
    if(MINGW)
        target_link_options(pladesk-updater PRIVATE -static -static-libgcc -static-libstdc++)
    elseif(MSVC)
        set_property(TARGET pladesk-updater PROPERTY MSVC_RUNTIME_LIBRARY
            "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()

target_link_libraries(pladesk PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::QuickDialogs2
    Qt6Keychain::Qt6Keychain
    remote_agent_crypto
    freerdp
    freerdp-client
    winpr
)

if(TARGET LibDataChannel::LibDataChannel)
    message(STATUS "PlaDesk: native Agent transport enabled with libdatachannel")
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_LIBDATACHANNEL=1)
    if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
        target_compile_definitions(pladesk PRIVATE REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
    endif()
    target_link_libraries(pladesk PRIVATE LibDataChannel::LibDataChannel)
else()
    message(STATUS "PlaDesk: libdatachannel not found; native Agent transport is unavailable")
endif()

if(TARGET X11::xcb)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_X11_KEYBOARD_CAPTURE=1)
    target_link_libraries(pladesk PRIVATE X11::xcb)
endif()

if(REMOTE_HAS_XTEST_INPUT)
    message(STATUS "PlaDesk: X11 XTest host input enabled")
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_XTEST_INPUT=1)
    target_include_directories(pladesk PRIVATE "${REMOTE_XTEST_INCLUDE_DIR}")
    target_link_libraries(pladesk PRIVATE X11::X11 "${REMOTE_XTEST_LIBRARY}")
else()
    message(STATUS "PlaDesk: X11 XTest host input unavailable; Linux host injection disabled")
endif()

if(REMOTE_FFMPEG_HWCODEC_TARGETS)
    message(STATUS "PlaDesk: FFmpeg Agent hardware codec support enabled")
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_FFMPEG_HWCODEC=1)
    target_link_libraries(pladesk PRIVATE ${REMOTE_FFMPEG_HWCODEC_TARGETS})
else()
    message(STATUS "PlaDesk: FFmpeg Agent hardware codec support unavailable; using JPEG fallback")
endif()

if(REMOTE_FFMPEG_AUDIO_TARGETS)
    message(STATUS "PlaDesk: FFmpeg Opus audio codec support enabled")
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_FFMPEG_AUDIO=1)
    target_link_libraries(pladesk PRIVATE ${REMOTE_FFMPEG_AUDIO_TARGETS})
else()
    message(STATUS "PlaDesk: FFmpeg Opus audio codec support unavailable")
endif()

if(WIN32)
    target_link_libraries(pladesk PRIVATE Qt6::Widgets d3d11 dxgi shell32 ole32 uuid winmm)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_VIGEM_GAMEPAD=1)
    target_link_libraries(pladesk PRIVATE ViGEmClient::ViGEmClient setupapi)
endif()

if(ANDROID)
    target_link_libraries(pladesk PRIVATE aaudio)
    set(REMOTE_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/android-package")
    file(REMOVE_RECURSE "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/android/"
        DESTINATION "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}")
    file(MAKE_DIRECTORY "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}/assets")
    configure_file("${REMOTE_CONFIG_FILE}"
        "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}/assets/remote-server.json" COPYONLY)
    configure_file("${REMOTE_CA_FILE}"
        "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}/assets/personal-server-ca.pem" COPYONLY)
    configure_file("${CMAKE_CURRENT_BINARY_DIR}/pladesk-release.json"
        "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}/assets/pladesk-release.json" COPYONLY)
    set_property(TARGET pladesk PROPERTY
        QT_ANDROID_PACKAGE_SOURCE_DIR "${REMOTE_ANDROID_PACKAGE_SOURCE_DIR}")
    set_property(TARGET pladesk PROPERTY QT_ANDROID_PACKAGE_NAME "io.remote.rdp")
    set_property(TARGET pladesk PROPERTY QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}")
    set_property(TARGET pladesk PROPERTY QT_ANDROID_VERSION_CODE ${REMOTE_VERSION_CODE})
    set_property(TARGET pladesk PROPERTY QT_ANDROID_MIN_SDK_VERSION 28)

    # FreeRDP's official Android superbuild installs its own shared runtime
    # dependencies beside the CMake packages. Add every ABI-matched shared
    # library to androiddeployqt so codecs and crypto backends are not omitted
    # merely because they are loaded through an ELF dependency.
    if(REMOTE_FREERDP_ROOT)
        file(GLOB REMOTE_ANDROID_EXTRA_LIBS CONFIGURE_DEPENDS
            "${REMOTE_FREERDP_ROOT}/lib/lib*.so")
        if(REMOTE_ANDROID_EXTRA_LIBS)
            set_property(TARGET pladesk APPEND PROPERTY
                QT_ANDROID_EXTRA_LIBS "${REMOTE_ANDROID_EXTRA_LIBS}")
        endif()
    endif()
endif()

if(TARGET ALSA::ALSA)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_ALSA_AUDIO=1)
    target_link_libraries(pladesk PRIVATE ALSA::ALSA)
endif()

if(TARGET PkgConfig::REMOTE_PIPEWIRE)
    target_compile_definitions(pladesk PRIVATE REMOTE_HAS_PIPEWIRE_AUDIO=1)
    target_link_libraries(pladesk PRIVATE PkgConfig::REMOTE_PIPEWIRE)
endif()

if(MSVC)
    target_compile_options(pladesk PRIVATE /W4 /permissive-)
else()
    target_compile_options(pladesk PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The executable is created in an isolated source directory so Qt's deployment
# scanner cannot recursively treat build trees and old packages as application
# QML. Finalize only after every platform-specific property has been attached.
if(UNIX AND NOT APPLE AND NOT ANDROID)
    qt_finalize_executable(pladesk)
endif()

install(TARGETS pladesk
    BUNDLE DESTINATION .
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)
if(WIN32)
    install(FILES "${REMOTE_CONFIG_FILE}" "${REMOTE_CA_FILE}"
                  "${CMAKE_CURRENT_BINARY_DIR}/pladesk-release.json"
        DESTINATION bin)
else()
    install(FILES "${REMOTE_CONFIG_FILE}" "${REMOTE_CA_FILE}"
                  "${CMAKE_CURRENT_BINARY_DIR}/pladesk-release.json"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/remote")
endif()
if(WIN32)
    install(TARGETS pladesk-updater pladesk-host-service pladesk-agent-host pladesk-session-host
                    pladesk-install pladesk-uninstall
        RUNTIME DESTINATION bin)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    install(FILES packaging/linux/io.remote.rdp.desktop
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
    install(FILES assets/icons/io.remote.rdp.svg
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/apps")

    # Keep Ubuntu releases versioned and installable like the Windows installer
    # and Android APK. Runtime library dependencies are derived from the built
    # executable; QML modules are declared explicitly because they are loaded
    # dynamically and are therefore invisible to dpkg-shlibdeps.
    set(CPACK_GENERATOR "DEB")
    set(CPACK_PACKAGE_NAME "pladesk-rdp")
    # The desktop ID and icon are shared with the previous Debian package.
    set(CPACK_DEBIAN_PACKAGE_REPLACES "remote-rdp")
    set(CPACK_DEBIAN_PACKAGE_CONFLICTS "remote-rdp")
    set(CPACK_PACKAGE_VENDOR "PlaDesk")
    set(CPACK_PACKAGE_CONTACT "PlaDesk self-hosted administrator")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
        "PlaDesk desktop client and authenticated Agent host")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION "net")
    set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS
        "qml6-module-qtquick, qml6-module-qtquick-controls, qml6-module-qtquick-dialogs, qml6-module-qtquick-layouts")
    set(CPACK_PACKAGE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist")
    include(CPack)
endif()

if(REMOTE_BUILD_TESTS)
    enable_testing()
    option(REMOTE_TEST_ON_USER_DESKTOP
        "Opt in to presentation tests on the active desktop instead of private Wayland" OFF)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT REMOTE_TEST_ON_USER_DESKTOP)
        find_program(REMOTE_TEST_GNOME_SHELL gnome-shell)
        find_program(REMOTE_TEST_DBUS_RUN_SESSION dbus-run-session)
        find_program(REMOTE_TEST_GDBUS gdbus)
        find_program(REMOTE_TEST_GSETTINGS gsettings)
        find_program(REMOTE_TEST_BASH bash)
        find_program(REMOTE_TEST_TIMEOUT timeout)
    endif()
    function(remote_add_presentation_test name target)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT REMOTE_TEST_ON_USER_DESKTOP)
            if(REMOTE_TEST_GNOME_SHELL AND REMOTE_TEST_DBUS_RUN_SESSION AND
               REMOTE_TEST_GDBUS AND REMOTE_TEST_GSETTINGS AND REMOTE_TEST_BASH AND
               REMOTE_TEST_TIMEOUT)
                add_test(NAME ${name} COMMAND "${REMOTE_TEST_BASH}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-isolated-wayland.sh"
                    $<TARGET_FILE:${target}> ${ARGN})
            else()
                add_test(NAME ${name} COMMAND ${target} ${ARGN})
                set_tests_properties(${name} PROPERTIES DISABLED TRUE)
                message(STATUS "${name}: disabled (isolated Wayland tools unavailable; GPU presentation not verified)")
            endif()
        else()
            add_test(NAME ${name} COMMAND ${target} ${ARGN})
        endif()
    endfunction()
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)

    qt_add_executable(remote_fullscreen_tests
        tests/tst_fullscreen.cpp
        src/platform/WindowPresentationPolicy.cpp
        src/platform/WindowPresentationPolicy.h
        src/platform/WaylandVulkanDevice.cpp
        src/platform/WaylandVulkanDevice.h
        src/platform/WindowPresentationGuard.cpp
        src/platform/WindowPresentationGuard.h)
    remote_enable_wayland_vulkan_affinity(remote_fullscreen_tests)
    target_include_directories(remote_fullscreen_tests PRIVATE src)
    if(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
        target_compile_definitions(remote_fullscreen_tests PRIVATE REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY=1)
        target_link_libraries(remote_fullscreen_tests PRIVATE Qt6::GuiPrivate)
    endif()
target_compile_definitions(remote_fullscreen_tests PRIVATE
    REMOTE_MAIN_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/Main.qml"
    REMOTE_RDP_FULLSCREEN_DOCK_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/components/RdpFullscreenDock.qml"
    REMOTE_KEYBOARD_CAPTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/platform/KeyboardCapture.cpp")
    target_link_libraries(remote_fullscreen_tests PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
    if(TARGET X11::xcb)
        target_compile_definitions(remote_fullscreen_tests PRIVATE REMOTE_HAS_X11_KEYBOARD_CAPTURE=1)
        target_link_libraries(remote_fullscreen_tests PRIVATE X11::xcb Qt6::GuiPrivate)
    endif()
    remote_add_presentation_test(remote_fullscreen_tests remote_fullscreen_tests)
    add_test(NAME remote_fullscreen_offscreen_tests COMMAND remote_fullscreen_tests)
    set_tests_properties(remote_fullscreen_offscreen_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QSG_RHI_BACKEND=software")

    qt_add_executable(remote_update_manifest_tests
        tests/tst_updatemanifest.cpp
        src/update/UpdateManifest.cpp
        src/update/UpdateManifest.h)
    target_include_directories(remote_update_manifest_tests PRIVATE src)
    target_include_directories(remote_update_manifest_tests PRIVATE protocol/cpp)
    target_link_libraries(remote_update_manifest_tests PRIVATE
        Qt6::Core Qt6::Test remote_agent_crypto)
    add_test(NAME remote_update_manifest_tests COMMAND remote_update_manifest_tests)

    qt_add_executable(remote_windows_update_helper_tests
        tests/tst_windowsupdatehelper.cpp)
    target_link_libraries(remote_windows_update_helper_tests PRIVATE Qt6::Core Qt6::Test)
    if(WIN32)
        target_link_libraries(remote_windows_update_helper_tests PRIVATE
            advapi32 bcrypt shell32 userenv)
    endif()
    add_test(NAME remote_windows_update_helper_tests COMMAND remote_windows_update_helper_tests)

    qt_add_executable(remote_agent_windows_key_map_tests
        tests/tst_agentwindowskeymap.cpp src/agent/AgentWindowsKeyMap.h)
    target_include_directories(remote_agent_windows_key_map_tests PRIVATE src)
    target_link_libraries(remote_agent_windows_key_map_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_agent_windows_key_map_tests COMMAND remote_agent_windows_key_map_tests)

    qt_add_executable(remote_windows_host_protocol_tests
        tests/tst_windowshostprotocol.cpp
        src/host/WindowsHostProtocol.cpp
        src/host/WindowsHostProtocol.h
    )
    target_include_directories(remote_windows_host_protocol_tests PRIVATE src)
    target_link_libraries(remote_windows_host_protocol_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_windows_host_protocol_tests COMMAND remote_windows_host_protocol_tests)

    qt_add_executable(remote_windows_host_state_machine_tests
        tests/tst_windowshoststatemachine.cpp
        src/host/WindowsHostStateMachine.cpp
        src/host/WindowsHostStateMachine.h
    )
    target_include_directories(remote_windows_host_state_machine_tests PRIVATE src)
    target_link_libraries(remote_windows_host_state_machine_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_windows_host_state_machine_tests COMMAND remote_windows_host_state_machine_tests)

    qt_add_executable(remote_windows_host_session_selector_tests
        tests/tst_windowshostsessionselector.cpp
        src/host/WindowsHostSessionSelector.cpp
        src/host/WindowsHostSessionSelector.h
    )
    target_include_directories(remote_windows_host_session_selector_tests PRIVATE src)
    target_link_libraries(remote_windows_host_session_selector_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_windows_host_session_selector_tests COMMAND remote_windows_host_session_selector_tests)

    # The identity policy has no Win32 runtime dependency on Linux, so build
    # the reviewed IPC and protocol sources there as a fail-closed test seam.
    qt_add_executable(remote_windows_host_ipc_tests
        tests/tst_windowshostipc.cpp
        src/host/WindowsHostIpc.cpp
        src/host/WindowsHostIpc.h
        src/host/WindowsHostProtocol.cpp
        src/host/WindowsHostProtocol.h
        src/host/WindowsHostStateMachine.cpp
        src/host/WindowsHostStateMachine.h
    )
    target_include_directories(remote_windows_host_ipc_tests PRIVATE src)
    target_link_libraries(remote_windows_host_ipc_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_windows_host_ipc_tests COMMAND remote_windows_host_ipc_tests)

    if(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
        qt_add_executable(remote_wayland_keyboard_capture_tests
            tests/tst_waylandkeyboardcapture.cpp
            src/platform/KeyboardCapture.cpp
            src/platform/KeyboardCapture.h
            "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_HEADER}"
            "${REMOTE_WAYLAND_SHORTCUT_PROTOCOL_CODE}")
        target_include_directories(remote_wayland_keyboard_capture_tests PRIVATE
            src "${REMOTE_WAYLAND_PROTOCOL_GENERATED_DIR}")
        target_compile_definitions(remote_wayland_keyboard_capture_tests PRIVATE
            REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT=1)
        target_link_libraries(remote_wayland_keyboard_capture_tests PRIVATE
            Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::Test
            PkgConfig::REMOTE_WAYLAND_CLIENT)
        add_test(NAME remote_wayland_keyboard_capture_tests
            COMMAND remote_wayland_keyboard_capture_tests)
        set_tests_properties(remote_wayland_keyboard_capture_tests PROPERTIES LABELS integration)
    endif()

    set(REMOTE_AGENT_FOUNDATION_TEST_SOURCES
        src/agent/AgentApiClient.cpp src/agent/AgentApiClient.h
        src/agent/AgentIdentityVault.cpp src/agent/AgentIdentityVault.h
        src/agent/AgentSessionHandshake.cpp src/agent/AgentSessionHandshake.h
        src/agent/AgentTransport.cpp src/agent/AgentTransport.h
        ${REMOTE_AGENT_ACCOUNT_SOURCES}
    )
    set(REMOTE_AGENT_RUNTIME_TEST_SOURCES
        ${REMOTE_AGENT_FOUNDATION_TEST_SOURCES}
        src/agent/AgentRtpVideoTransport.cpp src/agent/AgentRtpVideoTransport.h
        src/agent/AgentScreenCapture.cpp src/agent/AgentScreenCapture.h
        src/agent/AgentVideoProtocol.cpp src/agent/AgentVideoProtocol.h
        src/agent/AgentDesktopStream.cpp src/agent/AgentDesktopStream.h
        ${REMOTE_AGENT_INPUT_SOURCES}
        ${REMOTE_AGENT_MEDIA_SOURCES}
    )
    function(remote_configure_agent_test target)
        target_include_directories(${target} PRIVATE src src/agent protocol/cpp)
        target_link_libraries(${target} PRIVATE
            Qt6::Core Qt6::Gui Qt6::Network Qt6::Test Qt6Keychain::Qt6Keychain
            remote_agent_crypto)
        if(TARGET LibDataChannel::LibDataChannel)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_LIBDATACHANNEL=1)
            if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
                target_compile_definitions(${target} PRIVATE REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
            endif()
            target_link_libraries(${target} PRIVATE LibDataChannel::LibDataChannel)
        endif()
        if(REMOTE_HAS_XTEST_INPUT)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_XTEST_INPUT=1)
            target_include_directories(${target} PRIVATE "${REMOTE_XTEST_INCLUDE_DIR}")
            target_link_libraries(${target} PRIVATE X11::X11 "${REMOTE_XTEST_LIBRARY}")
        endif()
        if(REMOTE_FFMPEG_HWCODEC_TARGETS)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_FFMPEG_HWCODEC=1)
            target_link_libraries(${target} PRIVATE ${REMOTE_FFMPEG_HWCODEC_TARGETS})
        endif()
        if(REMOTE_FFMPEG_AUDIO_TARGETS)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_FFMPEG_AUDIO=1)
            target_link_libraries(${target} PRIVATE ${REMOTE_FFMPEG_AUDIO_TARGETS})
        endif()
        if(TARGET ALSA::ALSA)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_ALSA_AUDIO=1)
            target_link_libraries(${target} PRIVATE ALSA::ALSA)
        endif()
        if(TARGET PkgConfig::REMOTE_PIPEWIRE)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_PIPEWIRE_AUDIO=1)
            target_link_libraries(${target} PRIVATE PkgConfig::REMOTE_PIPEWIRE)
        endif()
        if(WIN32)
            target_sources(${target} PRIVATE
                src/host/WindowsSecureDesktopClient.cpp
                src/host/WindowsSecureDesktopClient.h
                src/host/WindowsSecureDesktopShared.h)
            target_compile_definitions(${target} PRIVATE REMOTE_HAS_VIGEM_GAMEPAD=1)
            target_link_libraries(${target} PRIVATE
                wtsapi32 ViGEmClient::ViGEmClient setupapi ole32 uuid winmm)
        endif()
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /permissive-)
        else()
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
    endfunction()
    qt_add_executable(remote_agent_packet_tests
        tests/tst_agentpacketcodec.cpp
    )
    target_link_libraries(remote_agent_packet_tests PRIVATE Qt6::Core Qt6::Test remote_agent_crypto)
    add_test(NAME remote_agent_packet_tests COMMAND remote_agent_packet_tests)

    qt_add_executable(remote_agent_video_tests
        tests/tst_agentvideoprotocol.cpp
        src/agent/AgentVideoProtocol.cpp
        src/agent/AgentVideoProtocol.h
    )
    target_include_directories(remote_agent_video_tests PRIVATE src src/agent protocol/cpp)
    target_link_libraries(remote_agent_video_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_agent_video_tests COMMAND remote_agent_video_tests)

    function(remote_configure_windows_capture_test target)
        if(WIN32)
            target_sources(${target} PRIVATE
                src/host/WindowsSecureDesktopClient.cpp
                src/host/WindowsSecureDesktopClient.h
                src/host/WindowsSecureDesktopShared.h)
            target_link_libraries(${target} PRIVATE wtsapi32)
        endif()
    endfunction()

    qt_add_executable(remote_agent_screen_capture_tests
        tests/tst_agentscreencapture.cpp
        src/agent/AgentScreenCapture.cpp
        src/agent/AgentScreenCapture.h
    )
    target_include_directories(remote_agent_screen_capture_tests PRIVATE src)
    target_link_libraries(remote_agent_screen_capture_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
    remote_configure_windows_capture_test(remote_agent_screen_capture_tests)
    add_test(NAME remote_agent_screen_capture_tests COMMAND remote_agent_screen_capture_tests)
    set_tests_properties(remote_agent_screen_capture_tests PROPERTIES
        TIMEOUT 10
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    if(TARGET LibDataChannel::LibDataChannel)
        qt_add_executable(remote_agent_desktop_stream_tests
            tests/tst_agentdesktopstream.cpp
            src/agent/AgentRtpVideoTransport.cpp
            src/agent/AgentRtpVideoTransport.h
            src/agent/AgentDesktopStream.cpp
            src/agent/AgentDesktopStream.h
            src/agent/AgentScreenCapture.cpp
            src/agent/AgentScreenCapture.h
            src/agent/AgentVideoProtocol.cpp
            src/agent/AgentVideoProtocol.h
            src/agent/AgentMediaCodec.cpp
            src/agent/AgentMediaCodec.h
            src/agent/AgentTransport.cpp
            src/agent/AgentTransport.h
        )
        target_include_directories(remote_agent_desktop_stream_tests PRIVATE src src/agent protocol/cpp)
        target_compile_definitions(remote_agent_desktop_stream_tests PRIVATE
            REMOTE_HAS_LIBDATACHANNEL=1)
        if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
            target_compile_definitions(remote_agent_desktop_stream_tests PRIVATE
                REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
        endif()
        target_link_libraries(remote_agent_desktop_stream_tests PRIVATE
            Qt6::Core Qt6::Gui Qt6::Test remote_agent_crypto LibDataChannel::LibDataChannel)
        remote_configure_windows_capture_test(remote_agent_desktop_stream_tests)
        if(REMOTE_FFMPEG_HWCODEC_TARGETS)
            target_compile_definitions(remote_agent_desktop_stream_tests PRIVATE
                REMOTE_HAS_FFMPEG_HWCODEC=1)
            target_link_libraries(remote_agent_desktop_stream_tests PRIVATE
                ${REMOTE_FFMPEG_HWCODEC_TARGETS})
        endif()
        add_test(NAME remote_agent_desktop_stream_tests COMMAND remote_agent_desktop_stream_tests)
        set_tests_properties(remote_agent_desktop_stream_tests PROPERTIES
            TIMEOUT 30
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        qt_add_executable(remote_agent_transport_tests
            tests/tst_agenttransport.cpp
            src/agent/AgentTransport.cpp
            src/agent/AgentTransport.h
            src/agent/AgentSessionHandshake.cpp
            src/agent/AgentSessionHandshake.h
        )
        target_include_directories(remote_agent_transport_tests PRIVATE src)
        target_compile_definitions(remote_agent_transport_tests PRIVATE
            REMOTE_HAS_LIBDATACHANNEL=1)
        if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
            target_compile_definitions(remote_agent_transport_tests PRIVATE
                REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
        endif()
        target_link_libraries(remote_agent_transport_tests PRIVATE
            Qt6::Core Qt6::Test remote_agent_crypto LibDataChannel::LibDataChannel)
        add_test(NAME remote_agent_transport_tests COMMAND remote_agent_transport_tests)
        set_tests_properties(remote_agent_transport_tests PROPERTIES TIMEOUT 20)

        if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
            qt_add_executable(remote_agent_media_e2e_tests
                tests/tst_agentmediae2e.cpp
                src/agent/AgentRtpVideoTransport.cpp
                src/agent/AgentRtpVideoTransport.h
                src/agent/AgentTransport.cpp
                src/agent/AgentTransport.h
            )
            target_include_directories(remote_agent_media_e2e_tests PRIVATE src protocol/cpp)
            target_compile_definitions(remote_agent_media_e2e_tests PRIVATE
                REMOTE_HAS_LIBDATACHANNEL=1 REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
            target_link_libraries(remote_agent_media_e2e_tests PRIVATE
                Qt6::Core Qt6::Test remote_agent_crypto LibDataChannel::LibDataChannel)
            add_test(NAME remote_agent_media_e2e_tests COMMAND remote_agent_media_e2e_tests)
            set_tests_properties(remote_agent_media_e2e_tests PROPERTIES TIMEOUT 30)
        endif()
    endif()

    qt_add_executable(remote_agent_rtp_video_transport_tests
        tests/tst_agentrtpvideotransport.cpp
        src/agent/AgentRtpVideoTransport.cpp
        src/agent/AgentRtpVideoTransport.h
        src/agent/AgentTransport.cpp
        src/agent/AgentTransport.h
    )
    target_include_directories(remote_agent_rtp_video_transport_tests PRIVATE src protocol/cpp)
    target_link_libraries(remote_agent_rtp_video_transport_tests PRIVATE
        Qt6::Core Qt6::Test remote_agent_crypto)
    if(TARGET LibDataChannel::LibDataChannel)
        target_compile_definitions(remote_agent_rtp_video_transport_tests PRIVATE
            REMOTE_HAS_LIBDATACHANNEL=1)
        if(REMOTE_HAS_LIBDATACHANNEL_MEDIA)
            target_compile_definitions(remote_agent_rtp_video_transport_tests PRIVATE
                REMOTE_HAS_LIBDATACHANNEL_MEDIA=1)
        endif()
        target_link_libraries(remote_agent_rtp_video_transport_tests PRIVATE
            LibDataChannel::LibDataChannel)
    endif()
    add_test(NAME remote_agent_rtp_video_transport_tests COMMAND remote_agent_rtp_video_transport_tests)

    qt_add_executable(remote_agent_handshake_tests
        tests/tst_agentsessionhandshake.cpp
        src/agent/AgentSessionHandshake.cpp
        src/agent/AgentSessionHandshake.h
    )
    target_include_directories(remote_agent_handshake_tests PRIVATE src)
    target_link_libraries(remote_agent_handshake_tests PRIVATE Qt6::Core Qt6::Test remote_agent_crypto)
    add_test(NAME remote_agent_handshake_tests COMMAND remote_agent_handshake_tests)

    qt_add_executable(remote_agent_api_tests
        tests/tst_agentapiclient.cpp
        src/agent/AgentApiClient.cpp
        src/agent/AgentApiClient.h
    )
    target_include_directories(remote_agent_api_tests PRIVATE src)
    target_link_libraries(remote_agent_api_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
    add_test(NAME remote_agent_api_tests COMMAND remote_agent_api_tests)

    qt_add_executable(remote_server_configuration_tests
        tests/tst_serverconfiguration.cpp
        src/config/ServerConfiguration.cpp
        src/config/ServerConfiguration.h
    )
    target_include_directories(remote_server_configuration_tests PRIVATE src)
    target_compile_definitions(remote_server_configuration_tests PRIVATE
        REMOTE_TEST_CA_PATH="${REMOTE_CA_FILE}")
    target_link_libraries(remote_server_configuration_tests PRIVATE
        Qt6::Core Qt6::Network Qt6::Test)
    add_test(NAME remote_server_configuration_tests COMMAND remote_server_configuration_tests)

    qt_add_executable(remote_agent_device_model_tests
        tests/tst_agentdevicemodel.cpp
        src/agent/AgentDeviceModel.cpp src/agent/AgentDeviceModel.h
    )
    remote_configure_agent_test(remote_agent_device_model_tests)
    add_test(NAME remote_agent_device_model_tests COMMAND remote_agent_device_model_tests)

    qt_add_executable(remote_agent_account_controller_tests
        tests/tst_agentaccountcontroller.cpp
        src/agent/AgentGamepadBackend.cpp src/agent/AgentGamepadBackend.h
        src/agent/AgentApiClient.cpp src/agent/AgentApiClient.h
        src/agent/AgentIdentityVault.cpp src/agent/AgentIdentityVault.h
        src/agent/AgentSessionHandshake.cpp src/agent/AgentSessionHandshake.h
        src/agent/AgentDeviceModel.cpp src/agent/AgentDeviceModel.h
        src/agent/AgentAccountController.cpp src/agent/AgentAccountController.h
    )
    remote_configure_agent_test(remote_agent_account_controller_tests)
    if(UNIX AND NOT APPLE AND NOT ANDROID AND TARGET Qt6::DBus AND
       TARGET PkgConfig::REMOTE_PIPEWIRE)
        target_compile_definitions(remote_agent_account_controller_tests PRIVATE
            REMOTE_HAS_WAYLAND_PORTAL=1)
    endif()
    add_test(NAME remote_agent_account_controller_tests COMMAND remote_agent_account_controller_tests)

    qt_add_executable(remote_agent_session_controller_tests
        tests/tst_agentsessioncontroller.cpp
        ${REMOTE_AGENT_FOUNDATION_TEST_SOURCES}
    )
    remote_configure_agent_test(remote_agent_session_controller_tests)
    add_test(NAME remote_agent_session_controller_tests COMMAND remote_agent_session_controller_tests)

    qt_add_executable(remote_agent_input_protocol_tests
        tests/tst_agentinputprotocol.cpp
        src/agent/AgentInputProtocol.cpp src/agent/AgentInputProtocol.h
    )
    remote_configure_agent_test(remote_agent_input_protocol_tests)
    add_test(NAME remote_agent_input_protocol_tests COMMAND remote_agent_input_protocol_tests)

    qt_add_executable(remote_agent_wayland_text_input_tests
        tests/tst_agentwaylandtextinput.cpp
        src/agent/AgentWaylandTextInput.cpp src/agent/AgentWaylandTextInput.h
    )
    target_include_directories(remote_agent_wayland_text_input_tests PRIVATE src)
    target_link_libraries(remote_agent_wayland_text_input_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_agent_wayland_text_input_tests
        COMMAND remote_agent_wayland_text_input_tests)

    if(UNIX AND NOT APPLE AND NOT ANDROID)
        qt_add_executable(remote_agent_linux_input_codes_tests
            tests/tst_agentlinuxinputcodes.cpp
            src/agent/AgentLinuxInputCodes.cpp src/agent/AgentLinuxInputCodes.h
        )
        target_include_directories(remote_agent_linux_input_codes_tests PRIVATE src)
        target_link_libraries(remote_agent_linux_input_codes_tests PRIVATE Qt6::Core Qt6::Test)
        add_test(NAME remote_agent_linux_input_codes_tests
            COMMAND remote_agent_linux_input_codes_tests)
    endif()

    qt_add_executable(remote_agent_gamepad_protocol_tests
        tests/tst_agentgamepadprotocol.cpp
        src/agent/AgentGamepadProtocol.cpp src/agent/AgentGamepadProtocol.h
    )
    remote_configure_agent_test(remote_agent_gamepad_protocol_tests)
    add_test(NAME remote_agent_gamepad_protocol_tests COMMAND remote_agent_gamepad_protocol_tests)

    qt_add_executable(remote_agent_clipboard_protocol_tests
        tests/tst_agentclipboardprotocol.cpp
        src/agent/AgentClipboardProtocol.cpp src/agent/AgentClipboardProtocol.h
        src/core/ClipboardMimeCodec.cpp src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/ClipboardTextCodec.cpp src/core/ClipboardTextCodec.h
    )
    target_include_directories(remote_agent_clipboard_protocol_tests PRIVATE src)
    target_link_libraries(remote_agent_clipboard_protocol_tests PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test winpr)
    add_test(NAME remote_agent_clipboard_protocol_tests
        COMMAND remote_agent_clipboard_protocol_tests)

    qt_add_executable(remote_agent_audio_protocol_tests
        tests/tst_agentaudioprotocol.cpp
        src/agent/AgentAudioProtocol.cpp src/agent/AgentAudioProtocol.h
        src/agent/AgentAudioJitterBuffer.cpp src/agent/AgentAudioJitterBuffer.h
    )
    remote_configure_agent_test(remote_agent_audio_protocol_tests)
    add_test(NAME remote_agent_audio_protocol_tests
        COMMAND remote_agent_audio_protocol_tests)

    qt_add_executable(remote_agent_audio_codec_tests
        tests/tst_agentaudiocodec.cpp
        src/agent/AgentAudioCodec.cpp src/agent/AgentAudioCodec.h
        src/agent/AgentAudioProtocol.cpp src/agent/AgentAudioProtocol.h
    )
    remote_configure_agent_test(remote_agent_audio_codec_tests)
    add_test(NAME remote_agent_audio_codec_tests
        COMMAND remote_agent_audio_codec_tests)

    qt_add_executable(remote_agent_audio_device_tests
        tests/tst_agentaudiodevice.cpp
        src/agent/AgentAudioDevice.cpp src/agent/AgentAudioDevice.h
    )
    remote_configure_agent_test(remote_agent_audio_device_tests)
    add_test(NAME remote_agent_audio_device_tests
        COMMAND remote_agent_audio_device_tests)

    qt_add_executable(remote_agent_file_transfer_protocol_tests
        tests/tst_agentfiletransferprotocol.cpp
        src/agent/AgentFileTransferProtocol.cpp src/agent/AgentFileTransferProtocol.h
    )
    remote_configure_agent_test(remote_agent_file_transfer_protocol_tests)
    add_test(NAME remote_agent_file_transfer_protocol_tests
        COMMAND remote_agent_file_transfer_protocol_tests)

    qt_add_executable(remote_agent_file_transfer_controller_tests
        tests/tst_agentfiletransfercontroller.cpp
        ${REMOTE_AGENT_FOUNDATION_TEST_SOURCES}
        src/agent/AgentFileTransferController.cpp src/agent/AgentFileTransferController.h
        src/agent/AgentFileTransferProtocol.cpp src/agent/AgentFileTransferProtocol.h
    )
    remote_configure_agent_test(remote_agent_file_transfer_controller_tests)
    add_test(NAME remote_agent_file_transfer_controller_tests
        COMMAND remote_agent_file_transfer_controller_tests)

    qt_add_executable(remote_agent_clipboard_channel_tests
        tests/tst_agentclipboardchannel.cpp
        src/agent/AgentClipboardChannel.cpp src/agent/AgentClipboardChannel.h
        src/agent/AgentClipboardProtocol.cpp src/agent/AgentClipboardProtocol.h
        src/agent/AgentTransport.cpp src/agent/AgentTransport.h
        src/core/ClipboardMimeCodec.cpp src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/ClipboardTextCodec.cpp src/core/ClipboardTextCodec.h
    )
    remote_configure_agent_test(remote_agent_clipboard_channel_tests)
    target_link_libraries(remote_agent_clipboard_channel_tests PRIVATE winpr)
    add_test(NAME remote_agent_clipboard_channel_tests
        COMMAND remote_agent_clipboard_channel_tests)
    set_tests_properties(remote_agent_clipboard_channel_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    qt_add_executable(remote_agent_gamepad_backend_tests
        tests/tst_agentgamepadbackend.cpp
        src/agent/AgentGamepadBackend.cpp src/agent/AgentGamepadBackend.h
    )
    remote_configure_agent_test(remote_agent_gamepad_backend_tests)
    add_test(NAME remote_agent_gamepad_backend_tests COMMAND remote_agent_gamepad_backend_tests)

    qt_add_executable(remote_agent_input_injector_tests
        tests/tst_agentinputinjector.cpp
        src/agent/AgentInputProtocol.cpp src/agent/AgentInputProtocol.h
        src/agent/AgentInputInjector.cpp src/agent/AgentInputInjector.h
    )
    remote_configure_agent_test(remote_agent_input_injector_tests)
    add_test(NAME remote_agent_input_injector_tests COMMAND remote_agent_input_injector_tests)

    qt_add_executable(remote_agent_input_channel_tests
        tests/tst_agentinputchannel.cpp
        src/agent/AgentTransport.cpp src/agent/AgentTransport.h
        src/agent/AgentInputProtocol.cpp src/agent/AgentInputProtocol.h
        src/agent/AgentInputInjector.cpp src/agent/AgentInputInjector.h
        src/agent/AgentInputChannel.cpp src/agent/AgentInputChannel.h
    )
    remote_configure_agent_test(remote_agent_input_channel_tests)
    add_test(NAME remote_agent_input_channel_tests COMMAND remote_agent_input_channel_tests)

    qt_add_executable(remote_agent_qt_input_mapper_tests
        tests/tst_agentqtinputmapper.cpp
        src/agent/AgentInputProtocol.cpp src/agent/AgentInputProtocol.h
        src/agent/AgentQtInputMapper.cpp src/agent/AgentQtInputMapper.h
    )
    remote_configure_agent_test(remote_agent_qt_input_mapper_tests)
    add_test(NAME remote_agent_qt_input_mapper_tests COMMAND remote_agent_qt_input_mapper_tests)

    qt_add_executable(remote_windows_virtual_display_protocol_tests
        tests/tst_windowsvirtualdisplayprotocol.cpp
        src/platform/WindowsVirtualDisplayProtocol.h)
    target_include_directories(remote_windows_virtual_display_protocol_tests PRIVATE src)
    target_link_libraries(remote_windows_virtual_display_protocol_tests PRIVATE
        Qt6::Core Qt6::Test)
    add_test(NAME remote_windows_virtual_display_protocol_tests
        COMMAND remote_windows_virtual_display_protocol_tests)

    qt_add_executable(remote_rdp_clipboard_paste_gate_tests
        tests/tst_rdpclipboardpastegate.cpp
        src/rdp/RdpClipboardPasteGate.h)
    target_include_directories(remote_rdp_clipboard_paste_gate_tests PRIVATE src)
    target_link_libraries(remote_rdp_clipboard_paste_gate_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_rdp_clipboard_paste_gate_tests
        COMMAND remote_rdp_clipboard_paste_gate_tests)

    qt_add_executable(remote_agent_media_codec_tests
        tests/tst_agentmediacodec.cpp
        src/agent/AgentVideoProtocol.cpp src/agent/AgentVideoProtocol.h
        src/agent/AgentMediaCodec.cpp src/agent/AgentMediaCodec.h
    )
    remote_configure_agent_test(remote_agent_media_codec_tests)
    add_test(NAME remote_agent_media_codec_tests COMMAND remote_agent_media_codec_tests)

    qt_add_executable(remote_agent_remote_runtime_tests
        tests/tst_agentremoteruntime.cpp
        ${REMOTE_AGENT_RUNTIME_TEST_SOURCES}
        src/core/ClipboardTextCodec.cpp src/core/ClipboardTextCodec.h
        src/core/ClipboardMimeCodec.cpp src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
    )
    remote_configure_agent_test(remote_agent_remote_runtime_tests)
    target_link_libraries(remote_agent_remote_runtime_tests PRIVATE winpr)
    add_test(NAME remote_agent_remote_runtime_tests COMMAND remote_agent_remote_runtime_tests)
    set_tests_properties(remote_agent_remote_runtime_tests PROPERTIES
        TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(remote_tests
        tests/tst_connectionrequest.cpp
        src/core/ConnectionRequest.cpp
        src/core/ConnectionRequest.h
    )
    target_include_directories(remote_tests PRIVATE src)
    target_link_libraries(remote_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_tests COMMAND remote_tests)

    qt_add_executable(remote_display_sizing_tests
        tests/tst_remotedisplaysizing.cpp
        src/core/RemoteDisplaySizing.cpp
        src/core/RemoteDisplaySizing.h
    )
    target_include_directories(remote_display_sizing_tests PRIVATE src)
    target_link_libraries(remote_display_sizing_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_display_sizing_tests COMMAND remote_display_sizing_tests)

    qt_add_executable(remote_profile_tests
        tests/tst_connectionprofilemodel.cpp
        src/core/ConnectionProfileModel.cpp
        src/core/ConnectionProfileModel.h
    )
    target_include_directories(remote_profile_tests PRIVATE src)
    target_link_libraries(remote_profile_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_profile_tests COMMAND remote_profile_tests)

    qt_add_executable(remote_frame_geometry_tests
        tests/tst_remoteframegeometry.cpp
        src/render/RemoteFrameGeometry.cpp
        src/render/RemoteFrameGeometry.h
    )
    target_include_directories(remote_frame_geometry_tests PRIVATE src)
    target_link_libraries(remote_frame_geometry_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_frame_geometry_tests COMMAND remote_frame_geometry_tests)

    qt_add_executable(remote_mobile_pointer_tests
        tests/tst_mobilepointergesture.cpp
        src/render/MobilePointerGesture.cpp
        src/render/MobilePointerGesture.h
    )
    target_include_directories(remote_mobile_pointer_tests PRIVATE src)
    target_link_libraries(remote_mobile_pointer_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_mobile_pointer_tests COMMAND remote_mobile_pointer_tests)

    qt_add_executable(remote_mobile_ui_contract_tests
        tests/tst_mobileuicontract.cpp
    )
    target_compile_definitions(remote_mobile_ui_contract_tests PRIVATE
        REMOTE_ANDROID_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/AndroidMain.qml"
        REMOTE_MOBILE_DISPLAY_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/components/MobileDisplayPopup.qml"
        REMOTE_FILE_TRANSFER_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/components/AgentFileTransferPanel.qml")
    target_link_libraries(remote_mobile_ui_contract_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_mobile_ui_contract_tests COMMAND remote_mobile_ui_contract_tests)

    qt_add_executable(remote_wheel_input_tests
        tests/tst_rdpwheelinput.cpp
        src/render/RdpWheelInput.cpp
        src/render/RdpWheelInput.h
    )
    target_include_directories(remote_wheel_input_tests PRIVATE src)
    target_link_libraries(remote_wheel_input_tests PRIVATE Qt6::Core Qt6::Test freerdp)
    add_test(NAME remote_wheel_input_tests COMMAND remote_wheel_input_tests)

    qt_add_executable(remote_display_layout_gate_tests
        tests/tst_displaylayoutrequestgate.cpp
        src/rdp/DisplayLayoutRequestGate.cpp
        src/rdp/DisplayLayoutRequestGate.h
    )
    target_include_directories(remote_display_layout_gate_tests PRIVATE src)
    target_link_libraries(remote_display_layout_gate_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_display_layout_gate_tests COMMAND remote_display_layout_gate_tests)

    qt_add_executable(remote_input_focus_tests
        tests/tst_rdpinputfocus.cpp
        src/rdp/RdpInputFocus.cpp
        src/rdp/RdpInputFocus.h
    )
    target_include_directories(remote_input_focus_tests PRIVATE src)
    target_link_libraries(remote_input_focus_tests PRIVATE Qt6::Core Qt6::Test freerdp)
    add_test(NAME remote_input_focus_tests COMMAND remote_input_focus_tests)

    qt_add_executable(remote_application_icon_tests
        tests/tst_applicationicon.cpp
        src/ui/ApplicationIcon.cpp
        src/ui/ApplicationIcon.h
    )
    target_include_directories(remote_application_icon_tests PRIVATE src)
    target_link_libraries(remote_application_icon_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
    add_test(NAME remote_application_icon_tests COMMAND remote_application_icon_tests)
    set_tests_properties(remote_application_icon_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    qt_add_executable(remote_frame_item_tests
        tests/tst_remoteframeitem.cpp
        src/platform/WindowPresentationPolicy.cpp
        src/platform/WindowPresentationPolicy.h
        src/platform/WindowPresentationGuard.cpp
        src/platform/WindowPresentationGuard.h
        src/platform/WaylandVulkanDevice.cpp
        src/platform/WaylandVulkanDevice.h
        src/core/ConnectionRequest.cpp
        src/core/ConnectionRequest.h
        src/core/ConnectionProfileModel.cpp
        src/core/ConnectionProfileModel.h
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
        src/core/ClipboardMimeCodec.cpp
        src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/SessionController.cpp
        src/core/SessionController.h
        src/core/FramePacer.cpp
        src/core/FramePacer.h
        src/core/NetworkQualityMonitor.cpp
        src/core/NetworkQualityMonitor.h
        src/core/RemoteDisplaySizing.cpp
        src/core/RemoteDisplaySizing.h
        src/rdp/FreeRdpBackend.cpp
        src/rdp/FreeRdpBackend.h
        src/rdp/RdpFileClipboard.cpp
        src/rdp/RdpFileClipboard.h
        src/rdp/DisplayLayoutRequestGate.cpp
        src/rdp/DisplayLayoutRequestGate.h
        src/rdp/FreeRdpClientBootstrap.cpp
        src/rdp/FreeRdpClientBootstrap.h
        src/rdp/RdpInputFocus.cpp
        src/rdp/RdpInputFocus.h
        src/rdp/ReconnectPolicy.h
        src/rdp/FrameBoundaryTracker.cpp
        src/rdp/FrameBoundaryTracker.h
        src/rdp/FallbackFrameCoalescer.cpp
        src/rdp/FallbackFrameCoalescer.h
        src/render/RemoteFrameGeometry.cpp
        src/render/RemoteFrameGeometry.h
        src/render/MobilePointerGesture.cpp
        src/render/MobilePointerGesture.h
        src/render/RdpWheelInput.cpp
        src/render/RdpWheelInput.h
        src/render/RemoteFrameItem.cpp
        src/render/RemoteFrameItem.h
        src/security/CredentialStore.cpp
        src/security/CredentialStore.h
        src/security/CertificateTrustStore.cpp
        src/security/CertificateTrustStore.h
        ${REMOTE_AGENT_RUNTIME_TEST_SOURCES}
    )
    target_include_directories(remote_frame_item_tests PRIVATE src)
    target_compile_definitions(remote_frame_item_tests PRIVATE
        REMOTE_MAIN_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/Main.qml"
        REMOTE_WINDOW_CHROME_PATH="${CMAKE_CURRENT_SOURCE_DIR}/qml/components/WindowChrome.qml")
    target_link_libraries(remote_frame_item_tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::Test
        Qt6Keychain::Qt6Keychain
        freerdp
        freerdp-client
        winpr
        remote_agent_crypto
    )
    remote_configure_windows_capture_test(remote_frame_item_tests)
    if(TARGET LibDataChannel::LibDataChannel)
        target_compile_definitions(remote_frame_item_tests PRIVATE REMOTE_HAS_LIBDATACHANNEL=1)
        target_link_libraries(remote_frame_item_tests PRIVATE LibDataChannel::LibDataChannel)
    endif()
    if(REMOTE_HAS_XTEST_INPUT)
        target_compile_definitions(remote_frame_item_tests PRIVATE REMOTE_HAS_XTEST_INPUT=1)
        target_include_directories(remote_frame_item_tests PRIVATE "${REMOTE_XTEST_INCLUDE_DIR}")
        target_link_libraries(remote_frame_item_tests PRIVATE X11::X11 "${REMOTE_XTEST_LIBRARY}")
    endif()
    if(REMOTE_FFMPEG_HWCODEC_TARGETS)
        target_compile_definitions(remote_frame_item_tests PRIVATE REMOTE_HAS_FFMPEG_HWCODEC=1)
        target_link_libraries(remote_frame_item_tests PRIVATE ${REMOTE_FFMPEG_HWCODEC_TARGETS})
    endif()
    add_test(NAME remote_frame_item_tests COMMAND remote_frame_item_tests)
    remote_enable_wayland_vulkan_affinity(remote_frame_item_tests)
    if(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
        target_compile_definitions(remote_frame_item_tests PRIVATE REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY=1)
        target_link_libraries(remote_frame_item_tests PRIVATE Qt6::GuiPrivate)
    endif()
    remote_add_presentation_test(remote_frame_fullscreen_render_tests
        remote_frame_item_tests fullScreenRetainsRenderedFrame fullScreenExposureRecoveryIsBounded)
    remote_add_presentation_test(remote_window_chrome_tests
        remote_frame_item_tests clientChromeHasNoNativeInputMargins pointerDeliveryMatchesRenderedContent)
    set_tests_properties(remote_fullscreen_tests remote_frame_fullscreen_render_tests remote_window_chrome_tests
        PROPERTIES RESOURCE_LOCK remote_native_presentation TIMEOUT 75)
    set_tests_properties(remote_frame_item_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    qt_add_executable(remote_frame_pacer_tests
        tests/tst_framepacer.cpp
        src/core/FramePacer.cpp
        src/core/FramePacer.h
    )
    target_include_directories(remote_frame_pacer_tests PRIVATE src)
    target_link_libraries(remote_frame_pacer_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_frame_pacer_tests COMMAND remote_frame_pacer_tests)

    qt_add_executable(remote_clipboard_text_tests
        tests/tst_clipboardtextcodec.cpp
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
    )
    target_include_directories(remote_clipboard_text_tests PRIVATE src)
    target_link_libraries(remote_clipboard_text_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_clipboard_text_tests COMMAND remote_clipboard_text_tests)

    qt_add_executable(remote_clipboard_mime_tests
        tests/tst_clipboardmimecodec.cpp
        src/core/ClipboardMimeCodec.cpp
        src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
    )
    target_include_directories(remote_clipboard_mime_tests PRIVATE src)
    target_link_libraries(remote_clipboard_mime_tests PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test winpr)
    add_test(NAME remote_clipboard_mime_tests COMMAND remote_clipboard_mime_tests)

    qt_add_executable(remote_rdp_file_clipboard_tests
        tests/tst_rdpfileclipboard.cpp
        src/rdp/RdpClipboardFeaturePolicy.h
        src/rdp/RdpFileClipboard.cpp
        src/rdp/RdpFileClipboard.h
        src/core/ClipboardMimeCodec.cpp
        src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
    )
    target_include_directories(remote_rdp_file_clipboard_tests PRIVATE src)
    target_link_libraries(remote_rdp_file_clipboard_tests PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test freerdp winpr)
    add_test(NAME remote_rdp_file_clipboard_tests
        COMMAND remote_rdp_file_clipboard_tests)

    qt_add_executable(remote_network_quality_tests
        tests/tst_networkqualitymonitor.cpp
        src/core/NetworkQualityMonitor.cpp
        src/core/NetworkQualityMonitor.h
    )
    target_include_directories(remote_network_quality_tests PRIVATE src)
    target_link_libraries(remote_network_quality_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_network_quality_tests COMMAND remote_network_quality_tests)

    qt_add_executable(remote_frame_boundary_tests
        tests/tst_frameboundarytracker.cpp
        src/rdp/FrameBoundaryTracker.cpp
        src/rdp/FrameBoundaryTracker.h
    )
    target_include_directories(remote_frame_boundary_tests PRIVATE src)
    target_link_libraries(remote_frame_boundary_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_frame_boundary_tests COMMAND remote_frame_boundary_tests)

    qt_add_executable(remote_fallback_frame_tests
        tests/tst_fallbackframecoalescer.cpp
        src/rdp/FallbackFrameCoalescer.cpp
        src/rdp/FallbackFrameCoalescer.h
    )
    target_include_directories(remote_fallback_frame_tests PRIVATE src)
    target_link_libraries(remote_fallback_frame_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_fallback_frame_tests COMMAND remote_fallback_frame_tests)

    qt_add_executable(remote_certificate_trust_tests
        tests/tst_certificatetruststore.cpp
        src/security/CertificateTrustStore.cpp
        src/security/CertificateTrustStore.h
    )
    target_include_directories(remote_certificate_trust_tests PRIVATE src)
    target_link_libraries(remote_certificate_trust_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_certificate_trust_tests COMMAND remote_certificate_trust_tests)

    qt_add_executable(remote_freerdp_bootstrap_tests
        tests/tst_freerdpclientbootstrap.cpp
        src/rdp/FreeRdpClientBootstrap.cpp
        src/rdp/FreeRdpClientBootstrap.h
    )
    target_include_directories(remote_freerdp_bootstrap_tests PRIVATE src)
    target_link_libraries(remote_freerdp_bootstrap_tests PRIVATE
        Qt6::Core
        Qt6::Test
        freerdp
        freerdp-client
    )
    add_test(NAME remote_freerdp_bootstrap_tests COMMAND remote_freerdp_bootstrap_tests)

    qt_add_executable(remote_reconnect_policy_tests
        tests/tst_reconnectpolicy.cpp
        src/rdp/ReconnectPolicy.h
    )
    target_include_directories(remote_reconnect_policy_tests PRIVATE src)
    target_link_libraries(remote_reconnect_policy_tests PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME remote_reconnect_policy_tests COMMAND remote_reconnect_policy_tests)

    qt_add_executable(remote_session_controller_tests
        tests/tst_sessioncontroller.cpp
        src/core/ConnectionRequest.cpp
        src/core/ConnectionRequest.h
        src/core/ConnectionProfileModel.cpp
        src/core/ConnectionProfileModel.h
        src/core/ClipboardTextCodec.cpp
        src/core/ClipboardTextCodec.h
        src/core/ClipboardMimeCodec.cpp
        src/core/ClipboardMimeCodec.h
        src/core/ClipboardPayload.h
        src/core/FramePacer.cpp
        src/core/FramePacer.h
        src/core/NetworkQualityMonitor.cpp
        src/core/NetworkQualityMonitor.h
        src/core/RemoteDisplaySizing.cpp
        src/core/RemoteDisplaySizing.h
        src/core/SessionController.cpp
        src/core/SessionController.h
        src/rdp/FreeRdpBackend.cpp
        src/rdp/FreeRdpBackend.h
        src/rdp/RdpFileClipboard.cpp
        src/rdp/RdpFileClipboard.h
        src/rdp/DisplayLayoutRequestGate.cpp
        src/rdp/DisplayLayoutRequestGate.h
        src/rdp/FreeRdpClientBootstrap.cpp
        src/rdp/FreeRdpClientBootstrap.h
        src/rdp/RdpInputFocus.cpp
        src/rdp/RdpInputFocus.h
        src/rdp/FrameBoundaryTracker.cpp
        src/rdp/FrameBoundaryTracker.h
        src/rdp/FallbackFrameCoalescer.cpp
        src/rdp/FallbackFrameCoalescer.h
        src/rdp/ReconnectPolicy.h
        src/security/CredentialStore.cpp
        src/security/CredentialStore.h
        src/security/CertificateTrustStore.cpp
        src/security/CertificateTrustStore.h
    )
    target_include_directories(remote_session_controller_tests PRIVATE src)
    target_link_libraries(remote_session_controller_tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Test
        Qt6Keychain::Qt6Keychain
        freerdp
        freerdp-client
        winpr
    )
    add_test(NAME remote_session_controller_tests COMMAND remote_session_controller_tests)
    add_test(NAME remote_update_pruner_tests
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_update_pruner.sh")
endif()
