add_executable(micmonitor_tests
    test_device_utils.cpp
)
target_link_libraries(micmonitor_tests PRIVATE micmonitor_core)
add_test(NAME device_utils COMMAND micmonitor_tests)

foreach(test_name ring_buffer format_converter wave_format drift_controller)
    add_executable(test_${test_name} test_${test_name}.cpp)
    target_link_libraries(test_${test_name} PRIVATE micmonitor_core)
    add_test(NAME ${test_name} COMMAND test_${test_name})
endforeach()
