# SPDX-License-Identifier: LicenseRef-CSSL-1.0

add_library(fh_timer fh_timer.c)
target_include_directories(fh_timer PUBLIC ./)
target_link_libraries(fh_timer PRIVATE PkgConfig::dpdk m pthread)
target_link_libraries(fh_timer PUBLIC UTIL)

add_library(fh_send fh_send.c)
target_include_directories(fh_send PUBLIC ./)
target_link_libraries(fh_send PUBLIC fh_timer UTIL)
target_link_libraries(fh_send PRIVATE PkgConfig::dpdk)

add_library(fh_recv fh_recv.c)
target_include_directories(fh_recv PUBLIC ./)
target_link_libraries(fh_recv PRIVATE PkgConfig::dpdk)
target_link_libraries(fh_recv PUBLIC fh_timer UTIL)

add_library(fh_histogram fh_histogram.c)
target_include_directories(fh_histogram PUBLIC ./)
target_link_libraries(fh_histogram PRIVATE UTIL)

add_library(fh_compression fh_compression.cpp)
target_include_directories(fh_compression PUBLIC ./)
target_link_libraries(fh_compression PRIVATE UTIL utils)

add_library(fh_common INTERFACE)
target_link_libraries(fh_common INTERFACE fh_timer fh_send fh_recv)
target_include_directories(fh_common INTERFACE ./)

add_subdirectory(xran_pkt)

add_library(fh_io fh_io.c)
target_include_directories(fh_io PUBLIC ./)
target_link_libraries(fh_io PUBLIC fh_common xran_pkt PkgConfig::dpdk PRIVATE UTIL)

add_library(fh_eal fh_eal.c)
target_include_directories(fh_eal PUBLIC ./)
target_link_libraries(fh_eal PUBLIC fh_io PkgConfig::dpdk PRIVATE UTIL pthread)

if (ENABLE_TESTS)
    add_subdirectory(tests)
endif()
