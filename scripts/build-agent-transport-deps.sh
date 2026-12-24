#!/usr/bin/env bash
set -euo pipefail

# Build the Agent media transport into a disposable prefix first. The only
# network operation permitted for this dependency set is performed outside this
# script when cisco-libsrtp-v2.8.0.tar.gz is initially populated. Every vcpkg
# invocation below is deliberately offline and preserves downloads/build trees.
REMOTE_PROJECT_ROOT="${REMOTE_PROJECT_ROOT:-$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}"
REMOTE_VCPKG_ROOT="${VCPKG_ROOT:-${REMOTE_PROJECT_ROOT}/.deps/vcpkg}"
REMOTE_PLATFORM="${REMOTE_AGENT_PLATFORM:-linux}"

case "${REMOTE_PLATFORM}" in
    linux)
        REMOTE_AGENT_TRIPLET="${REMOTE_AGENT_TRIPLET:-x64-linux}"
        REMOTE_AGENT_PREFIX="${REMOTE_AGENT_TRANSPORT_ROOT:-${REMOTE_PROJECT_ROOT}/.deps/agent-transport-x64}"
        ;;
    windows)
        # This repository's Windows build is MinGW cross-compiled on Linux.
        # Native Windows callers can override this with x64-windows.
        REMOTE_AGENT_TRIPLET="${REMOTE_AGENT_TRIPLET:-x64-mingw-dynamic-release}"
        REMOTE_AGENT_PREFIX="${REMOTE_AGENT_TRANSPORT_ROOT:-${REMOTE_PROJECT_ROOT}/.deps/agent-transport-windows}"
        ;;
    android)
        REMOTE_AGENT_TRIPLET="${REMOTE_AGENT_TRIPLET:-arm64-android}"
        REMOTE_AGENT_PREFIX="${REMOTE_AGENT_TRANSPORT_ROOT:-${REMOTE_PROJECT_ROOT}/.deps/agent-transport-android}"
        ;;
    *)
        printf 'unsupported REMOTE_AGENT_PLATFORM=%s (expected linux, windows, or android)\n' "${REMOTE_PLATFORM}" >&2
        exit 2
        ;;
esac

REMOTE_LIBDATACHANNEL_ARCHIVE="${REMOTE_VCPKG_ROOT}/downloads/paullouisageneau-libdatachannel-v0.24.5.tar.gz"
REMOTE_LIBDATACHANNEL_SHA512="694561ba5b3e08ed35e7e167330d97455ee2ef8d298c9c41e12de4d07032bbe1bb2ebec1e35126187c57ef9492e7d1c82ffd0fa3511eabcdfb77efabfd4b7d9a"
REMOTE_LIBSRTP_ARCHIVE="${REMOTE_VCPKG_ROOT}/downloads/cisco-libsrtp-v2.8.0.tar.gz"
REMOTE_LIBSRTP_SHA512="6768f7976e5cc14a3bf2e9fc32042cab0b964f616fe5654516643a649a5d5f2b9ecb9e996467dd6d337777a9051b83a6e95f3cdc27e945062ce6da1cf8a2d462"

verify_archive() {
    local archive="$1"
    local expected="$2"
    local actual
    if [[ ! -s "${archive}" ]]; then
        printf 'offline media build blocked: required archive is absent: %s\n' "${archive}" >&2
        return 1
    fi
    actual="$(sha512sum "${archive}" | awk '{print $1}')"
    if [[ "${actual}" != "${expected}" ]]; then
        printf 'offline media build blocked: SHA512 mismatch for %s\n' "${archive}" >&2
        printf 'expected %s\nactual   %s\n' "${expected}" "${actual}" >&2
        return 1
    fi
}

