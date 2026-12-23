# SPDX-License-Identifier: LicenseRef-CSSL-1.0

add_library(noise_device noise_device.c)
target_link_libraries(noise_device PRIVATE log_headers m)
target_include_directories(noise_device PUBLIC ./)
add_subdirectory(batched_fft)
add_library(channel_pipeline channel_pipeline.c channel_pipeline_simd.c)
set_target_properties(channel_pipeline PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  target_sources(channel_pipeline PRIVATE channel_pipeline_neon.c)
elseif (AVX512)
  target_sources(channel_pipeline PRIVATE channel_pipeline_avx512.c)
else()
  target_sources(channel_pipeline PRIVATE channel_pipeline_avx2.c)
endif()
if (ENABLE_CHANNEL_SIM_CUDA)
  target_sources(channel_pipeline PRIVATE
    channel_pipeline_gpu.cu
  )
endif()
target_link_libraries(channel_pipeline PUBLIC thread-pool noise_device PRIVATE batched_fft)
if (ENABLE_CHANNEL_SIM_CUDA)
  target_link_libraries(channel_pipeline PUBLIC CUDA::toolkit CUDA::cufft)
endif()

if(ENABLE_CHANNEL_SIM_CUDA)
    add_library(oai_cuda_lib STATIC
        multipath_channel.cu
        phase_noise.cu
        channel_pipeline.cu
    )
    set_target_properties(oai_cuda_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)

    target_link_libraries(oai_cuda_lib PUBLIC CUDA::toolkit)

    target_include_directories(oai_cuda_lib PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(channel_pipeline PUBLIC oai_cuda_lib)
endif()
