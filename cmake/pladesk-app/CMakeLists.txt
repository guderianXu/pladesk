# Keep the executable target's SOURCE_DIR free of build trees and release
# artifacts. Qt uses this directory as an Android/QML deployment scan root.
qt_add_executable(pladesk MANUAL_FINALIZATION)
set_target_properties(pladesk PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
