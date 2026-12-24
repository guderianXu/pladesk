#!/usr/bin/env bash
set -euo pipefail

SCRIPT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_SCRIPT="${SCRIPT_ROOT}/scripts/build-agent-transport-deps.sh"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/remote-agent-deps-test.XXXXXX")"
trap 'rm -rf -- "${TEST_ROOT}"' EXIT

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

assert_file() {
    [[ -f "$1" ]] || fail "missing file: $1"
}

write_fake_tools() {
    mkdir -p "${TEST_ROOT}/bin" "${TEST_ROOT}/vcpkg/downloads"
    printf 'fixture' > "${TEST_ROOT}/vcpkg/downloads/paullouisageneau-libdatachannel-v0.24.5.tar.gz"
    printf 'fixture' > "${TEST_ROOT}/vcpkg/downloads/cisco-libsrtp-v2.8.0.tar.gz"

    cat > "${TEST_ROOT}/bin/sha512sum" <<'EOF'
#!/usr/bin/env bash
case "$1" in
  *paullouisageneau-libdatachannel-v0.24.5.tar.gz)
    printf '%s  %s\n' '694561ba5b3e08ed35e7e167330d97455ee2ef8d298c9c41e12de4d07032bbe1bb2ebec1e35126187c57ef9492e7d1c82ffd0fa3511eabcdfb77efabfd4b7d9a' "$1" ;;
  *cisco-libsrtp-v2.8.0.tar.gz)
    if [[ "${FAKE_BAD_SRTP_SHA:-0}" == 1 ]]; then
      printf '%s  %s\n' 'bad' "$1"
    else
      printf '%s  %s\n' '6768f7976e5cc14a3bf2e9fc32042cab0b964f616fe5654516643a649a5d5f2b9ecb9e996467dd6d337777a9051b83a6e95f3cdc27e945062ce6da1cf8a2d462' "$1"
    fi ;;
  *) exec /usr/bin/sha512sum "$1" ;;
esac
EOF
    cat > "${TEST_ROOT}/bin/cmake" <<'EOF'
#!/usr/bin/env bash
printf 'cmake %s\n' "$*" >> "${FAKE_CALL_LOG}"
exit 0
EOF
    cat > "${TEST_ROOT}/bin/x86_64-w64-mingw32-g++" <<'EOF'
#!/usr/bin/env bash
output=''
while [[ $# -gt 0 ]]; do
  if [[ "$1" == -o ]]; then output="$2"; shift 2; continue; fi
  shift
done
[[ -n "${output}" ]] || exit 2
: > "${output}"
EOF
    cat > "${TEST_ROOT}/bin/x86_64-w64-mingw32-objdump" <<'EOF'
#!/usr/bin/env bash
printf 'DLL Name: libdatachannel.dll\nDLL Name: libsrtp2.dll\n'
EOF
    cat > "${TEST_ROOT}/vcpkg/vcpkg" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
printf 'vcpkg %s\n' "$*" >> "${FAKE_CALL_LOG}"
if [[ "$1" == list ]]; then
  printf 'libsrtp:x64-test 2.8.0\n'
  exit 0
fi
[[ "$1" == install ]] || exit 2
candidate=''
triplet="${2##*:}"
for argument in "$@"; do
  case "${argument}" in --x-install-root=*) candidate="${argument#*=}";; esac
done
[[ -n "${candidate}" ]] || exit 2
root="${candidate}/${triplet}"
mkdir -p "${root}/share/libdatachannel" "${root}/lib" "${root}/include/rtc" "${root}/include/srtp2"
printf 'RTC_ENABLE_MEDIA=1\n' > "${root}/share/libdatachannel/LibDataChannelTargets.cmake"
: > "${root}/include/rtc/rtc.hpp"
: > "${root}/include/srtp2/srtp.h"
: > "${root}/lib/libdatachannel.dll.a"
if [[ "${FAKE_OMIT_SRTP:-0}" != 1 ]]; then
  if [[ "${triplet}" == *mingw* ]]; then
    : > "${root}/lib/libsrtp2.dll.a"
  else
    : > "${root}/lib/libsrtp2.a"
  fi
fi
EOF
    chmod +x "${TEST_ROOT}/bin/sha512sum" "${TEST_ROOT}/bin/cmake" \
        "${TEST_ROOT}/bin/x86_64-w64-mingw32-g++" \
        "${TEST_ROOT}/bin/x86_64-w64-mingw32-objdump" "${TEST_ROOT}/vcpkg/vcpkg"
}

run_build() {
    local platform="$1"
    local target="$2"
    shift 2
    env PATH="${TEST_ROOT}/bin:${PATH}" \
        FAKE_CALL_LOG="${TEST_ROOT}/calls.log" \
        REMOTE_PROJECT_ROOT="${TEST_ROOT}/project" \
        VCPKG_ROOT="${TEST_ROOT}/vcpkg" \
        REMOTE_AGENT_PLATFORM="${platform}" \
        REMOTE_AGENT_TRANSPORT_ROOT="${target}" "$@" \
        bash "${BUILD_SCRIPT}"
}

write_fake_tools
mkdir -p "${TEST_ROOT}/project/.deps"

# Linux and Android retain their static archive rule and promote only after
# the offline install and verification path succeeds.
linux_target="${TEST_ROOT}/linux-prefix"
run_build linux "${linux_target}"
assert_file "${linux_target}/x64-linux/lib/libsrtp2.a"
grep -Fq -- '--no-downloads' "${TEST_ROOT}/calls.log" || fail 'vcpkg did not receive --no-downloads'
grep -Fq -- '--classic' "${TEST_ROOT}/calls.log" || fail 'vcpkg did not receive --classic'

android_target="${TEST_ROOT}/android-prefix"
run_build android "${android_target}"
assert_file "${android_target}/arm64-android/lib/libsrtp2.a"

# MinGW uses the valid DLL import library and executes its PE import probe.
windows_target="${TEST_ROOT}/windows-prefix"
run_build windows "${windows_target}"
assert_file "${windows_target}/x64-mingw-dynamic-release/lib/libsrtp2.dll.a"

# A missing SRTP library must fail and must not replace the existing target.
missing_target="${TEST_ROOT}/missing-prefix"
mkdir -p "${missing_target}"
printf 'old-prefix' > "${missing_target}/sentinel"
if FAKE_OMIT_SRTP=1 run_build android "${missing_target}"; then
    fail 'missing SRTP library unexpectedly passed'
fi
[[ "$(<"${missing_target}/sentinel")" == old-prefix ]] || fail 'failed candidate changed target prefix'

# Both pinned SHA512 checks run before vcpkg. A mismatch cannot promote.
sha_target="${TEST_ROOT}/sha-prefix"
mkdir -p "${sha_target}"
printf 'old-prefix' > "${sha_target}/sentinel"
: > "${TEST_ROOT}/calls.log"
if FAKE_BAD_SRTP_SHA=1 run_build linux "${sha_target}"; then
    fail 'bad SRTP SHA512 unexpectedly passed'
fi
[[ "$(<"${sha_target}/sentinel")" == old-prefix ]] || fail 'SHA failure changed target prefix'
if [[ -s "${TEST_ROOT}/calls.log" ]]; then
    fail 'vcpkg ran after SHA512 failure'
fi

printf 'PASS build-agent-transport-deps script tests\n'
