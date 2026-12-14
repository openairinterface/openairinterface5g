/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <time.h>
#include <getopt.h>
#include "oai_cuda.h"
#include "common/config/config_userapi.h"
#include <memory>
#include <string>
#include "benchmark/benchmark.h"
#include "test_channel_pipeline_tools.h"
#include "channel_pipeline.h"
extern "C" {
#include "openair1/SIMULATION/TOOLS/sim.h"
}
configmodule_interface_t *uniqCfg = NULL;

#define MAX_SAMPLE_LENGTH (65536)

#ifdef CHANNEL_SIM_CUDA
static void BM_channel_convolution_gpu(benchmark::State &state)
{
  int nb_rx = state.range(0);
  int nb_tx = state.range(1);
  int num_samples = state.range(2);
  int channel_length = state.range(3);

  // nb_tx=64 and nb_rx>4 are outside the currently supported GPU pipeline configuration;
  // Support all lesser link level configs and skip unsupported configs
  if (nb_tx * nb_rx > (64 * 4)) {
    state.SkipWithMessage("nb_tx=64 with nb_rx > 4  is not currently supported");
    return;
  }
  // Skip any configs where RX is larger than TX as this is not a realistic case
  if (nb_tx < nb_rx) {
    state.SkipWithMessage("No configs where RX antenna count is > TX antenna count");
    return;
  }

  size_t num_input_samples = num_samples + channel_length - 1;
  std::vector<c16_t *> input(nb_tx);
  for (int i = 0; i < nb_tx; ++i) {
    input[i] = new c16_t[num_input_samples];
  }

  std::vector<c16_t *> output(nb_rx);
  for (int i = 0; i < nb_rx; ++i) {
    output[i] = new c16_t[num_samples];
  }

  std::vector<cf_t *> channel(nb_rx * nb_tx);
  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    channel[i] = new cf_t[channel_length];
  }

  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    generate_random_signal_float(channel[i], channel_length);
  }

  void *gpu_context = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, nb_rx, channel_length);
  cuda_channel_pipeline_channel_t *gpu_channel = cuda_channel_pipeline_channel_init(gpu_context);
  cuda_channel_pipeline_channel_set(gpu_context, gpu_channel, (const cf_t **)channel.data(), nb_tx, nb_rx, channel_length);

  for (int aatx = 0; aatx < nb_tx; aatx++) {
    generate_random_signal(input[aatx], num_input_samples);
  }

  size_t total_samples = 0;
  for (auto _ : state) {
    cuda_channel_pipeline(gpu_context,
                          gpu_channel,
                          (const c16_t **)input.data(),
                          nullptr,
                          num_input_samples,
                          output.data(),
                          nullptr,
                          num_samples,
                          num_samples,
                          0.0f);
    total_samples += num_samples;
  }
  state.counters["MSPS"] = benchmark::Counter(total_samples / 1000000.f, benchmark::Counter::kIsRate);

  cuda_channel_pipeline_channel_free(gpu_channel);
  cuda_channel_pipeline_shutdown(gpu_context);
}

