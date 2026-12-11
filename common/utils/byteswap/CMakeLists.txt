# SPDX-License-Identifier: LicenseRef-CSSL-1.0

target_sources(utils PRIVATE byteswap16.c)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|arm)")
  target_sources(utils PRIVATE byteswap16_neon.c)
elseif (AVX512)
  target_sources(utils PRIVATE byteswap16_avx512.c)
elseif (AVX2)
  target_sources(utils PRIVATE byteswap16_avx2.c)
else()
  target_sources(utils PRIVATE byteswap16_generic.c)
endif()

if (ENABLE_TESTS)
  add_subdirectory(tests)
endif()
