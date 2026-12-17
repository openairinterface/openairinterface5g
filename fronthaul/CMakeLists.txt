# SPDX-License-Identifier: LicenseRef-CSSL-1.0

find_package(PkgConfig REQUIRED)
# use env var PKG_CONFIG_PATH to override paths to libdpdk.pc
pkg_check_modules(dpdk REQUIRED IMPORTED_TARGET libdpdk>=22.11)
# DPDK's pkg-config Cflags carry the -march DPDK itself was built for (e.g.
# corei7). It would override the target ISA chosen in CMAKE_C_FLAGS: it comes
# later on the command line, and GCC lets -march win over earlier flags.
get_target_property(_dpdk_cflags PkgConfig::dpdk INTERFACE_COMPILE_OPTIONS)
if(_dpdk_cflags)
  list(FILTER _dpdk_cflags EXCLUDE REGEX "^-march=")
  set_target_properties(PkgConfig::dpdk PROPERTIES INTERFACE_COMPILE_OPTIONS "${_dpdk_cflags}")
endif()
add_subdirectory(common)
add_subdirectory(oru)
