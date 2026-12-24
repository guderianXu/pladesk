set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_ENV_PASSTHROUGH PATH)

set(VCPKG_CMAKE_SYSTEM_NAME MinGW)
set(VCPKG_POLICY_DLLS_WITHOUT_LIBS enabled)
set(VCPKG_BUILD_TYPE release)

# MinGW-w64's POSIX thread model does not provide the optional C11
# <threads.h> API. Some upstream projects otherwise infer it solely from
# __STDC_VERSION__ and fail while compiling their Windows fallback.
set(VCPKG_C_FLAGS
    "-D__STDC_NO_THREADS__=1 -Wno-error=format -Wno-error=format-extra-args")
set(VCPKG_CXX_FLAGS "-D__STDC_NO_THREADS__=1")

# A few community MinGW ports promote format warnings to errors even though
# their Windows format macros are valid for the target runtime.
set(VCPKG_CMAKE_CONFIGURE_OPTIONS "-DCMAKE_COMPILE_WARNING_AS_ERROR=OFF")