// One call as vrtsim makes it: context sized for 1 ms at 61.44 Msps, TX split into history and new samples,
// same taps on every call (the CIR changes about once per second).
static void BM_channel_pipeline_gpu_vrtsim(benchmark::State &state)
{
  const int nb_tx = state.range(0);
  const int nb_rx = state.range(1);
  const int num_samples = state.range(2);
  const int channel_length = state.range(3);
  const float noise_power = state.range(4);
  const bool register_rx = state.range(5);
  const int hist = channel_length - 1;

  std::vector<std::vector<c16_t>> tx0(nb_tx, std::vector<c16_t>(hist)), tx1(nb_tx, std::vector<c16_t>(num_samples));
  std::vector<const c16_t *> tx0_p(nb_tx), tx1_p(nb_tx);
  for (int a = 0; a < nb_tx; a++) {
    generate_random_signal(tx0[a].data(), hist);
    generate_random_signal(tx1[a].data(), num_samples);
    tx0_p[a] = tx0[a].data();
    tx1_p[a] = tx1[a].data();
  }
  // One buffer for all RX antennas, as the shm ring of vrtsim
  std::vector<c16_t> out(nb_rx * num_samples);
  std::vector<c16_t *> out_p(nb_rx);
  for (int r = 0; r < nb_rx; r++)
    out_p[r] = &out[r * num_samples];
  std::vector<std::vector<cf_t>> taps(nb_tx * nb_rx, std::vector<cf_t>(channel_length));
  std::vector<const cf_t *> chan_p(nb_tx * nb_rx);
  for (int l = 0; l < nb_tx * nb_rx; l++) {
    generate_random_signal_float(taps[l].data(), channel_length);
    chan_p[l] = taps[l].data();
  }

  void *gpu_context = cuda_channel_pipeline_init(61440, nb_tx, nb_rx, channel_length);
  if (register_rx)
    cuda_channel_pipeline_register_host(gpu_context, out.data(), out.size() * sizeof(c16_t));
  cuda_channel_pipeline_channel_t *gpu_channel = cuda_channel_pipeline_channel_init(gpu_context);
  cuda_channel_pipeline_channel_set(gpu_context, gpu_channel, chan_p.data(), nb_tx, nb_rx, channel_length);
  for (auto _ : state) {
    cuda_channel_pipeline(gpu_context,
                          gpu_channel,
                          tx0_p.data(),
                          tx1_p.data(),
                          hist,
                          out_p.data(),
                          nullptr,
                          num_samples,
                          num_samples,
                          noise_power);
  }
  cuda_channel_pipeline_channel_free(gpu_channel);
  cuda_channel_pipeline_shutdown(gpu_context);
}

// The vrtsim server with several UEs: the same TX signal through one channel per UE. batched = 0 makes one call per UE,
// batched = 1 one call for all UEs.
static void BM_channel_pipeline_gpu_multi_ue(benchmark::State &state)
{
  const int nb_tx = state.range(0);
  const int ue_rx = state.range(1);
  const int num_ues = state.range(2);
  const int num_samples = state.range(3);
  const bool batched = state.range(4);
  const int channel_length = 8;
  const int hist = channel_length - 1;
  const int total_rx = ue_rx * num_ues;

  std::vector<std::vector<c16_t>> tx0(nb_tx, std::vector<c16_t>(hist)), tx1(nb_tx, std::vector<c16_t>(num_samples));
  std::vector<const c16_t *> tx0_p(nb_tx), tx1_p(nb_tx);
  for (int a = 0; a < nb_tx; a++) {
    generate_random_signal(tx0[a].data(), hist);
    generate_random_signal(tx1[a].data(), num_samples);
    tx0_p[a] = tx0[a].data();
    tx1_p[a] = tx1[a].data();
  }
  std::vector<std::vector<c16_t>> out(total_rx, std::vector<c16_t>(num_samples));
  std::vector<c16_t *> out_p(total_rx);
  for (int r = 0; r < total_rx; r++)
    out_p[r] = out[r].data();
  std::vector<std::vector<cf_t>> taps(nb_tx * ue_rx, std::vector<cf_t>(channel_length));
  std::vector<const cf_t *> chan_p(nb_tx * ue_rx);
  for (int l = 0; l < nb_tx * ue_rx; l++) {
    generate_random_signal_float(taps[l].data(), channel_length);
    chan_p[l] = taps[l].data();
  }

  // A batched call needs the RX antennas of all UEs in one context
  void *gpu_context = cuda_channel_pipeline_init(61440, nb_tx, batched ? total_rx : ue_rx, channel_length);
  std::vector<cuda_channel_pipeline_channel_t *> chan(num_ues);
  for (int u = 0; u < num_ues; u++) {
    chan[u] = cuda_channel_pipeline_channel_init(gpu_context);
    cuda_channel_pipeline_channel_set(gpu_context, chan[u], chan_p.data(), nb_tx, ue_rx, channel_length);
  }
  for (auto _ : state) {
    if (batched) {
      cuda_channel_pipeline_multi(gpu_context,
                                  chan.data(),
                                  num_ues,
                                  tx0_p.data(),
                                  tx1_p.data(),
                                  hist,
                                  out_p.data(),
                                  nullptr,
                                  num_samples,
                                  num_samples,
                                  0.0f);
    } else {
      for (int u = 0; u < num_ues; u++)
        cuda_channel_pipeline(gpu_context,
                              chan[u],
                              tx0_p.data(),
                              tx1_p.data(),
                              hist,
                              &out_p[u * ue_rx],
                              nullptr,
                              num_samples,
                              num_samples,
                              0.0f);
    }
  }
  for (int u = 0; u < num_ues; u++)
    cuda_channel_pipeline_channel_free(chan[u]);
  cuda_channel_pipeline_shutdown(gpu_context);
}

