/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*
 * channel_pipeline_gpu.cu: overlap-add block convolution with a fixed 256-point FFT.
 *
 * Faster implementation that direct conv for higher TX antenna count and/or longer CIR length
 * Fixed size FFT size is utilized to account for range of CIR up to 128 samples without massive cycle tradeoff
 * Init method sized for worst case at runtime based on #samples, with fixed 64TX antennas
 *
 */

#include "oai_cuda.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cuda_runtime.h>
#include <cufft.h>
#include <nvtx3/nvToolsExt.h>
#include "common/platform_types.h"
#include "common/utils/assertions.h"
#include "channel_pipeline.h"

#define CHECK_CUDA(val)                                                                          \
  {                                                                                              \
    if (val != cudaSuccess) {                                                                    \
      fprintf(stderr, "CUDA Error at %s:%d: %s\n", __FILE__, __LINE__, cudaGetErrorString(val)); \
      exit(EXIT_FAILURE);                                                                        \
    }                                                                                            \
  }

#define CHECK_CUFFT(val)                                                           \
  {                                                                                \
    if (val != CUFFT_SUCCESS) {                                                    \
      fprintf(stderr, "cuFFT Error at %s:%d: %d\n", __FILE__, __LINE__, (int)val); \
      exit(EXIT_FAILURE);                                                          \
    }                                                                              \
  }

// Fixed FFT block size for the overlap-add decomposition. channel_length must stay below this
// (checked below) so that the per-block signal length B = GPU_FFT_SIZE - channel_length + 1
// stays positive.
#define GPU_FFT_SIZE 256

// Worst-case bounds every GPU buffer and cuFFT plan is sized for, once, at init. A call whose
// num_samples/nb_tx/nb_rx/channel_length exceeds one of these aborts via AssertFatal rather than
// silently reallocating/replanning.
#define GPU_MAX_SAMPLES 131072 // 273 PRB at 122.88 Msps = 122880 samples per 1 ms block
#define GPU_MAX_NUM_TX_ANT 64
#define GPU_MAX_NUM_RX_ANT 64
// Both TX and RX can independently reach GPU_MAX_NUM_TX_ANT/GPU_MAX_NUM_RX_ANT (e.g. 4 TX on the UE
// side into 64 RX on the gNB side), but sizing chan_time/chan_freq/chan_plan for the full
// GPU_MAX_NUM_TX_ANT * GPU_MAX_NUM_RX_ANT cross product is wasteful; cap the total number of
// simultaneous tx*rx channel links instead.
#define GPU_MAX_NUM_LINKS (GPU_MAX_NUM_TX_ANT * 4)
// Practical cap on channel taps for the fixed-size buffers below; raise if a channel model needs
// a longer impulse response (this grows GPU_MAX_NUM_BLOCKS, and with it every FFT buffer, as
// GPU_MAX_CHANNEL_LENGTH shrinks the per-block window GPU_MIN_BLOCK_LEN).
#define GPU_MAX_CHANNEL_LENGTH 128
// Smallest possible per-block signal length, i.e. the block length at channel_length ==
// GPU_MAX_CHANNEL_LENGTH, which yields the largest possible num_blocks for GPU_MAX_SAMPLES.
#define GPU_MIN_BLOCK_LEN (GPU_FFT_SIZE - GPU_MAX_CHANNEL_LENGTH + 1)
#define GPU_MAX_NUM_BLOCKS (((GPU_MAX_SAMPLES + GPU_MAX_CHANNEL_LENGTH - 1) + GPU_MIN_BLOCK_LEN - 1) / GPU_MIN_BLOCK_LEN)
// Upper bound on accum_len = (num_blocks - 1) * block_len + GPU_FFT_SIZE for any valid
// (num_samples, channel_length): (num_blocks - 1) * block_len < x_len = num_samples +
// channel_length - 1, so accum_len < num_samples + channel_length - 1 + GPU_FFT_SIZE.
#define GPU_MAX_ACCUM_LEN (GPU_MAX_SAMPLES + GPU_MAX_CHANNEL_LENGTH - 1 + GPU_FFT_SIZE)
// Smallest TX/RX block FFT plan, in blocks per antenna. The plans double in size from here, the last one is num_blocks_max.
#define GPU_MIN_FFT_BLOCKS 8

static constexpr int fft_plan_count(int num_blocks, int blocks = GPU_MIN_FFT_BLOCKS)
{
  return blocks >= num_blocks ? 1 : 1 + fft_plan_count(num_blocks, 2 * blocks);
}
#define GPU_MAX_FFT_PLANS fft_plan_count(GPU_MAX_NUM_BLOCKS)
// Host memory areas a context can register with cuda_channel_pipeline_register_host()
#define GPU_MAX_HOST_REGIONS 4

