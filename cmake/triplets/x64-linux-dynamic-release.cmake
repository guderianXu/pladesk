set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)

# QtDeclarative only builds several cross-compilation host tools (including
# qmltime) when the host Qt itself is shared. Keep this aligned with the
# dynamic Windows target instead of using vcpkg's static x64-linux default.