#endif

static void BM_channel_convolution_cpu(benchmark::State &state)
{
  int nb_rx = state.range(0);
  int nb_tx = state.range(1);
  int num_samples = state.range(2);
  int channel_length = state.range(3);

  size_t num_input_samples = num_samples + channel_length - 1;
  std::vector<c16_t *> input(nb_tx);
  for (int i = 0; i < nb_tx; ++i) {
    input[i] = new c16_t[num_input_samples];
  }

  std::vector<c16_t *> output(nb_rx);
  for (int i = 0; i < nb_rx; ++i) {
    output[i] = new c16_t[num_samples];
  }

  std::vector<cf_t *> channel(nb_rx * nb_tx);
  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    channel[i] = new cf_t[channel_length];
  }

  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    generate_random_signal_float(channel[i], channel_length);
  }
  for (int aatx = 0; aatx < nb_tx; aatx++) {
    generate_random_signal(input[aatx], num_input_samples);
  }

  size_t total_samples = 0;
  for (auto _ : state) {
    channel_convolution_cpu((const cf_t **)channel.data(),
                            (const c16_t **)input.data(),
                            nullptr,
                            num_input_samples,
                            output.data(),
                            nullptr,
                            num_samples,
                            num_samples,
                            channel_length,
                            nb_tx,
                            nb_rx);
    total_samples += num_samples;
  }
  state.counters["MSPS"] = benchmark::Counter(total_samples / 1000000.0f, benchmark::Counter::kIsRate);

  for (int i = 0; i < nb_tx; ++i)
    delete[] input[i];
  for (int i = 0; i < nb_rx * nb_tx; ++i)
    delete[] channel[i];
  for (int i = 0; i < nb_rx; ++i) {
    delete[] output[i];
  }
}

static void BM_channel_convolution_tpool(benchmark::State &state)
{
  auto method = (channel_pipeline_method_t)state.range(0);
  int nb_rx = state.range(1);
  int nb_tx = state.range(2);
  int num_samples = state.range(3);
  int channel_length = state.range(4);
  channel_pipeline_t *pipeline = channel_pipeline_init(0.0f);
  channel_pipeline_set_method(pipeline, method);
  state.SetLabel(method == CHANNEL_PIPELINE_METHOD_FFT ? "fft" : method == CHANNEL_PIPELINE_METHOD_DIRECT ? "direct" : "auto");

  size_t num_input_samples = num_samples + channel_length - 1;
  std::vector<c16_t *> input(nb_tx);
  for (int i = 0; i < nb_tx; ++i) {
    input[i] = new c16_t[num_input_samples];
  }

  std::vector<c16_t *> output(nb_rx);
  for (int i = 0; i < nb_rx; ++i) {
    output[i] = new c16_t[num_samples];
  }

  std::vector<cf_t *> channel(nb_rx * nb_tx);
  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    channel[i] = new cf_t[channel_length];
  }

  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    generate_random_signal_float(channel[i], channel_length);
  }
  for (int aatx = 0; aatx < nb_tx; aatx++) {
    generate_random_signal(input[aatx], num_input_samples);
  }

  void *tpool = init_tpool(16);
  channel_pipeline_channel_t *pc = channel_pipeline_channel_init();
  channel_pipeline_channel_set(pc, (const cf_t **)channel.data(), nb_tx, nb_rx, channel_length);

  size_t total_samples = 0;
  for (auto _ : state) {
    channel_pipeline(pipeline,
                     tpool,
                     pc,
                     (const c16_t **)input.data(),
                     nullptr,
                     num_input_samples,
                     output.data(),
                     nullptr,
                     num_samples,
                     num_samples,
                     0.0f);
    total_samples += num_samples;
  }
  state.counters["MSPS"] = benchmark::Counter(total_samples / 1000000.f, benchmark::Counter::kIsRate);

  channel_pipeline_channel_free(pc);
  channel_pipeline_shutdown(pipeline);

  destroy_tpool(tpool);

  for (int i = 0; i < nb_tx; ++i)
    delete[] input[i];
  for (int i = 0; i < nb_rx * nb_tx; ++i)
    delete[] channel[i];
  for (int i = 0; i < nb_rx; ++i) {
    delete[] output[i];
  }
}