// Per-call values. The graphs are captured once at init, so their kernels read these from device memory: the CPU fills
// h_params and the first graph node copies it to d_params.
struct CallParams {
  const c16_t *tx_sig0[GPU_MAX_NUM_TX_ANT];
  const c16_t *tx_sig1[GPU_MAX_NUM_TX_ANT];
  c16_t *rx_sig0[GPU_MAX_NUM_RX_ANT];
  c16_t *rx_sig1[GPU_MAX_NUM_RX_ANT];
  // Frequency-domain taps from all TX antennas to RX antenna rx: nb_tx rows of GPU_FFT_SIZE. In a call with several
  // channels (one per UE), each RX antenna points into the channel of its UE.
  const cufftComplex *chan_freq_rx[GPU_MAX_NUM_RX_ANT];
  uint32_t noise_offset;
  int nb_tx;
  int nb_rx;
  int num_samples;
  int num_samples_tx_sig0;
  int num_samples_rx_sig0;
  int x_len;
  int window_offset;
  int block_len;
  int num_blocks;
  int accum_len;
  float noise_power;
};

// Each call packs its blocks at a stride of its own num_blocks; the grids cover the plan size, extra blocks return.
__global__ void gather_zero_pad_tx_block_kernel(const CallParams *__restrict__ p, cufftComplex *__restrict__ tx_time)
{
  int aatx = blockIdx.y;
  int block = blockIdx.z;
  int idx = blockIdx.x * blockDim.x + threadIdx.x;
  if (aatx >= p->nb_tx || block >= p->num_blocks || idx >= GPU_FFT_SIZE)
    return;
  cufftComplex val = {0.0f, 0.0f};
  if (idx < p->block_len) {
    int sample = block * p->block_len + idx;
    if (sample < p->x_len) {
      c16_t s;
      if (sample < p->num_samples_tx_sig0) {
        s = p->tx_sig0[aatx][sample];
      } else {
        s = p->tx_sig1[aatx][sample - p->num_samples_tx_sig0];
      }
      val.x = (float)s.r;
      val.y = (float)s.i;
    }
  }
  tx_time[(aatx * p->num_blocks + block) * GPU_FFT_SIZE + idx] = val;
}

// blockIdx.y indexes `channel` in the caller's link order (rx * nb_tx + aatx, matching
// freq_multiply_accumulate_block_kernel below). chan_time/chan_freq/chan_plan are sized for
// GPU_MAX_NUM_LINKS total links (not the GPU_MAX_NUM_TX_ANT * GPU_MAX_NUM_RX_ANT cross product), so
// this writes at the contiguous caller_link position rather than a fixed max-antenna stride;
// cuda_channel_pipeline_channel_set() asserts nb_tx * nb_rx <= GPU_MAX_NUM_LINKS to keep this in bounds.
__global__ void gather_zero_pad_channel_kernel(const cf_t *__restrict__ taps,
                                               int channel_length,
                                               cufftComplex *__restrict__ chan_time)
{
  int caller_link = blockIdx.y;
  int idx = blockIdx.x * blockDim.x + threadIdx.x;
  if (idx >= GPU_FFT_SIZE)
    return;
  cufftComplex val = {0.0f, 0.0f};
  if (idx < channel_length) {
    cf_t c = taps[caller_link * channel_length + idx];
    val.x = c.r;
    val.y = c.i;
  }
  chan_time[caller_link * GPU_FFT_SIZE + idx] = val;
}

__global__ void freq_multiply_accumulate_block_kernel(const CallParams *__restrict__ p,
                                                      const cufftComplex *__restrict__ tx_freq,
                                                      cufftComplex *__restrict__ rx_freq_accum)
{
  int rx = blockIdx.y;
  int block = blockIdx.z;
  int bin = blockIdx.x * blockDim.x + threadIdx.x;
  if (rx >= p->nb_rx || block >= p->num_blocks || bin >= GPU_FFT_SIZE)
    return;
  const int nb_tx = p->nb_tx;
  const int stride = p->num_blocks;
  const cufftComplex *chan_freq = p->chan_freq_rx[rx];
  cufftComplex acc = {0.0f, 0.0f};
  for (int aatx = 0; aatx < nb_tx; aatx++) {
    cufftComplex a = tx_freq[(aatx * stride + block) * GPU_FFT_SIZE + bin];
    cufftComplex b = chan_freq[aatx * GPU_FFT_SIZE + bin];
    acc.x += a.x * b.x - a.y * b.y;
    acc.y += a.x * b.y + a.y * b.x;
  }
  rx_freq_accum[(rx * stride + block) * GPU_FFT_SIZE + bin] = acc;
}

// Overlap-add: each block's inverse-FFT result covers GPU_FFT_SIZE samples of the full linear
// convolution starting at block * block_len, and adjacent blocks overlap by
// channel_length - 1 = GPU_FFT_SIZE - block_len samples, so this must add rather than overwrite.
__global__ void scatter_add_block_kernel(const CallParams *__restrict__ p,
                                         const cufftComplex *__restrict__ rx_time,
                                         cufftComplex *__restrict__ rx_accum)
{
  int rx = blockIdx.y;
  int block = blockIdx.z;
  int idx = blockIdx.x * blockDim.x + threadIdx.x;
  if (rx >= p->nb_rx || block >= p->num_blocks || idx >= GPU_FFT_SIZE)
    return;
  int pos = block * p->block_len + idx;
  if (pos >= p->accum_len)
    return;
  cufftComplex v = rx_time[(rx * p->num_blocks + block) * GPU_FFT_SIZE + idx];
  float scale = 1.0f / (float)GPU_FFT_SIZE;
  atomicAdd(&rx_accum[rx * p->accum_len + pos].x, v.x * scale);
  atomicAdd(&rx_accum[rx * p->accum_len + pos].y, v.y * scale);
}

