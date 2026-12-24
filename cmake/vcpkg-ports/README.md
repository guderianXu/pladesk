# Local dependency compatibility fixes

`freerdp` is copied from the repository's pinned vcpkg baseline (FreeRDP 3.30.0).
The only local change sets `__STDC_NO_THREADS__=1` when compiling with MinGW:
Ubuntu's MinGW-w64 11 headers do not ship the C11 `threads.h` header, while
WinPR already has a Windows/GNU thread-local-storage fallback. This does not
disable FreeRDP threading or the native Agent transport. Keep this overlay
version aligned when intentionally updating the registry baseline.

`qtdeclarative` is copied from the same Qt 6.11.1 baseline. Its only source
patch omits `qmlscene`, `qmltime`, and `qmlplugindump` while cross-compiling:
these are development utilities, while vcpkg's static Linux host Qt cannot
provide them to a dynamic MinGW target. Runtime Qt Quick/QML modules remain
enabled. Remove or revalidate this overlay when the baseline fixes the host
tool mismatch.
