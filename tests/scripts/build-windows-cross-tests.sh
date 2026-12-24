#!/usr/bin/env bash
set -euo pipefail

SCRIPT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_SCRIPT="${SCRIPT_ROOT}/scripts/build-windows-cross.sh"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/remote-windows-cross-test.XXXXXX")"
trap 'rm -rf -- "${TEST_ROOT}"' EXIT

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
assert_file() { [[ -f "$1" ]] || fail "missing file: $1"; }
tree_hash() {
    (cd "$1" && find . -type f -printf '%P\n' | LC_ALL=C sort | while IFS= read -r path; do sha256sum -- "$path"; done)
}

mkdir -p "${TEST_ROOT}/bin" "${TEST_ROOT}/project/.deps/windows-x64" \
    "${TEST_ROOT}/project/cmake/triplets" "${TEST_ROOT}/project/scripts" \
    "${TEST_ROOT}/vcpkg/scripts/buildsystems" "${TEST_ROOT}/vcpkg/scripts/toolchains" "${TEST_ROOT}/cache"
printf 'legacy prefix must stay untouched\n' > "${TEST_ROOT}/project/.deps/windows-x64/sentinel"
legacy_before="$(tree_hash "${TEST_ROOT}/project/.deps/windows-x64")"

# Keep the cross-build test offline, including the gamepad dependency bootstrap.
printf '#!/usr/bin/env bash\nexit 0\n' > "${TEST_ROOT}/project/scripts/bootstrap-windows-gamepad.sh"
chmod +x "${TEST_ROOT}/project/scripts/bootstrap-windows-gamepad.sh"

cat > "${TEST_ROOT}/bin/cmake" <<'EOF'
#!/usr/bin/env bash
printf 'cmake %s\n' "$*" >> "${FAKE_CALL_LOG}"
if [[ "$1" != --build ]]; then
  for ((i=1; i<=$#; ++i)); do
    if [[ "${!i}" == -B ]]; then j=$((i + 1)); mkdir -p "${!j}"; fi
  done
fi
exit 0
EOF
cat > "${TEST_ROOT}/bin/ninja" <<'EOF'
#!/usr/bin/env bash
exit 0
EOF
cat > "${TEST_ROOT}/bin/x86_64-w64-mingw32-g++" <<'EOF'
#!/usr/bin/env bash
exit 0
EOF
cat > "${TEST_ROOT}/bin/ctest" <<'EOF'
#!/usr/bin/env bash
printf 'ctest %s\n' "$*" >> "${FAKE_CALL_LOG}"
exit 0
EOF
cat > "${TEST_ROOT}/vcpkg/vcpkg" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
printf 'vcpkg %s\n' "$*" >> "${FAKE_CALL_LOG}"
candidate=''; target='x64-mingw-dynamic-release'; host='x64-linux-dynamic-release'
for arg in "$@"; do
  case "$arg" in
    --x-install-root=*) candidate="${arg#*=}" ;;
    --triplet=*) target="${arg#*=}" ;;
    --host-triplet=*) host="${arg#*=}" ;;
  esac
done
[[ -n "$candidate" ]] || exit 2
mkdir -p "${candidate}/vcpkg" "${candidate}/${target}/bin" \
  "${candidate}/${host}/share/Qt6" "${candidate}/${host}/tools/Qt6/bin"
touch "${candidate}/${target}/bin/Qt6Core.dll" "${candidate}/${host}/share/Qt6/Qt6Config.cmake" \
  "${candidate}/${host}/tools/Qt6/bin/qmltime"
for package in qtbase qtdeclarative qtshadertools qtsvg qtlanguageserver qttools; do
  printf 'Package: %s\nVersion: 6.11.1\nArchitecture: %s\nStatus: install ok installed\n\n' "$package" "$target"
done > "${candidate}/vcpkg/status"
printf 'Package: qtkeychain-qt6\nVersion: 0.14.3\nPort-Version: 1\nDepends: qtbase, qttools:%s, vcpkg-cmake:%s, vcpkg-cmake-config:%s\nArchitecture: %s\nMulti-Arch: same\nAbi: test\nDescription: test package with a status line beyond a fixed grep window\nStatus: install ok installed\n' \
  "$host" "$host" "$host" "$target" >> "${candidate}/vcpkg/status"
EOF
chmod +x "${TEST_ROOT}/bin/"* "${TEST_ROOT}/vcpkg/vcpkg"
touch "${TEST_ROOT}/vcpkg/scripts/buildsystems/vcpkg.cmake" "${TEST_ROOT}/vcpkg/scripts/toolchains/mingw.cmake"
cp "${SCRIPT_ROOT}/cmake/triplets/x64-mingw-dynamic-release.cmake" \
    "${TEST_ROOT}/project/cmake/triplets/x64-mingw-dynamic-release.cmake"
