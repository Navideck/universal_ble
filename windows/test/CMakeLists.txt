cmake_minimum_required(VERSION 3.21)
project(universal_ble_windows_tests LANGUAGES CXX)

enable_testing()

# Adds a test executable built the way the plugin ships: C++20, warnings as
# errors and, on MSVC, the standard library without exceptions
# (_HAS_EXCEPTIONS=0), as Flutter's app template builds the plugin. The tests
# that need no Windows API also build with GCC and Clang.
function(universal_ble_test name)
  add_executable(${name} ${ARGN})
  target_compile_features(${name} PRIVATE cxx_std_20)
  target_include_directories(${name} PRIVATE ../src)
  if(MSVC)
    target_compile_options(${name} PRIVATE /W4 /WX /utf-8 /EHsc /permissive-)
    target_compile_definitions(${name} PRIVATE _HAS_EXCEPTIONS=0)
  else()
    target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
  endif()
  add_test(NAME ${name} COMMAND ${name})
endfunction()

universal_ble_test(async_operation_tracker_test async_operation_tracker_test.cpp)

universal_ble_test(scan_result_merge_test scan_result_merge_test.cpp)

# Drives the platform-agnostic filter core from the shared Dart/Android/C++
# conformance fixture.
universal_ble_test(scan_filter_matcher_test
  scan_filter_matcher_test.cpp
  ../src/scan_filter_matcher.cpp
)
target_compile_definitions(scan_filter_matcher_test PRIVATE
  SCAN_FILTER_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../test/fixtures/scan_filter_cases.tsv"
)

# Drives the ATT error mapping used when a peripheral refuses a read, write or
# subscription. Platform-agnostic so it runs on every host.
universal_ble_test(att_error_mapper_test
  att_error_mapper_test.cpp
  ../src/att_error_mapper.cpp
)
target_compile_definitions(att_error_mapper_test PRIVATE
  ATT_ERROR_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../test/fixtures/att_error_cases.tsv"
)

# Covers the little-endian UUID expansion used for advertised Service Data.
# Platform-agnostic so it runs on every host.
universal_ble_test(advertisement_uuid_test
  advertisement_uuid_test.cpp
  ../src/advertisement_uuid.cpp
)

# Covers the per-characteristic failure state that keeps a wedged client from
# logging one line per notification. Platform-agnostic so it runs on every host.
universal_ble_test(notification_failure_log_test notification_failure_log_test.cpp)

# Covers cancellation of in-flight peripheral service adds by removeService and
# clearServices. Platform-agnostic so it runs on every host.
universal_ble_test(peripheral_service_lifecycle_test
  peripheral_service_lifecycle_test.cpp
)

# Covers how a deviceId from Dart is read as a Bluetooth address.
# Platform-agnostic so it runs on every host.
universal_ble_test(device_address_test device_address_test.cpp)

if(WIN32)
  # The per-address gate that makes a reconnect wait for the previous close.
  # It and the request order below are built on Windows events.
  universal_ble_test(address_cleanup_gate_test address_cleanup_gate_test.cpp)

  # The per-device chain that issues GATT requests in call order.
  universal_ble_test(issue_order_test issue_order_test.cpp)

  universal_ble_test(cleanup_drain_test cleanup_drain_test.cpp)
  target_link_libraries(cleanup_drain_test PRIVATE windowsapp)
  set_tests_properties(cleanup_drain_test PROPERTIES TIMEOUT 10)
  add_test(NAME stalled_cleanup_drain_test
    COMMAND cleanup_drain_test --stalled-cleanup)
  set_tests_properties(stalled_cleanup_drain_test PROPERTIES TIMEOUT 10)
  add_test(NAME cleanup_pin_failure_test
    COMMAND cleanup_drain_test --pin-failure)
  set_tests_properties(cleanup_pin_failure_test PROPERTIES TIMEOUT 10)

  universal_ble_test(callback_drain_test callback_drain_test.cpp)
  target_link_libraries(callback_drain_test PRIVATE windowsapp)
  set_tests_properties(callback_drain_test PROPERTIES TIMEOUT 10)

  universal_ble_test(initialization_lifetime_test initialization_lifetime_test.cpp)
  target_link_libraries(initialization_lifetime_test PRIVATE windowsapp)
  set_tests_properties(initialization_lifetime_test PROPERTIES TIMEOUT 10)

  # Covers the GATT status policy discovery uses: Windows denies access to some
  # services (it reserves HID over GATT, 0x1812, for itself), so AccessDenied is
  # skipped while every other status still ends discovery (#400).
  universal_ble_test(gatt_discovery_policy_test gatt_discovery_policy_test.cpp)
  target_link_libraries(gatt_discovery_policy_test PRIVATE windowsapp)
endif()