// Round to nearest (ties to even) and saturate to int16, as the CPU pipeline does.
__device__ static int16_t round_s16(float v)
{
  return (int16_t)__float2int_rn(fminf(fmaxf(v, -32768.0f), 32767.0f));
}

// Fills the noise table once, at init: N(0, 1) for each of I and Q.
__global__ void fill_noise_table_kernel(float2 *table, uint32_t size, unsigned long long seed)
{
  uint32_t i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= size)
    return;
  curandStatePhilox4_32_10_t s;
  curand_init(seed, i, 0, &s);
  table[i] = curand_normal2(&s);
}

// The noise of sample i on RX antenna rx is a table read at the call's random offset. The table holds at least
// nb_rx * num_samples values, so one call does not use a value twice.
__global__ void extract_and_noise_block_kernel(const CallParams *__restrict__ p,
                                               const cufftComplex *__restrict__ rx_accum,
                                               const float2 *__restrict__ noise_table,
                                               uint32_t noise_mask)
{
  int rx = blockIdx.y;
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  const int num_samples = p->num_samples;
  if (rx >= p->nb_rx || i >= num_samples)
    return;
  cufftComplex v = rx_accum[rx * p->accum_len + (p->window_offset + i)];
  float r = v.x;
  float im = v.y;
  const float noise_power = p->noise_power;
  if (noise_power > 0.0f) {
    float2 awgn = noise_table[(p->noise_offset + (uint32_t)(rx * num_samples + i)) & noise_mask];
    r += awgn.x * noise_power;
    im += awgn.y * noise_power;
  }
  c16_t out = {round_s16(r), round_s16(im)};
  if (i < p->num_samples_rx_sig0) {
    p->rx_sig0[rx][i] = out;
  } else {
    p->rx_sig1[rx][i - p->num_samples_rx_sig0] = out;
  }
}

struct GpuContext {
  cudaStream_t stream;
  int max_samples;
  float2 *d_noise_table;
  uint32_t noise_mask; // table size - 1, a power of two
  uint64_t noise_rng; // xorshift state for the offset of each call

  // The GPU cannot read pageable host memory (PCIe GPU): copy the signals through pinned, mapped buffers. Each TX
  // antenna holds max_samples + max_channel_length - 1 samples, each RX antenna max_samples.
  bool host_staging;
  c16_t *h_tx_stage;
  c16_t *h_rx_stage;
  c16_t *d_tx_stage;
  c16_t *d_rx_stage;
  // Host memory registered with cuda_channel_pipeline_register_host() (e.g. the shm ring of vrtsim)
  int num_host_regions;
  struct {
    char *h;
    char *d;
    size_t bytes;
  } host_regions[GPU_MAX_HOST_REGIONS];

  cf_t *h_taps; // pinned, num_tx_antenna * num_rx_antenna * max_channel_length
  cf_t *d_taps;

  // Actual antenna counts the buffers/plans below were sized for at init time (this session's
  // real nb_tx/nb_rx, not the architectural GPU_MAX_NUM_TX_ANT/GPU_MAX_NUM_RX_ANT worst case --
  // see the sizing comment in cuda_channel_pipeline_init()).
  int num_tx_antenna;
  int num_rx_antenna;
  // Session-actual channel_length bound and the num_blocks_max/accum_len_max it (together with
  // max_samples) implies -- replaces GPU_MAX_CHANNEL_LENGTH/GPU_MAX_NUM_BLOCKS/GPU_MAX_ACCUM_LEN
  // for buffer sizing and the largest cuFFT plan batch.
  int max_channel_length;
  int num_blocks_max;
  int accum_len_max;

  // cuFFT always transforms its whole batch, so a plan sized for num_blocks_max makes a one-symbol call pay for 1 ms of
  // blocks. A call uses the smallest plan that covers its blocks, and the graph built around that plan.
  int num_fft_plans;
  int fft_plan_blocks[GPU_MAX_FFT_PLANS];
  cufftHandle tx_plans[GPU_MAX_FFT_PLANS];
  cufftHandle rx_plans[GPU_MAX_FFT_PLANS];
  cudaGraphExec_t graphs[GPU_MAX_FFT_PLANS];
  cufftHandle chan_plan;

  CallParams *h_params; // pinned
  CallParams *d_params;

  cufftComplex *d_tx_time;
  cufftComplex *d_tx_freq;
  cufftComplex *d_chan_time;
  cufftComplex *d_rx_freq_accum;
  cufftComplex *d_rx_time;
  cufftComplex *d_rx_accum;
};

// The frequency-domain taps of one channel. The caller keeps one per link (e.g. per UE) and sets it again only when the
// taps change, so the channel FFT does not run on every call.
struct cuda_channel_pipeline_channel_s {
  cufftComplex *d_chan_freq;
  int nb_tx;
  int nb_rx;
  int channel_length;
};

