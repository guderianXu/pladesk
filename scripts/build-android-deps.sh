#!/usr/bin/env bash
set -euo pipefail

REMOTE_SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REMOTE_PROJECT_ROOT="$(cd -- "${REMOTE_SCRIPT_DIR}/.." && pwd)"
REMOTE_DEPS_ROOT="${REMOTE_DEPS_ROOT:-${REMOTE_PROJECT_ROOT}/.deps}"
REMOTE_ANDROID_ABI="${REMOTE_ANDROID_ABI:-arm64-v8a}"
REMOTE_ANDROID_API="${REMOTE_ANDROID_API:-28}"
REMOTE_FREERDP_VERSION="${REMOTE_FREERDP_VERSION:-3.30.0}"
REMOTE_QTKEYCHAIN_VERSION="${REMOTE_QTKEYCHAIN_VERSION:-0.17.0}"

REMOTE_ANDROID_PREFIX="${REMOTE_ANDROID_DEPS_ROOT:-${REMOTE_DEPS_ROOT}/android-arm64}"
REMOTE_FREERDP_SOURCE="${REMOTE_FREERDP_SOURCE:-${REMOTE_DEPS_ROOT}/src/freerdp-${REMOTE_FREERDP_VERSION}-android}"
REMOTE_FREERDP_BUILD="${REMOTE_FREERDP_BUILD:-${REMOTE_DEPS_ROOT}/build/freerdp-${REMOTE_FREERDP_VERSION}-android-${REMOTE_ANDROID_ABI}}"
REMOTE_QTKEYCHAIN_SOURCE="${REMOTE_QTKEYCHAIN_SOURCE:-${REMOTE_DEPS_ROOT}/src/qtkeychain-${REMOTE_QTKEYCHAIN_VERSION}}"
REMOTE_QTKEYCHAIN_BUILD="${REMOTE_QTKEYCHAIN_BUILD:-${REMOTE_DEPS_ROOT}/build/qtkeychain-${REMOTE_QTKEYCHAIN_VERSION}-android-${REMOTE_ANDROID_ABI}}"

for REMOTE_REQUIRED_TOOL in git cmake ninja; do
    if ! command -v "${REMOTE_REQUIRED_TOOL}" >/dev/null 2>&1; then
        printf 'Missing required tool: %s\n' "${REMOTE_REQUIRED_TOOL}" >&2
        exit 1
    fi
done

if [[ -z "${ANDROID_NDK_ROOT:-}" ]]; then
    printf 'ANDROID_NDK_ROOT must point to an installed Android NDK.\n' >&2
    exit 1
fi
if [[ ! -f "${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake" ]]; then
    printf 'Android NDK toolchain not found below ANDROID_NDK_ROOT=%s\n' "${ANDROID_NDK_ROOT}" >&2
    exit 1
fi
if [[ -z "${ANDROID_SDK_ROOT:-}" || ! -d "${ANDROID_SDK_ROOT}" ]]; then
    printf 'ANDROID_SDK_ROOT must point to an installed Android SDK.\n' >&2
    exit 1
fi
if [[ -z "${QT_ANDROID_ROOT:-}" || ! -f "${QT_ANDROID_ROOT}/lib/cmake/Qt6/qt.toolchain.cmake" ]]; then
    printf 'QT_ANDROID_ROOT must point to a Qt for Android installation.\n' >&2
    exit 1
fi
if [[ -z "${QT_HOST_PATH:-}" || ! -d "${QT_HOST_PATH}" ]]; then
    printf 'QT_HOST_PATH must point to the matching desktop Qt installation.\n' >&2
    exit 1
fi
if [[ "${REMOTE_ANDROID_ABI}" != "arm64-v8a" ]]; then
    printf 'This project baseline currently supports REMOTE_ANDROID_ABI=arm64-v8a only.\n' >&2
    exit 1
fi

# Qt's Android toolchain accepts both the modern CMAKE_ANDROID_NDK name and
# the NDK's conventional ANDROID_NDK variable. Supplying both also keeps the
# FreeRDP external projects and QtKeychain on the exact same NDK revision.
REMOTE_ANDROID_TOOLCHAIN="${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake"

REMOTE_ECM_MODULE_PATH="${REMOTE_ECM_MODULE_PATH:-}"
if [[ -z "${REMOTE_ECM_MODULE_PATH}" ]]; then
    for REMOTE_ECM_CANDIDATE in /usr/share/ECM/modules /usr/local/share/ECM/modules; do
        if [[ -f "${REMOTE_ECM_CANDIDATE}/ECMSetupVersion.cmake" ]]; then
            REMOTE_ECM_MODULE_PATH="${REMOTE_ECM_CANDIDATE}"
            break
        fi
    done
fi
if [[ -z "${REMOTE_ECM_MODULE_PATH}" ]]; then
    printf 'ECMSetupVersion.cmake was not found. Install extra-cmake-modules or set REMOTE_ECM_MODULE_PATH.\n' >&2
    exit 1
fi

