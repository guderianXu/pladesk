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

qt_add_executable(remote_reconnect_policy_tests
    tests/tst_reconnectpolicy.cpp
    src/rdp/ReconnectPolicy.h
)
target_include_directories(remote_reconnect_policy_tests PRIVATE src)
target_link_libraries(remote_reconnect_policy_tests PRIVATE Qt6::Core Qt6::Test)
add_test(NAME remote_reconnect_policy_tests COMMAND remote_reconnect_policy_tests)

qt_add_executable(remote_input_queue_tests tests/tst_rdpinputqueue.cpp)
target_include_directories(remote_input_queue_tests PRIVATE src)
target_link_libraries(remote_input_queue_tests PRIVATE Qt6::Core Qt6::Test)
add_test(NAME remote_input_queue_tests COMMAND remote_input_queue_tests)

# Keep the portable test configuration usable on Qt Core-only hosts.
if(NOT TARGET Qt6::Gui)
    find_package(Qt6Gui 6.4 QUIET)
endif()
if(TARGET Qt6::Gui)
    qt_add_executable(remote_frame_pool_tests tests/tst_rdpframepool.cpp)
    target_include_directories(remote_frame_pool_tests PRIVATE src)
    target_link_libraries(remote_frame_pool_tests PRIVATE Qt6::Gui Qt6::Test)
    add_test(NAME remote_frame_pool_tests COMMAND remote_frame_pool_tests)
endif()