// The whole call for one FFT plan, as one graph: a launch costs about as much CPU time as one kernel launch, and the CPU
// launch cost, not the GPU work, dominates short calls (O-RU DL symbols).
static cudaGraphExec_t build_graph(GpuContext *ctx, int plan)
{
  const int blocks = ctx->fft_plan_blocks[plan];
  const int threads = 256;
  const int fft_threads = (GPU_FFT_SIZE + threads - 1) / threads;
  // A call in this plan has accum_len <= blocks * GPU_FFT_SIZE and num_samples <= blocks * GPU_FFT_SIZE.
  const size_t accum_len = blocks * GPU_FFT_SIZE < ctx->accum_len_max ? blocks * GPU_FFT_SIZE : ctx->accum_len_max;
  const CallParams *p = ctx->d_params;

  cudaGraph_t graph;
  CHECK_CUDA(cudaStreamBeginCapture(ctx->stream, cudaStreamCaptureModeThreadLocal));
  CHECK_CUDA(cudaMemcpyAsync(ctx->d_params, ctx->h_params, sizeof(CallParams), cudaMemcpyHostToDevice, ctx->stream));
  CHECK_CUDA(cudaMemsetAsync(ctx->d_rx_accum, 0, ctx->num_rx_antenna * accum_len * sizeof(cufftComplex), ctx->stream));
  gather_zero_pad_tx_block_kernel<<<dim3(fft_threads, ctx->num_tx_antenna, blocks), threads, 0, ctx->stream>>>(p, ctx->d_tx_time);
  CHECK_CUFFT(cufftExecC2C(ctx->tx_plans[plan], ctx->d_tx_time, ctx->d_tx_freq, CUFFT_FORWARD));
  freq_multiply_accumulate_block_kernel<<<dim3(fft_threads, ctx->num_rx_antenna, blocks), threads, 0, ctx->stream>>>(
      p,
      ctx->d_tx_freq,
      ctx->d_rx_freq_accum);
  CHECK_CUFFT(cufftExecC2C(ctx->rx_plans[plan], ctx->d_rx_freq_accum, ctx->d_rx_time, CUFFT_INVERSE));
  scatter_add_block_kernel<<<dim3(fft_threads, ctx->num_rx_antenna, blocks), threads, 0, ctx->stream>>>(p,
                                                                                                        ctx->d_rx_time,
                                                                                                        ctx->d_rx_accum);
  extract_and_noise_block_kernel<<<dim3(blocks * GPU_FFT_SIZE / threads, ctx->num_rx_antenna), threads, 0, ctx->stream>>>(
      p,
      ctx->d_rx_accum,
      ctx->d_noise_table,
      ctx->noise_mask);
  CHECK_CUDA(cudaStreamEndCapture(ctx->stream, &graph));
  cudaGraphExec_t exec;
  CHECK_CUDA(cudaGraphInstantiateWithFlags(&exec, graph, 0));
  CHECK_CUDA(cudaGraphDestroy(graph));
  return exec;
}

