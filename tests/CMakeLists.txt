add_executable(micmonitor_tests
    test_device_utils.cpp
)

target_link_libraries(micmonitor_tests PRIVATE micmonitor_core)

add_test(NAME device_utils COMMAND micmonitor_tests)