#ifdef CHANNEL_SIM_CUDA
BENCHMARK(BM_channel_convolution_gpu)
    ->ArgsProduct({
        {1, 2, 4, 8, 16, 64}, // nb_rx
        {1, 2, 4, 8, 16, 64}, // nb_tx
        {1024, 2048, 30720}, // num_samples
        {8, 16, 32, 64}, // channel_length
    })
    ->Iterations(50);

// {nb_tx, nb_rx, num_samples, channel_length, noise_power, register_rx}: O-RU DL and UE UL calls for 4 and 8 O-RU
// antennas, 4 UE antennas, without and with noise. register_rx 1: output in registered host memory (PCIe path only).
BENCHMARK(BM_channel_pipeline_gpu_vrtsim)
    ->ArgsProduct({{4}, {4}, {4096, 30720}, {8}, {0, 10}, {0, 1}})
    ->Args({8, 4, 4096, 8, 0, 0})
    ->Args({4, 8, 30720, 8, 0, 0})
    ->Args({4, 8, 30720, 8, 0, 1})
    ->UseRealTime()
    ->MinTime(2.0);

// {nb_tx, RX antennas per UE, num_ues, num_samples, batched}: gNB DL to 1-8 UEs of 2 antennas, one symbol and one slot
BENCHMARK(BM_channel_pipeline_gpu_multi_ue)
    ->ArgsProduct({{4}, {2}, {1, 2, 4, 8}, {4096, 30720}, {0, 1}})
    ->UseRealTime()
    ->MinTime(2.0);

#endif

BENCHMARK(BM_channel_convolution_cpu)
    ->ArgsProduct({
        {1, 2, 4}, // nb_rx
        {1, 2, 4}, // nb_tx
        {1024, 2048, 30720}, // num_samples
        {8, 16, 32, 64}, // channel_length
    })
    ->Iterations(10);

BENCHMARK(BM_channel_convolution_tpool)
    ->ArgsProduct({
        {CHANNEL_PIPELINE_METHOD_AUTO, CHANNEL_PIPELINE_METHOD_DIRECT, CHANNEL_PIPELINE_METHOD_FFT},
        {1, 2, 4}, // nb_rx
        {1, 2, 4}, // nb_tx
        {1024, 2048, 30720, 61440}, // num_samples
        {8, 16, 32, 64, 128}, // channel_length
    })
    ->UseRealTime()
    ->MinTime(0.1);

// 8x2 (rx x tx)
BENCHMARK(BM_channel_convolution_tpool)
    ->ArgsProduct({
        {CHANNEL_PIPELINE_METHOD_AUTO, CHANNEL_PIPELINE_METHOD_DIRECT, CHANNEL_PIPELINE_METHOD_FFT},
        {8}, // nb_rx
        {2}, // nb_tx
        {1024, 2048, 30720, 61440}, // num_samples
        {8, 16, 32, 64, 128}, // channel_length
    })
    ->UseRealTime()
    ->MinTime(0.1);

// 2x8 (rx x tx)
BENCHMARK(BM_channel_convolution_tpool)
    ->ArgsProduct({
        {CHANNEL_PIPELINE_METHOD_AUTO, CHANNEL_PIPELINE_METHOD_DIRECT, CHANNEL_PIPELINE_METHOD_FFT},
        {2}, // nb_rx
        {8}, // nb_tx
        {1024, 2048, 30720, 61440}, // num_samples
        {8, 16, 32, 64, 128}, // channel_length
    })
    ->UseRealTime()
    ->MinTime(0.1);

int main(int argc, char **argv)
{
  logInit();
  randominit();
  benchmark::Initialize(&argc, argv);
  benchmark::RunSpecifiedBenchmarks();
  return 0;
}