verify_prefix() {
    local prefix="$1"
    local triplet="$2"
    local triplet_root="${prefix}/${triplet}"
    local target_file="${triplet_root}/share/libdatachannel/LibDataChannelTargets.cmake"
    # The default keeps a promoted candidate self-describing.  An explicit
    # alternate probe root is useful for validating an existing immutable
    # candidate without writing into it.
    local probe_root="${REMOTE_MEDIA_LINK_PROBE_ROOT:-${prefix}/media-link-probe}"

    if [[ ! -f "${target_file}" ]] || \
       ! grep -Rqs 'RTC_ENABLE_MEDIA=1' "${triplet_root}/share/libdatachannel"; then
        printf 'media verification failed: libdatachannel does not export RTC_ENABLE_MEDIA=1 under %s\n' \
            "${triplet_root}" >&2
        return 1
    fi
    # vcpkg's MinGW dynamic triplets expose SRTP as an import library.  It is
    # just as linkable as the static archive used by Linux/Android, but it has
    # the conventional .dll.a suffix.  Do not accept that suffix for the
    # non-Windows triplets: their media build must still ship a static archive.
    local srtp_library="${triplet_root}/lib/libsrtp2.a"
    if [[ "${REMOTE_PLATFORM}" == windows ]] && [[ ! -e "${srtp_library}" ]]; then
        if [[ -e "${triplet_root}/lib/libsrtp2.dll.a" ]]; then
            srtp_library="${triplet_root}/lib/libsrtp2.dll.a"
        elif [[ -e "${triplet_root}/lib/srtp2.lib" ]]; then
            srtp_library="${triplet_root}/lib/srtp2.lib"
        else
            srtp_library=""
        fi
    fi
    if [[ -z "${srtp_library}" || ! -e "${srtp_library}" ]]; then
        printf 'media verification failed: libSRTP archive is absent under %s/lib\n' "${triplet_root}" >&2
        return 1
    fi
    if ! "${REMOTE_VCPKG_ROOT}/vcpkg" list --x-install-root="${prefix}" \
        | grep -Eq '^libsrtp(\[.*\])?:'; then
        printf 'media verification failed: vcpkg status has no libsrtp in %s\n' "${prefix}" >&2
        return 1
    fi

    # Native link validation catches a misleading exported definition with a
    # datachannel library that was built without its media/SRTP objects.
    if [[ "${REMOTE_PLATFORM}" == linux ]]; then
        mkdir -p "${probe_root}"
        cat > "${probe_root}/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.21)
project(remote_agent_media_link_probe LANGUAGES CXX)
find_package(LibDataChannel CONFIG REQUIRED)
add_executable(remote_agent_media_link_probe main.cpp)
target_link_libraries(remote_agent_media_link_probe PRIVATE LibDataChannel::LibDataChannel)
EOF
        cat > "${probe_root}/main.cpp" <<'EOF'
#include <memory>
#include <rtc/rtc.hpp>
int main() {
    auto config = std::make_shared<rtc::RtpPacketizationConfig>(1, "remote", 102, 90000);
    auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, config);
    packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
    packetizer->addToChain(std::make_shared<rtc::PliHandler>([] {}));
    auto receiver = std::make_shared<rtc::RtcpReceivingSession>();
    receiver->addToChain(std::make_shared<rtc::H264RtpDepacketizer>());
    return 0;
}
EOF
        cmake -S "${probe_root}" -B "${probe_root}/build" \
            -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="${triplet_root}"
        cmake --build "${probe_root}/build" --parallel
    elif [[ "${REMOTE_PLATFORM}" == windows ]]; then
        local mingw_cxx="${REMOTE_MINGW_CXX:-x86_64-w64-mingw32-g++}"
        local mingw_objdump="${REMOTE_MINGW_OBJDUMP:-x86_64-w64-mingw32-objdump}"
        local probe_source="${probe_root}/main.cpp"
        local probe_executable="${probe_root}/remote_agent_media_link_probe.exe"
        local probe_imports="${probe_root}/remote_agent_media_link_probe.imports.txt"

        if ! command -v "${mingw_cxx}" >/dev/null 2>&1 || \
           ! command -v "${mingw_objdump}" >/dev/null 2>&1; then
            printf 'media verification failed: MinGW compiler or objdump is unavailable\n' >&2
            return 1
        fi
        if [[ ! -f "${triplet_root}/include/rtc/rtc.hpp" || \
              ! -f "${triplet_root}/include/srtp2/srtp.h" || \
              ! -f "${triplet_root}/lib/libdatachannel.dll.a" ]]; then
            printf 'media verification failed: Windows media headers or libdatachannel import library are absent under %s\n' \
                "${triplet_root}" >&2
            return 1
        fi

        mkdir -p "${probe_root}"
        cat > "${probe_source}" <<'EOF'