// max_samples/GPU_MAX_NUM_BLOCKS stay sized for the architectural worst case (per-call sample
// count legitimately varies within one session, e.g. a short Msg3 grant vs. a full-slot PUSCH
// grant), but num_tx_antenna/num_rx_antenna are FIXED for the lifetime of a vrtsim connection --
// so size every buffer and cuFFT plan's batch dimension to the actual antenna counts instead of
// the fixed GPU_MAX_NUM_TX_ANT/GPU_MAX_NUM_RX_ANT=64 worst case. cuFFT bakes its batch count into
// the plan at creation time and always transforms the full batch on every cufftExecC2C() call, so
// leaving this at 64 meant every single call paid for transforming up to 64 antennas' worth of
// data even when e.g. only 4 were actually in use (16-32x wasted GPU work, independent of the
// real antenna count or channel content) -- this was the dominant cost, not the FFT math itself.
extern "C" void *cuda_channel_pipeline_init(int max_samples, int num_tx_antenna, int num_rx_antenna, int max_channel_length)
{
  int dev = 0;
  int pageable = 0;
  CHECK_CUDA(cudaDeviceGetAttribute(&pageable, cudaDevAttrPageableMemoryAccess, dev));
  // OAI_CUDA_CHANMOD_HOST_STAGING=1 forces the PCIe path, to test it on a system with pageable memory access.
  const char *force_staging = getenv("OAI_CUDA_CHANMOD_HOST_STAGING");
  const bool host_staging = !pageable || (force_staging && atoi(force_staging) == 1);
  if (host_staging) {
    int can_map = 0;
    CHECK_CUDA(cudaDeviceGetAttribute(&can_map, cudaDevAttrCanMapHostMemory, dev));
    if (!can_map)
      return NULL;
  }

  GpuContext *ctx = new GpuContext();
  ctx->host_staging = host_staging;
  CHECK_CUDA(cudaStreamCreate(&ctx->stream));

  AssertFatal(max_samples <= GPU_MAX_SAMPLES,
              "max_samples %d exceeds the fixed max %d the preallocated GPU buffers/plans support\n",
              max_samples,
              GPU_MAX_SAMPLES);
  AssertFatal(num_tx_antenna > 0 && num_tx_antenna <= GPU_MAX_NUM_TX_ANT,
              "num_tx_antenna %d exceeds the fixed max %d the preallocated GPU buffers/plans support\n",
              num_tx_antenna,
              GPU_MAX_NUM_TX_ANT);
  AssertFatal(num_rx_antenna > 0 && num_rx_antenna <= GPU_MAX_NUM_RX_ANT,
              "num_rx_antenna %d exceeds the fixed max %d the preallocated GPU buffers/plans support\n",
              num_rx_antenna,
              GPU_MAX_NUM_RX_ANT);
  AssertFatal(max_channel_length > 0 && max_channel_length < GPU_FFT_SIZE && max_channel_length <= GPU_MAX_CHANNEL_LENGTH,
              "max_channel_length %d must be in (0, min(%d, %d))\n",
              max_channel_length,
              GPU_FFT_SIZE,
              GPU_MAX_CHANNEL_LENGTH);

  ctx->num_tx_antenna = num_tx_antenna;
  ctx->num_rx_antenna = num_rx_antenna;
  ctx->max_channel_length = max_channel_length;
  int block_len_max = GPU_FFT_SIZE - max_channel_length + 1;
  ctx->num_blocks_max = ((max_samples + max_channel_length - 1) + block_len_max - 1) / block_len_max;
  ctx->accum_len_max = (ctx->num_blocks_max - 1) * block_len_max + GPU_FFT_SIZE;

  ctx->max_samples = max_samples;
  uint32_t noise_size = 1 << 16;
  while (noise_size < (uint64_t)max_samples * num_rx_antenna)
    noise_size <<= 1;
  ctx->noise_mask = noise_size - 1;
  ctx->noise_rng = (uint64_t)time(NULL) | 1;
  CHECK_CUDA(cudaMalloc(&ctx->d_noise_table, noise_size * sizeof(float2)));
  fill_noise_table_kernel<<<(noise_size + 255) / 256, 256, 0, ctx->stream>>>(ctx->d_noise_table, noise_size, ctx->noise_rng);
  CHECK_CUDA(cudaGetLastError());

  if (host_staging) {
    const size_t tx_stage = (size_t)num_tx_antenna * (max_samples + max_channel_length - 1);
    const size_t rx_stage = (size_t)num_rx_antenna * max_samples;
    CHECK_CUDA(cudaHostAlloc(&ctx->h_tx_stage, tx_stage * sizeof(c16_t), cudaHostAllocMapped));
    CHECK_CUDA(cudaHostAlloc(&ctx->h_rx_stage, rx_stage * sizeof(c16_t), cudaHostAllocMapped));
    CHECK_CUDA(cudaHostGetDevicePointer(&ctx->d_tx_stage, ctx->h_tx_stage, 0));
    CHECK_CUDA(cudaHostGetDevicePointer(&ctx->d_rx_stage, ctx->h_rx_stage, 0));
  }
  const size_t taps_needed = (size_t)num_tx_antenna * num_rx_antenna * max_channel_length;
  CHECK_CUDA(cudaMallocHost(&ctx->h_taps, taps_needed * sizeof(cf_t)));
  CHECK_CUDA(cudaMalloc(&ctx->d_taps, taps_needed * sizeof(cf_t)));

  const size_t tx_needed = (size_t)num_tx_antenna * ctx->num_blocks_max * GPU_FFT_SIZE;
  const size_t chan_needed = (size_t)num_tx_antenna * num_rx_antenna * GPU_FFT_SIZE;
  const size_t rx_needed = (size_t)num_rx_antenna * ctx->num_blocks_max * GPU_FFT_SIZE;
  const size_t rx_accum_needed = (size_t)num_rx_antenna * ctx->accum_len_max;

  CHECK_CUDA(cudaMalloc(&ctx->d_tx_time, tx_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMalloc(&ctx->d_tx_freq, tx_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMalloc(&ctx->d_chan_time, chan_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMalloc(&ctx->d_rx_freq_accum, rx_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMalloc(&ctx->d_rx_time, rx_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMalloc(&ctx->d_rx_accum, rx_accum_needed * sizeof(cufftComplex)));
  CHECK_CUDA(cudaMallocHost(&ctx->h_params, sizeof(CallParams)));
  CHECK_CUDA(cudaMalloc(&ctx->d_params, sizeof(CallParams)));

  // Plans and graphs are created once, for this session's actual (nb_tx, nb_rx): planning or capturing at call time
  // costs too many cycles.
  for (int blocks = GPU_MIN_FFT_BLOCKS;; blocks *= 2) {
    const int p = ctx->num_fft_plans++;
    ctx->fft_plan_blocks[p] = blocks < ctx->num_blocks_max ? blocks : ctx->num_blocks_max;
    CHECK_CUFFT(cufftPlan1d(&ctx->tx_plans[p], GPU_FFT_SIZE, CUFFT_C2C, num_tx_antenna * ctx->fft_plan_blocks[p]));
    CHECK_CUFFT(cufftPlan1d(&ctx->rx_plans[p], GPU_FFT_SIZE, CUFFT_C2C, num_rx_antenna * ctx->fft_plan_blocks[p]));
    cufftSetStream(ctx->tx_plans[p], ctx->stream);
    cufftSetStream(ctx->rx_plans[p], ctx->stream);
    ctx->graphs[p] = build_graph(ctx, p);
    if (ctx->fft_plan_blocks[p] == ctx->num_blocks_max)
      break;
  }
  CHECK_CUFFT(cufftPlan1d(&ctx->chan_plan, GPU_FFT_SIZE, CUFFT_C2C, num_tx_antenna * num_rx_antenna));
  cufftSetStream(ctx->chan_plan, ctx->stream);

  return (void *)ctx;
}

extern "C" void cuda_channel_pipeline_register_host(void *context_handle, void *ptr, size_t bytes)
{
  AssertFatal(context_handle, "No context handle provided\n");
  GpuContext *ctx = (GpuContext *)context_handle;
  if (!ctx->host_staging)
    return;
  AssertFatal(ctx->num_host_regions < GPU_MAX_HOST_REGIONS, "More than %d host regions\n", GPU_MAX_HOST_REGIONS);
  CHECK_CUDA(cudaHostRegister(ptr, bytes, cudaHostRegisterMapped));
  void *d;
  CHECK_CUDA(cudaHostGetDevicePointer(&d, ptr, 0));
  ctx->host_regions[ctx->num_host_regions++] = {(char *)ptr, (char *)d, bytes};
}

// Device address of n samples at h in a registered host region, or nullptr
static c16_t *registered_device_ptr(const GpuContext *ctx, c16_t *h, int n)
{
  for (int r = 0; r < ctx->num_host_regions; r++) {
    const char *start = ctx->host_regions[r].h;
    if ((char *)h >= start && (char *)(h + n) <= start + ctx->host_regions[r].bytes)
      return (c16_t *)(ctx->host_regions[r].d + ((char *)h - start));
  }
  return nullptr;
}

extern "C" void cuda_channel_pipeline_shutdown(void *context_handle)
{
  if (context_handle == nullptr) {
    return;
  }
  GpuContext *ctx = (GpuContext *)context_handle;
  for (int p = 0; p < ctx->num_fft_plans; p++) {
    cudaGraphExecDestroy(ctx->graphs[p]);
    cufftDestroy(ctx->tx_plans[p]);
    cufftDestroy(ctx->rx_plans[p]);
  }
  cufftDestroy(ctx->chan_plan);
  cudaFreeHost(ctx->h_params);
  cudaFree(ctx->d_params);
  cudaFree(ctx->d_tx_time);
  cudaFree(ctx->d_tx_freq);
  cudaFree(ctx->d_chan_time);
  cudaFree(ctx->d_rx_freq_accum);
  cudaFree(ctx->d_rx_time);
  cudaFree(ctx->d_rx_accum);
  cudaFree(ctx->d_noise_table);
  cudaFreeHost(ctx->h_taps);
  cudaFree(ctx->d_taps);
  if (ctx->host_staging) {
    cudaFreeHost(ctx->h_tx_stage);
    cudaFreeHost(ctx->h_rx_stage);
  }
  for (int r = 0; r < ctx->num_host_regions; r++)
    cudaHostUnregister(ctx->host_regions[r].h);
  CHECK_CUDA(cudaStreamDestroy(ctx->stream));
  delete ctx;
}

extern "C" cuda_channel_pipeline_channel_t *cuda_channel_pipeline_channel_init(void *context_handle)
{
  AssertFatal(context_handle, "No context handle provided\n");
  const GpuContext *ctx = (const GpuContext *)context_handle;
  cuda_channel_pipeline_channel_t *ch = new cuda_channel_pipeline_channel_t();
  // chan_plan transforms the whole batch of the context
  CHECK_CUDA(cudaMalloc(&ch->d_chan_freq, (size_t)ctx->num_tx_antenna * ctx->num_rx_antenna * GPU_FFT_SIZE * sizeof(cufftComplex)));
  return ch;
}

extern "C" void cuda_channel_pipeline_channel_set(void *context_handle,
                                                  cuda_channel_pipeline_channel_t *ch,
                                                  const cf_t **channel,
                                                  int nb_tx,
                                                  int nb_rx,
                                                  int channel_length)
{
  AssertFatal(context_handle, "No context handle provided\n");
  AssertFatal(channel, "No channel provided\n");
  GpuContext *ctx = (GpuContext *)context_handle;
  AssertFatal(nb_tx > 0 && nb_tx <= ctx->num_tx_antenna,
              "nb_tx %d exceeds the %d this session's GPU plans were sized for\n",
              nb_tx,
              ctx->num_tx_antenna);
  AssertFatal(nb_rx > 0 && nb_rx <= ctx->num_rx_antenna,
              "nb_rx %d exceeds the %d this session's GPU plans were sized for\n",
              nb_rx,
              ctx->num_rx_antenna);
  AssertFatal(nb_tx * nb_rx <= GPU_MAX_NUM_LINKS,
              "nb_tx * nb_rx (%d) exceeds the fixed max total channel links %d\n",
              nb_tx * nb_rx,
              GPU_MAX_NUM_LINKS);
  AssertFatal(channel_length > 0 && channel_length <= ctx->max_channel_length,
              "channel_length %d exceeds the %d this session's GPU plans were sized for\n",
              channel_length,
              ctx->max_channel_length);
  ch->nb_tx = nb_tx;
  ch->nb_rx = nb_rx;
  ch->channel_length = channel_length;

  nvtxRangePushA("cuda_channel_pipeline_channel_set");
  // The taps and their pointer array are in pageable host memory, which a PCIe GPU cannot read
  const int links = nb_tx * nb_rx;
  for (int l = 0; l < links; l++)
    memcpy(ctx->h_taps + (size_t)l * channel_length, channel[l], channel_length * sizeof(cf_t));
  CHECK_CUDA(cudaMemcpyAsync(ctx->d_taps,
                             ctx->h_taps,
                             (size_t)links * channel_length * sizeof(cf_t),
                             cudaMemcpyHostToDevice,
                             ctx->stream));
  const int threads = 256;
  dim3 chanBlocks((GPU_FFT_SIZE + threads - 1) / threads, links);
  gather_zero_pad_channel_kernel<<<chanBlocks, threads, 0, ctx->stream>>>(ctx->d_taps, channel_length, ctx->d_chan_time);
  CHECK_CUFFT(cufftExecC2C(ctx->chan_plan, ctx->d_chan_time, ch->d_chan_freq, CUFFT_FORWARD));
  CHECK_CUDA(cudaStreamSynchronize(ctx->stream));
  nvtxRangePop();
}

extern "C" void cuda_channel_pipeline_channel_free(cuda_channel_pipeline_channel_t *ch)
{
  if (!ch)
    return;
  cudaFree(ch->d_chan_freq);
  delete ch;
}

extern "C" void cuda_channel_pipeline_multi(void *context_handle,
                                            const cuda_channel_pipeline_channel_t *const *channels,
                                            int num_channels,
                                            const c16_t **tx_sig0,
                                            const c16_t **tx_sig1,
                                            int num_samples_tx_sig0,
                                            c16_t **rx_sig0,
                                            c16_t **rx_sig1,
                                            int num_samples_rx_sig0,
                                            int num_samples,
                                            float noise_power)
{
  nvtxRangePushA("cuda_channel_pipeline");
  AssertFatal(context_handle, "No context handle provided\n");
  AssertFatal(channels && num_channels > 0, "No channel provided\n");
  GpuContext *ctx = (GpuContext *)context_handle;
  const int nb_tx = channels[0]->nb_tx;
  int nb_rx = 0;
  int channel_length = 0;
  for (int c = 0; c < num_channels; c++) {
    AssertFatal(channels[c]->nb_tx > 0, "Channel %d taps not set\n", c);
    AssertFatal(channels[c]->nb_tx == nb_tx, "Channel %d has %d TX antennas, channel 0 has %d\n", c, channels[c]->nb_tx, nb_tx);
    nb_rx += channels[c]->nb_rx;
    if (channels[c]->channel_length > channel_length)
      channel_length = channels[c]->channel_length;
  }
  AssertFatal(nb_rx <= ctx->num_rx_antenna,
              "%d RX antennas exceed the %d this session's GPU plans were sized for\n",
              nb_rx,
              ctx->num_rx_antenna);
  AssertFatal(tx_sig0, "No tx_sig0 provided\n");
  AssertFatal(num_samples_tx_sig0 == (num_samples + channel_length - 1) || tx_sig1, "No tx_sig1 provided\n");
  AssertFatal(rx_sig0, "No rx_sig0 provided\n");
  AssertFatal(num_samples_rx_sig0 == num_samples || rx_sig1, "No rx_sig1 provided\n");
  AssertFatal(num_samples > 0 && num_samples <= ctx->max_samples,
              "num_samples %d exceeds the max_samples %d of this context\n",
              num_samples,
              ctx->max_samples);

  int x_len = num_samples + channel_length - 1;
  int window_offset = channel_length - 1;

  // Per-block signal length: chosen so block_len + channel_length - 1 == GPU_FFT_SIZE exactly,
  // i.e. the whole 256-point IFFT result is the true linear convolution of that block - no
  // circular-convolution aliasing and no wasted zero-padding beyond what channel_length requires.
  // A shorter channel of the call is the same channel with zero taps up to channel_length.
  int block_len = GPU_FFT_SIZE - channel_length + 1;
  int num_blocks = (x_len + block_len - 1) / block_len;
  int accum_len = (num_blocks - 1) * block_len + GPU_FFT_SIZE;
  AssertFatal(num_blocks <= ctx->num_blocks_max,
              "num_blocks %d exceeds the %d this session's GPU plans were sized for\n",
              num_blocks,
              ctx->num_blocks_max);
  AssertFatal(accum_len <= ctx->accum_len_max,
              "accum_len %d exceeds the %d this session's GPU plans were sized for\n",
              accum_len,
              ctx->accum_len_max);

  CallParams *p = ctx->h_params;
  bool rx_direct = false;
  if (ctx->host_staging) {
    const int tx_stride = ctx->max_samples + ctx->max_channel_length - 1;
    for (int i = 0; i < nb_tx; i++) {
      c16_t *stage = ctx->h_tx_stage + (size_t)i * tx_stride;
      const int n0 = num_samples_tx_sig0 < x_len ? num_samples_tx_sig0 : x_len;
      memcpy(stage, tx_sig0[i], n0 * sizeof(c16_t));
      if (n0 < x_len)
        memcpy(stage + n0, tx_sig1[i], (x_len - n0) * sizeof(c16_t));
      p->tx_sig0[i] = ctx->d_tx_stage + (size_t)i * tx_stride;
      p->tx_sig1[i] = nullptr;
    }
    p->num_samples_tx_sig0 = x_len;
    // The GPU writes the RX output directly if all of it is in registered host memory, else into the staging buffer
    const int n0 = num_samples_rx_sig0 < num_samples ? num_samples_rx_sig0 : num_samples;
    rx_direct = true;
    for (int i = 0; i < nb_rx && rx_direct; i++) {
      p->rx_sig0[i] = registered_device_ptr(ctx, rx_sig0[i], n0);
      p->rx_sig1[i] = n0 < num_samples ? registered_device_ptr(ctx, rx_sig1[i], num_samples - n0) : nullptr;
      rx_direct = p->rx_sig0[i] && (n0 == num_samples || p->rx_sig1[i]);
    }
    if (rx_direct) {
      p->num_samples_rx_sig0 = n0;
    } else {
      for (int i = 0; i < nb_rx; i++) {
        p->rx_sig0[i] = ctx->d_rx_stage + (size_t)i * ctx->max_samples;
        p->rx_sig1[i] = nullptr;
      }
      p->num_samples_rx_sig0 = num_samples;
    }
  } else {
    for (int i = 0; i < nb_tx; i++) {
      p->tx_sig0[i] = tx_sig0[i];
      p->tx_sig1[i] = tx_sig1 ? tx_sig1[i] : nullptr;
    }
    for (int i = 0; i < nb_rx; i++) {
      p->rx_sig0[i] = rx_sig0[i];
      p->rx_sig1[i] = rx_sig1 ? rx_sig1[i] : nullptr;
    }
    p->num_samples_tx_sig0 = num_samples_tx_sig0;
    p->num_samples_rx_sig0 = num_samples_rx_sig0;
  }
  for (int c = 0, rx = 0; c < num_channels; c++)
    for (int r = 0; r < channels[c]->nb_rx; r++)
      p->chan_freq_rx[rx++] = channels[c]->d_chan_freq + (size_t)r * nb_tx * GPU_FFT_SIZE;
  ctx->noise_rng ^= ctx->noise_rng << 13;
  ctx->noise_rng ^= ctx->noise_rng >> 7;
  ctx->noise_rng ^= ctx->noise_rng << 17;
  p->noise_offset = (uint32_t)ctx->noise_rng;
  p->nb_tx = nb_tx;
  p->nb_rx = nb_rx;
  p->num_samples = num_samples;
  p->x_len = x_len;
  p->window_offset = window_offset;
  p->block_len = block_len;
  p->num_blocks = num_blocks;
  p->accum_len = accum_len;
  p->noise_power = noise_power;

  int plan = 0;
  while (ctx->fft_plan_blocks[plan] < num_blocks)
    plan++;

  nvtxRangePushA("graph_launch");
  CHECK_CUDA(cudaGraphLaunch(ctx->graphs[plan], ctx->stream));
  nvtxRangePop();

  nvtxRangePushA("stream_synchronize");
  CHECK_CUDA(cudaStreamSynchronize(ctx->stream));
  nvtxRangePop();

  if (ctx->host_staging && !rx_direct) {
    for (int i = 0; i < nb_rx; i++) {
      const c16_t *stage = ctx->h_rx_stage + (size_t)i * ctx->max_samples;
      const int n0 = num_samples_rx_sig0 < num_samples ? num_samples_rx_sig0 : num_samples;
      memcpy(rx_sig0[i], stage, n0 * sizeof(c16_t));
      if (n0 < num_samples)
        memcpy(rx_sig1[i], stage + n0, (num_samples - n0) * sizeof(c16_t));
    }
  }

  nvtxRangePop(); // cuda_channel_pipeline
}

extern "C" void cuda_channel_pipeline(void *context_handle,
                                      const cuda_channel_pipeline_channel_t *channel,
                                      const c16_t **tx_sig0,
                                      const c16_t **tx_sig1,
                                      int num_samples_tx_sig0,
                                      c16_t **rx_sig0,
                                      c16_t **rx_sig1,
                                      int num_samples_rx_sig0,
                                      int num_samples,
                                      float noise_power)
{
  AssertFatal(channel, "No channel provided\n");
  cuda_channel_pipeline_multi(context_handle,
                              &channel,
                              1,
                              tx_sig0,
                              tx_sig1,
                              num_samples_tx_sig0,
                              rx_sig0,
                              rx_sig1,
                              num_samples_rx_sig0,
                              num_samples,
                              noise_power);
}
