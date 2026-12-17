# SPDX-License-Identifier: LicenseRef-CSSL-1.0

add_executable(test_byteswap16 test_byteswap16.cpp)
add_dependencies(tests test_byteswap16)
target_link_libraries(test_byteswap16 PRIVATE utils GTest::gtest)
add_test(NAME test_byteswap16 COMMAND ./test_byteswap16)