mkdir -p "${REMOTE_DEPS_ROOT}/src" "${REMOTE_DEPS_ROOT}/build" "${REMOTE_ANDROID_PREFIX}"

if [[ ! -d "${REMOTE_FREERDP_SOURCE}/.git" ]]; then
    git clone --depth 1 --branch "${REMOTE_FREERDP_VERSION}" \
        https://github.com/FreeRDP/FreeRDP.git "${REMOTE_FREERDP_SOURCE}"
fi

REMOTE_FREERDP_ANDROID_TLS_PATCH="${REMOTE_PROJECT_ROOT}/patches/freerdp-3.30.0-android-tlsalloc.patch"
if git -C "${REMOTE_FREERDP_SOURCE}" apply --reverse --check \
       "${REMOTE_FREERDP_ANDROID_TLS_PATCH}" >/dev/null 2>&1; then
    printf 'FreeRDP Android TlsAlloc compatibility patch is already applied.\n'
elif git -C "${REMOTE_FREERDP_SOURCE}" apply --check \
         "${REMOTE_FREERDP_ANDROID_TLS_PATCH}"; then
    git -C "${REMOTE_FREERDP_SOURCE}" apply "${REMOTE_FREERDP_ANDROID_TLS_PATCH}"
else
    printf 'FreeRDP Android TlsAlloc patch does not apply to %s.\n' \
        "${REMOTE_FREERDP_SOURCE}" >&2
    exit 1
fi

REMOTE_FREERDP_ANDROID_CMAKE="${REMOTE_FREERDP_SOURCE}/client/Android/Studio/freeRDPCore/src/main/cpp"
cmake -S "${REMOTE_FREERDP_ANDROID_CMAKE}" -B "${REMOTE_FREERDP_BUILD}" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${REMOTE_ANDROID_TOOLCHAIN}" \
    -DANDROID_ABI="${REMOTE_ANDROID_ABI}" \
    -DANDROID_PLATFORM="android-${REMOTE_ANDROID_API}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DWITH_MEDIACODEC=OFF \
    -DWITH_FFMPEG=ON \
    -DWITH_OPENH264=ON
cmake --build "${REMOTE_FREERDP_BUILD}" --target copyLibs --parallel

REMOTE_FREERDP_PREFIX="${REMOTE_FREERDP_SOURCE}/client/Android/Studio/freeRDPCore/src/main/jniLibs/${REMOTE_ANDROID_ABI}"
if [[ ! -f "${REMOTE_FREERDP_PREFIX}/libfreerdp3.so" ]]; then
    printf 'FreeRDP Android superbuild did not produce %s/libfreerdp3.so\n' \
        "${REMOTE_FREERDP_PREFIX}" >&2
    exit 1
fi
cmake -E copy_directory "${REMOTE_FREERDP_PREFIX}" "${REMOTE_ANDROID_PREFIX}"

if [[ ! -d "${REMOTE_QTKEYCHAIN_SOURCE}/.git" ]]; then
    git clone --depth 1 --branch "${REMOTE_QTKEYCHAIN_VERSION}" \
        https://github.com/frankosterfeld/qtkeychain.git "${REMOTE_QTKEYCHAIN_SOURCE}"
fi

cmake -S "${REMOTE_QTKEYCHAIN_SOURCE}" -B "${REMOTE_QTKEYCHAIN_BUILD}" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${QT_ANDROID_ROOT}/lib/cmake/Qt6/qt.toolchain.cmake" \
    -DQT_HOST_PATH="${QT_HOST_PATH}" \
    -DANDROID_SDK_ROOT="${ANDROID_SDK_ROOT}" \
    -DANDROID_NDK="${ANDROID_NDK_ROOT}" \
    -DCMAKE_ANDROID_NDK="${ANDROID_NDK_ROOT}" \
    -DANDROID_ABI="${REMOTE_ANDROID_ABI}" \
    -DANDROID_PLATFORM="android-${REMOTE_ANDROID_API}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${REMOTE_ANDROID_PREFIX}" \
    -DCMAKE_MODULE_PATH="${REMOTE_ECM_MODULE_PATH}" \
    -DBUILD_WITH_QT5=OFF \
    -DBUILD_SHARED_LIBS=ON \
    -DBUILD_TRANSLATIONS=OFF \
    -DBUILD_TEST_APPLICATION=OFF \
    -DBUILD_QTQUICK_DEMO=OFF \
    -DBUILD_TESTING=OFF
cmake --build "${REMOTE_QTKEYCHAIN_BUILD}" --parallel
cmake --install "${REMOTE_QTKEYCHAIN_BUILD}"

printf '%s\n' \
    "Android ${REMOTE_ANDROID_ABI} dependencies installed in ${REMOTE_ANDROID_PREFIX}" \
    "Configure PlaDesk with:" \
    "  export REMOTE_ANDROID_DEPS_ROOT=${REMOTE_ANDROID_PREFIX}" \
    "  cmake --preset android-arm64" \
    "  cmake --build --preset android-arm64" \
    "  cmake --build ${REMOTE_PROJECT_ROOT}/build-android-arm64 --target apk"
