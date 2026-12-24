#!/usr/bin/env bash
set -euo pipefail

REMOTE_SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REMOTE_PROJECT_ROOT="$(cd -- "${REMOTE_SCRIPT_DIR}/.." && pwd)"
REMOTE_DEPS_ROOT="${REMOTE_DEPS_ROOT:-${REMOTE_PROJECT_ROOT}/.deps}"
REMOTE_FREERDP_VERSION="${REMOTE_FREERDP_VERSION:-3.30.0}"
REMOTE_FREERDP_SOURCE="${REMOTE_FREERDP_SOURCE:-${REMOTE_DEPS_ROOT}/src/freerdp-${REMOTE_FREERDP_VERSION}}"
REMOTE_FREERDP_BUILD="${REMOTE_FREERDP_BUILD:-${REMOTE_DEPS_ROOT}/build/freerdp-${REMOTE_FREERDP_VERSION}-h264}"
REMOTE_FREERDP_PREFIX="${REMOTE_FREERDP_PREFIX:-${REMOTE_DEPS_ROOT}/freerdp-${REMOTE_FREERDP_VERSION}-h264}"
REMOTE_FREERDP_ENABLE_VAAPI="${REMOTE_FREERDP_ENABLE_VAAPI:-OFF}"

for REMOTE_REQUIRED_TOOL in git cmake ninja pkg-config; do
    if ! command -v "${REMOTE_REQUIRED_TOOL}" >/dev/null 2>&1; then
        printf 'Missing required tool: %s\n' "${REMOTE_REQUIRED_TOOL}" >&2
        exit 1
    fi
done
for REMOTE_REQUIRED_MODULE in libavcodec libavutil libswscale libswresample; do
    if ! pkg-config --exists "${REMOTE_REQUIRED_MODULE}"; then
        printf 'Missing required pkg-config module: %s\n' "${REMOTE_REQUIRED_MODULE}" >&2
        exit 1
    fi
done
if [[ "${REMOTE_FREERDP_ENABLE_VAAPI}" == "ON" ]] && ! pkg-config --exists libva; then
    printf 'VAAPI requested but libva development files are missing\n' >&2
    exit 1
fi

mkdir -p "${REMOTE_DEPS_ROOT}/src" "${REMOTE_DEPS_ROOT}/build" "${REMOTE_FREERDP_PREFIX}"

if [[ ! -d "${REMOTE_FREERDP_SOURCE}/.git" ]]; then
    git clone --depth 1 --branch "${REMOTE_FREERDP_VERSION}" \
        https://github.com/FreeRDP/FreeRDP.git "${REMOTE_FREERDP_SOURCE}"
fi

cmake -S "${REMOTE_FREERDP_SOURCE}" -B "${REMOTE_FREERDP_BUILD}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${REMOTE_FREERDP_PREFIX}" \
    -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON \
    -DBUILD_SHARED_LIBS=ON \
    -DBUILD_TESTING=OFF \
    -DWITH_VERBOSE_WINPR_ASSERT=OFF \
    -DWITH_CLIENT=ON \
    -DWITH_SERVER=OFF \
    -DWITH_SHADOW=OFF \
    -DWITH_PROXY=OFF \
    -DWITH_PLATFORM_SERVER=OFF \
    -DWITH_SAMPLE=OFF \
    -DWITH_X11=OFF \
    -DWITH_WAYLAND=OFF \
    -DWITH_CLIENT_SDL=OFF \
    -DWITH_FFMPEG=ON \
    -DWITH_VIDEO_FFMPEG=ON \
    -DWITH_DSP_FFMPEG=ON \
    -DWITH_SWSCALE=ON \
    -DWITH_VAAPI="${REMOTE_FREERDP_ENABLE_VAAPI}" \
    -DWITH_VAAPI_H264_ENCODING=OFF \
    -DWITH_OPENH264=OFF \
    -DWITH_KRB5=OFF \
    -DWITH_ALSA=OFF \
    -DWITH_PULSE=OFF \
    -DWITH_OSS=OFF \
    -DCHANNEL_URBDRC=OFF \
    -DWITH_CUPS=OFF \
    -DWITH_PCSC=OFF \
    -DWITH_FUSE=OFF \
    -DWITH_MANPAGES=OFF

cmake --build "${REMOTE_FREERDP_BUILD}" --parallel
cmake --install "${REMOTE_FREERDP_BUILD}"

printf '%s\n' \
    "FreeRDP ${REMOTE_FREERDP_VERSION} installed in ${REMOTE_FREERDP_PREFIX}" \
    "Configure PlaDesk with:" \
    "  cmake -S ${REMOTE_PROJECT_ROOT} -B ${REMOTE_PROJECT_ROOT}/build-h264 -G Ninja -DREMOTE_FREERDP_ROOT=${REMOTE_FREERDP_PREFIX}"