cp "${SCRIPT_ROOT}/cmake/triplets/x64-linux-dynamic-release.cmake" \
    "${TEST_ROOT}/project/cmake/triplets/x64-linux-dynamic-release.cmake"

env PATH="${TEST_ROOT}/bin:${PATH}" REMOTE_WINDOWS_TOOL_PATH="${TEST_ROOT}/bin" FAKE_CALL_LOG="${TEST_ROOT}/calls.log" \
    REMOTE_PROJECT_ROOT="${TEST_ROOT}/project" VCPKG_ROOT="${TEST_ROOT}/vcpkg" \
    REMOTE_VCPKG_BINARY_CACHE="${TEST_ROOT}/cache" REMOTE_WINDOWS_BUILD_DIR="${TEST_ROOT}/build" \
    bash "${BUILD_SCRIPT}"

prefix="${TEST_ROOT}/project/.deps/windows-x64-qt6111"
assert_file "${prefix}/x64-mingw-dynamic-release/bin/Qt6Core.dll"
assert_file "${prefix}/x64-linux-dynamic-release/share/Qt6/Qt6Config.cmake"
assert_file "${prefix}/x64-linux-dynamic-release/tools/Qt6/bin/qmltime"
[[ "$(tree_hash "${TEST_ROOT}/project/.deps/windows-x64")" == "$legacy_before" ]] || fail 'legacy prefix changed'
grep -Fq -- '--classic' "${TEST_ROOT}/calls.log" || fail 'classic vcpkg mode missing'
grep -Fq -- '--no-downloads' "${TEST_ROOT}/calls.log" || fail 'offline vcpkg mode missing'
grep -Fq -- '--overlay-triplets=' "${TEST_ROOT}/calls.log" || fail 'isolated overlay triplet missing'
grep -Fq -- '-DVCPKG_MANIFEST_INSTALL=OFF' "${TEST_ROOT}/calls.log" || fail 'manifest disable missing'
grep -Fq -- '-DVCPKG_OVERLAY_TRIPLETS=' "${TEST_ROOT}/calls.log" || fail 'CMake overlay triplet missing'
grep -Fq -- '-DVCPKG_TARGET_ARCHITECTURE=x64' "${TEST_ROOT}/calls.log" || fail 'MinGW target architecture missing'
grep -Fq -- '-DREMOTE_BUILD_TESTS=ON' "${TEST_ROOT}/calls.log" || fail 'cross tests not enabled'
grep -Fq -- '--target pladesk pladesk-updater pladesk-host-service pladesk-agent-host pladesk-session-host pladesk-install pladesk-uninstall' \
    "${TEST_ROOT}/calls.log" || fail 'PlaDesk Windows targets missing'
grep -Fq -- '-DQT_HOST_PATH=' "${TEST_ROOT}/calls.log" || fail 'Qt host path missing'
grep -Fq -- '--host-triplet=x64-linux-dynamic-release' "${TEST_ROOT}/calls.log" || fail 'dynamic Qt host triplet missing'
grep -Fq -- 'ctest --test-dir' "${TEST_ROOT}/calls.log" || fail 'CTest enumeration missing'
grep -Fq -- '-D__STDC_NO_THREADS__=1' \
    "${SCRIPT_ROOT}/cmake/triplets/x64-mingw-dynamic-release.cmake" || fail 'MinGW C11 threads guard missing'
grep -Fq -- 'VCPKG_CXX_FLAGS' \
    "${SCRIPT_ROOT}/cmake/triplets/x64-mingw-dynamic-release.cmake" || fail 'MinGW C++ flags must accompany C flags'
grep -Fq -- '-Wno-error=format' \
    "${SCRIPT_ROOT}/cmake/triplets/x64-mingw-dynamic-release.cmake" || fail 'MinGW format warning compatibility missing'
grep -Fq -- 'VCPKG_LIBRARY_LINKAGE dynamic' \
    "${SCRIPT_ROOT}/cmake/triplets/x64-linux-dynamic-release.cmake" || fail 'Qt host tools require dynamic linkage'
grep -Fq -- 'VCPKG_BUILD_TYPE release' \
    "${SCRIPT_ROOT}/cmake/triplets/x64-linux-dynamic-release.cmake" || fail 'Qt host triplet must be release-only'
printf 'PASS build-windows-cross script tests\n'