#include <memory>
#include <rtc/rtc.hpp>
extern "C" {
#include <srtp2/srtp.h>
}
int main() {
    auto config = std::make_shared<rtc::RtpPacketizationConfig>(1, "remote", 102, 90000);
    auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, config);
    packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
    packetizer->addToChain(std::make_shared<rtc::PliHandler>([] {}));
    auto receiver = std::make_shared<rtc::RtcpReceivingSession>();
    receiver->addToChain(std::make_shared<rtc::H264RtpDepacketizer>());
    return srtp_init() == srtp_err_status_ok ? srtp_shutdown() : 1;
}
EOF
        "${mingw_cxx}" -std=c++20 -O2 \
            -I"${triplet_root}/include" "${probe_source}" \
            -L"${triplet_root}/lib" -ldatachannel -lsrtp2 -lws2_32 \
            -o "${probe_executable}"
        "${mingw_objdump}" -p "${probe_executable}" > "${probe_imports}"
        if ! grep -Eqi 'DLL Name: libdatachannel\.dll' "${probe_imports}" || \
           ! grep -Eqi 'DLL Name: libsrtp2\.dll' "${probe_imports}"; then
            printf 'media verification failed: Windows media probe lacks a libdatachannel or libsrtp2 PE import\n' >&2
            return 1
        fi
    fi
}

main() {
    if [[ ! -x "${REMOTE_VCPKG_ROOT}/vcpkg" ]]; then
        printf 'vcpkg was not found at %s\n' "${REMOTE_VCPKG_ROOT}" >&2
        exit 1
    fi
    verify_archive "${REMOTE_LIBDATACHANNEL_ARCHIVE}" "${REMOTE_LIBDATACHANNEL_SHA512}"
    verify_archive "${REMOTE_LIBSRTP_ARCHIVE}" "${REMOTE_LIBSRTP_SHA512}"

    # This directory remains available for diagnosis if install or verification
    # fails. It is promoted only after all assertions above have passed.
    REMOTE_CANDIDATE_PREFIX="$(mktemp -d "${REMOTE_PROJECT_ROOT}/.deps/recovery-agent-${REMOTE_PLATFORM}.XXXXXX")"
    printf 'building offline Agent media candidate: %s\n' "${REMOTE_CANDIDATE_PREFIX}"

    "${REMOTE_VCPKG_ROOT}/vcpkg" install "libdatachannel[srtp]:${REMOTE_AGENT_TRIPLET}" \
        --classic --no-downloads --recurse --x-install-root="${REMOTE_CANDIDATE_PREFIX}"
    verify_prefix "${REMOTE_CANDIDATE_PREFIX}" "${REMOTE_AGENT_TRIPLET}"

    # rename(2) promotion: a failed candidate never mutates the dedicated prefix.
    # Keep the previous prefix under recovery-agent-* for rollback/forensics.
    if [[ -e "${REMOTE_AGENT_PREFIX}" || -L "${REMOTE_AGENT_PREFIX}" ]]; then
        REMOTE_PREVIOUS_PREFIX="$(mktemp -d "${REMOTE_PROJECT_ROOT}/.deps/recovery-agent-${REMOTE_PLATFORM}-previous.XXXXXX")"
        rmdir "${REMOTE_PREVIOUS_PREFIX}"
        mv -- "${REMOTE_AGENT_PREFIX}" "${REMOTE_PREVIOUS_PREFIX}"
    fi
    if ! mv -- "${REMOTE_CANDIDATE_PREFIX}" "${REMOTE_AGENT_PREFIX}"; then
        if [[ -n "${REMOTE_PREVIOUS_PREFIX:-}" ]]; then
            mv -- "${REMOTE_PREVIOUS_PREFIX}" "${REMOTE_AGENT_PREFIX}"
        fi
        exit 1
    fi

    printf 'Agent transport media=1/SRTP dependency verified and promoted: %s/%s\n' \
        "${REMOTE_AGENT_PREFIX}" "${REMOTE_AGENT_TRIPLET}"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    main "$@"
fi
