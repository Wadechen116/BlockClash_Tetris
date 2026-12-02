find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
add_executable(bc_protocol_tests tst_protocol.cpp)
set_target_properties(bc_protocol_tests PROPERTIES AUTOMOC ON)
target_link_libraries(bc_protocol_tests PRIVATE blockclash::protocol Qt6::Test)
add_test(NAME bc_protocol_tests COMMAND bc_protocol_tests)

