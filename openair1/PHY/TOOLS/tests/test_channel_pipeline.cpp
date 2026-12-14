/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <gtest/gtest.h>
#include <vector>
#include <tuple>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <sstream>
#include <utility>
#include "oai_cuda.h"
#include "test_channel_pipeline_tools.h"
#include "channel_pipeline.h"

#define MAX_SAMPLE_LENGTH (65536)

extern "C" {
#include "openair1/SIMULATION/TOOLS/sim.h"
}
configmodule_interface_t *uniqCfg = NULL;

// Taps scaled as K/sqrt(nb_tx * channel_length) so the output std stays ~2800 regardless of the
// antenna/tap count (see accuracy_test_gpu_optimized_pipeline.cpp): far from int16 saturation, so
// the comparison checks the convolution rather than clipping.
static void generate_scaled_taps(cf_t *sig, int channel_length, int nb_tx)
{
  const float max_tap_mag = 6.0f / std::sqrt((float)nb_tx * (float)channel_length);
  for (int i = 0; i < channel_length; i++) {
    sig[i].r = (((rand() % 2000) - 1000) / 1000.0f) * max_tap_mag;
    sig[i].i = (((rand() % 2000) - 1000) / 1000.0f) * max_tap_mag;
  }
}

#ifdef CHANNEL_SIM_CUDA
class ChannelConvolutionTest : public ::testing::TestWithParam<std::tuple<int, int, int>> {
 protected:
  void SetUp() override
  {
    const int nb_rx = std::get<0>(GetParam());
    const int nb_tx = std::get<1>(GetParam());
    const int channel_length = 16;
    gpu_context = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, nb_rx, channel_length);
    tpool = init_tpool(8);
    pipeline = channel_pipeline_init(0.0f);
  }

  void TearDown() override
  {
    cuda_channel_pipeline_shutdown(gpu_context);
    destroy_tpool(tpool);
    channel_pipeline_shutdown(pipeline);
  }

  void *gpu_context = nullptr;
  void *tpool = nullptr;
  channel_pipeline_t *pipeline = nullptr;
};

TEST_P(ChannelConvolutionTest, CompareCpuGpu)
{
  int nb_rx = std::get<0>(GetParam());
  int nb_tx = std::get<1>(GetParam());
  int num_samples = std::get<2>(GetParam());
  int channel_length = 16;

  // nb_tx=64 and nb_rx>4 are outside the currently supported GPU pipeline configuration;
  // Support all lesser link level configs and skip unsupported configs
  if (nb_tx * nb_rx > (64 * 4)) {
    GTEST_SKIP() << "nb_tx=64 with nb_rx > 4  is not currently supported";
  }
  // Skip any configs where RX is larger than TX as this is not a realistic case
  if (nb_tx < nb_rx) {
    GTEST_SKIP() << "No configs where RX antenna count is > TX antenna count";
  }

  // The input buffer must be padded at the beginning to handle the convolution history.
  size_t num_input_samples = num_samples + channel_length - 1;

  std::vector<c16_t *> input(nb_tx);
  for (int i = 0; i < nb_tx; ++i) {
    input[i] = new c16_t[num_input_samples];
    generate_random_signal(input[i], num_input_samples);
  }

  std::vector<cf_t *> channel(nb_rx * nb_tx);
  for (int i = 0; i < nb_rx * nb_tx; ++i) {
    channel[i] = new cf_t[channel_length];
    generate_scaled_taps(channel[i], channel_length, nb_tx);
  }

  std::vector<c16_t *> output_cpu(nb_rx);
  std::vector<c16_t *> output_gpu(nb_rx);
  for (int i = 0; i < nb_rx; ++i) {
    output_cpu[i] = new c16_t[num_samples];
    output_gpu[i] = new c16_t[num_samples];
    memset(output_cpu[i], 0, num_samples * sizeof(c16_t));
    memset(output_gpu[i], 0, num_samples * sizeof(c16_t));
  }

  // Run CPU implementation
  channel_convolution_cpu((const cf_t **)channel.data(),
                          (const c16_t **)input.data(),
                          nullptr,
                          num_input_samples,
                          output_cpu.data(),
                          nullptr,
                          num_samples,
                          num_samples,
                          channel_length,
                          nb_tx,
                          nb_rx);

  // Run GPU implementation
  cuda_channel_pipeline_channel_t *gpu_channel = cuda_channel_pipeline_channel_init(gpu_context);
  cuda_channel_pipeline_channel_set(gpu_context, gpu_channel, (const cf_t **)channel.data(), nb_tx, nb_rx, channel_length);
  cuda_channel_pipeline(gpu_context,
                        gpu_channel,
                        (const c16_t **)input.data(),
                        nullptr,
                        num_input_samples,
                        output_gpu.data(),
                        nullptr,
                        num_samples,
                        num_samples,
                        0.0f);
  cuda_channel_pipeline_channel_free(gpu_channel);

  // Compare results - increase LSbit limit to 3 as GPU does frequency processing and CPU does time processing
  for (int r = 0; r < nb_rx; ++r) {
    for (int i = 0; i < num_samples; ++i) {
      EXPECT_LE(std::abs(output_cpu[r][i].r - output_gpu[r][i].r), 7) << "Real part mismatch at rx=" << r << " sample=" << i;
      EXPECT_LE(std::abs(output_cpu[r][i].i - output_gpu[r][i].i), 7) << "Imag part mismatch at rx=" << r << " sample=" << i;
    }
  }

  // Cleanup
  for (int i = 0; i < nb_tx; ++i)
    delete[] input[i];
  for (int i = 0; i < nb_rx * nb_tx; ++i)
    delete[] channel[i];
  for (int i = 0; i < nb_rx; ++i) {
    delete[] output_cpu[i];
    delete[] output_gpu[i];
  }
}

INSTANTIATE_TEST_SUITE_P(ChannelConvolutionTests,
                         ChannelConvolutionTest,
                         ::testing::Combine(::testing::Values(1, 2, 4),
                                            ::testing::Values(1, 2, 4),
                                            ::testing::Values(100, 1024, 6000, MAX_SAMPLE_LENGTH)),
                         [](const ::testing::TestParamInfo<ChannelConvolutionTest::ParamType> &info) {
                           int rx = std::get<0>(info.param);
                           int tx = std::get<1>(info.param);
                           int samples = std::get<2>(info.param);
                           std::ostringstream name;
                           name << "Rx" << rx << "_Tx" << tx << "_Samples" << samples;
                           return name.str();
                         });
// Calls like vrtsim makes them on one context: TX split into history (tx_sig0) and new samples (tx_sig1), new
// buffer addresses and a different sample count on most calls, two channels used in turn, one of them set again with new
// taps. Every call must match the CPU reference.
TEST(ChannelPipelineGpuSequence, EveryCallMatchesCpu)
{
  const int channel_length = 16;
  const int hist = channel_length - 1;
  const int num_calls = 80;
  const int shapes[][2] = {{4, 4}, {8, 4}, {4, 8}}; // {nb_tx, nb_rx}
  for (auto &shape : shapes) {
    const int nb_tx = shape[0];
    const int nb_rx = shape[1];
    const int links = nb_tx * nb_rx;
    void *ctx = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, nb_rx, channel_length);
    ASSERT_NE(ctx, nullptr);

    std::vector<cf_t> taps[2];
    std::vector<cf_t *> chan[2];
    // Taps in [-0.25, 0.25] and inputs in [-250, 250]: the sum over 8 TX x 16 taps stays inside int16, so the test
    // compares the convolution, not how each side wraps an overflow.
    auto fill_taps = [&](int set) {
      for (int l = 0; l < links; l++) {
        generate_random_signal_float(chan[set][l], channel_length);
        for (int j = 0; j < channel_length; j++) {
          chan[set][l][j].r *= 0.00025;
          chan[set][l][j].i *= 0.00025;
        }
      }
    };
    // One GPU channel per tap set, set again only when its taps change, as vrtsim does for each UE
    cuda_channel_pipeline_channel_t *gpu_chan[2];
    for (int set = 0; set < 2; set++) {
      taps[set].resize(links * channel_length);
      for (int l = 0; l < links; l++)
        chan[set].push_back(&taps[set][l * channel_length]);
      fill_taps(set);
      gpu_chan[set] = cuda_channel_pipeline_channel_init(ctx);
      cuda_channel_pipeline_channel_set(ctx, gpu_chan[set], (const cf_t **)chan[set].data(), nb_tx, nb_rx, channel_length);
    }

    for (int c = 0; c < num_calls; c++) {
      const int num_samples = 1000 + 97 * (c % 40); // 40 sizes over 3 FFT plans, each used twice
      if (c % 10 == 5) {
        fill_taps(0); // new taps, same pointers
        cuda_channel_pipeline_channel_set(ctx, gpu_chan[0], (const cf_t **)chan[0].data(), nb_tx, nb_rx, channel_length);
      }
      const int set = (c / 15) % 2;

      std::vector<std::vector<c16_t>> tx0(nb_tx, std::vector<c16_t>(hist));
      std::vector<std::vector<c16_t>> tx1(nb_tx, std::vector<c16_t>(num_samples));
      std::vector<const c16_t *> tx0_p(nb_tx), tx1_p(nb_tx);
      for (int a = 0; a < nb_tx; a++) {
        generate_random_signal(tx0[a].data(), hist);
        generate_random_signal(tx1[a].data(), num_samples);
        for (auto &s : tx0[a]) {
          s.r >>= 2;
          s.i >>= 2;
        }
        for (auto &s : tx1[a]) {
          s.r >>= 2;
          s.i >>= 2;
        }
        tx0_p[a] = tx0[a].data();
        tx1_p[a] = tx1[a].data();
      }
      std::vector<std::vector<c16_t>> out_cpu(nb_rx, std::vector<c16_t>(num_samples));
      std::vector<std::vector<c16_t>> out_gpu(nb_rx, std::vector<c16_t>(num_samples));
      std::vector<c16_t *> out_cpu_p(nb_rx), out_gpu_p(nb_rx);
      for (int r = 0; r < nb_rx; r++) {
        out_cpu_p[r] = out_cpu[r].data();
        out_gpu_p[r] = out_gpu[r].data();
      }

      channel_convolution_cpu((const cf_t **)chan[set].data(),
                              tx0_p.data(),
                              tx1_p.data(),
                              hist,
                              out_cpu_p.data(),
                              nullptr,
                              num_samples,
                              num_samples,
                              channel_length,
                              nb_tx,
                              nb_rx);
      cuda_channel_pipeline(ctx,
                            gpu_chan[set],
                            tx0_p.data(),
                            tx1_p.data(),
                            hist,
                            out_gpu_p.data(),
                            nullptr,
                            num_samples,
                            num_samples,
                            0.0f);

      int mismatches = 0;
      for (int r = 0; r < nb_rx; r++)
        for (int i = 0; i < num_samples; i++)
          mismatches += std::abs(out_cpu[r][i].r - out_gpu[r][i].r) > 7 || std::abs(out_cpu[r][i].i - out_gpu[r][i].i) > 7;
      EXPECT_EQ(mismatches, 0) << "nb_tx=" << nb_tx << " nb_rx=" << nb_rx << " call=" << c << " num_samples=" << num_samples;
    }
    for (int set = 0; set < 2; set++)
      cuda_channel_pipeline_channel_free(gpu_chan[set]);
    cuda_channel_pipeline_shutdown(ctx);
  }
}

// Output into registered host memory, as vrtsim registers its shm ring: inside the ring in one or two parts, and once
// outside it (staging buffer). Each call must match the CPU reference.
TEST(ChannelPipelineGpuRegistered, OutputMatchesCpu)
{
  const int nb_tx = 4, nb_rx = 4, channel_length = 16, hist = channel_length - 1, num_samples = 4096;
  const int links = nb_tx * nb_rx;
  void *ctx = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, nb_rx, channel_length);
  ASSERT_NE(ctx, nullptr);
  std::vector<c16_t> ring(nb_rx * 3 * num_samples);
  cuda_channel_pipeline_register_host(ctx, ring.data(), ring.size() * sizeof(c16_t));

  std::vector<cf_t> taps(links * channel_length);
  std::vector<const cf_t *> chan(links);
  for (int l = 0; l < links; l++) {
    chan[l] = &taps[l * channel_length];
    generate_random_signal_float(&taps[l * channel_length], channel_length);
    for (int j = 0; j < channel_length; j++) {
      taps[l * channel_length + j].r *= 0.00025;
      taps[l * channel_length + j].i *= 0.00025;
    }
  }
  cuda_channel_pipeline_channel_t *gpu_chan = cuda_channel_pipeline_channel_init(ctx);
  cuda_channel_pipeline_channel_set(ctx, gpu_chan, chan.data(), nb_tx, nb_rx, channel_length);

  std::vector<std::vector<c16_t>> tx0(nb_tx, std::vector<c16_t>(hist)), tx1(nb_tx, std::vector<c16_t>(num_samples));
  std::vector<const c16_t *> tx0_p(nb_tx), tx1_p(nb_tx);
  for (int a = 0; a < nb_tx; a++) {
    generate_random_signal(tx0[a].data(), hist);
    generate_random_signal(tx1[a].data(), num_samples);
    for (auto &x : tx0[a]) {
      x.r >>= 2;
      x.i >>= 2;
    }
    for (auto &x : tx1[a]) {
      x.r >>= 2;
      x.i >>= 2;
    }
    tx0_p[a] = tx0[a].data();
    tx1_p[a] = tx1[a].data();
  }
  std::vector<std::vector<c16_t>> out_cpu(nb_rx, std::vector<c16_t>(num_samples));
  std::vector<c16_t *> out_cpu_p(nb_rx);
  for (int r = 0; r < nb_rx; r++)
    out_cpu_p[r] = out_cpu[r].data();
  channel_convolution_cpu(chan.data(),
                          tx0_p.data(),
                          tx1_p.data(),
                          hist,
                          out_cpu_p.data(),
                          nullptr,
                          num_samples,
                          num_samples,
                          channel_length,
                          nb_tx,
                          nb_rx);

  std::vector<c16_t> outside(nb_rx * num_samples);
  const int split = 1000;
  for (int mode = 0; mode < 3; mode++) { // 0: ring in one part, 1: ring in two parts, 2: outside the ring
    std::fill(ring.begin(), ring.end(), c16_t{0, 0});
    std::vector<c16_t *> rx0(nb_rx), rx1(nb_rx);
    for (int r = 0; r < nb_rx; r++) {
      c16_t *base = mode == 2 ? &outside[r * num_samples] : &ring[r * 3 * num_samples];
      rx0[r] = base;
      rx1[r] = base + 2 * num_samples; // second part, not next to the first
    }
    const int n0 = mode == 1 ? split : num_samples;
    cuda_channel_pipeline(ctx, gpu_chan, tx0_p.data(), tx1_p.data(), hist, rx0.data(), rx1.data(), n0, num_samples, 0.0f);
    int mismatches = 0;
    for (int r = 0; r < nb_rx; r++)
      for (int i = 0; i < num_samples; i++) {
        const c16_t g = i < n0 ? rx0[r][i] : rx1[r][i - n0];
        mismatches += std::abs(out_cpu[r][i].r - g.r) > 7 || std::abs(out_cpu[r][i].i - g.i) > 7;
      }
    EXPECT_EQ(mismatches, 0) << "mode=" << mode;
  }
  cuda_channel_pipeline_channel_free(gpu_chan);
  cuda_channel_pipeline_shutdown(ctx);
}

// One call for several UEs, as the vrtsim server makes it: UEs with different RX antenna and tap counts. Each UE's
// output must match the CPU reference of its own channel.
TEST(ChannelPipelineGpuMulti, EachUeMatchesCpu)
{
  const int nb_tx = 4;
  const int ue_rx[] = {2, 1, 4};
  const int ue_len[] = {16, 8, 24};
  const int num_ues = 3;
  const int max_len = 24;
  const int total_rx = 7;
  void *ctx = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, total_rx, max_len);
  ASSERT_NE(ctx, nullptr);
  for (int num_samples : {100, 4096, 30720}) {
    std::vector<std::vector<c16_t>> tx(nb_tx, std::vector<c16_t>(max_len - 1 + num_samples));
    std::vector<const c16_t *> tx_p(nb_tx);
    for (int a = 0; a < nb_tx; a++) {
      generate_random_signal(tx[a].data(), tx[a].size());
      for (auto &s : tx[a]) {
        s.r >>= 2;
        s.i >>= 2;
      }
      tx_p[a] = tx[a].data();
    }
    std::vector<std::vector<cf_t>> taps(num_ues);
    std::vector<std::vector<cf_t *>> chan(num_ues);
    std::vector<cuda_channel_pipeline_channel_t *> gpu_chan(num_ues);
    for (int u = 0; u < num_ues; u++) {
      const int links = nb_tx * ue_rx[u];
      taps[u].resize(links * ue_len[u]);
      for (int l = 0; l < links; l++) {
        chan[u].push_back(&taps[u][l * ue_len[u]]);
        generate_random_signal_float(chan[u][l], ue_len[u]);
        for (int j = 0; j < ue_len[u]; j++) {
          chan[u][l][j].r *= 0.00025;
          chan[u][l][j].i *= 0.00025;
        }
      }
      gpu_chan[u] = cuda_channel_pipeline_channel_init(ctx);
      cuda_channel_pipeline_channel_set(ctx, gpu_chan[u], (const cf_t **)chan[u].data(), nb_tx, ue_rx[u], ue_len[u]);
    }
    std::vector<std::vector<c16_t>> out_gpu(total_rx, std::vector<c16_t>(num_samples));
    std::vector<c16_t *> out_gpu_p(total_rx);
    for (int r = 0; r < total_rx; r++)
      out_gpu_p[r] = out_gpu[r].data();
    cuda_channel_pipeline_multi(ctx,
                                gpu_chan.data(),
                                num_ues,
                                tx_p.data(),
                                nullptr,
                                max_len - 1 + num_samples,
                                out_gpu_p.data(),
                                nullptr,
                                num_samples,
                                num_samples,
                                0.0f);
    for (int u = 0, rx0 = 0; u < num_ues; rx0 += ue_rx[u], u++) {
      // The UE's own history is the last ue_len - 1 samples before the new ones
      std::vector<const c16_t *> tx_u(nb_tx);
      for (int a = 0; a < nb_tx; a++)
        tx_u[a] = tx[a].data() + (max_len - ue_len[u]);
      std::vector<std::vector<c16_t>> out_cpu(ue_rx[u], std::vector<c16_t>(num_samples));
      std::vector<c16_t *> out_cpu_p(ue_rx[u]);
      for (int r = 0; r < ue_rx[u]; r++)
        out_cpu_p[r] = out_cpu[r].data();
      channel_convolution_cpu((const cf_t **)chan[u].data(),
                              tx_u.data(),
                              nullptr,
                              ue_len[u] - 1 + num_samples,
                              out_cpu_p.data(),
                              nullptr,
                              num_samples,
                              num_samples,
                              ue_len[u],
                              nb_tx,
                              ue_rx[u]);
      int mismatches = 0;
      for (int r = 0; r < ue_rx[u]; r++)
        for (int i = 0; i < num_samples; i++)
          mismatches +=
              std::abs(out_cpu[r][i].r - out_gpu[rx0 + r][i].r) > 7 || std::abs(out_cpu[r][i].i - out_gpu[rx0 + r][i].i) > 7;
      EXPECT_EQ(mismatches, 0) << "ue=" << u << " num_samples=" << num_samples;
    }
    for (int u = 0; u < num_ues; u++)
      cuda_channel_pipeline_channel_free(gpu_chan[u]);
  }
  cuda_channel_pipeline_shutdown(ctx);
}

// Noise from the table: the configured standard deviation, different on each RX antenna and on each call.
TEST(ChannelPipelineGpuNoise, AddsIndependentNoiseOfConfiguredPower)
{
  const int nb_tx = 2, nb_rx = 2, channel_length = 16, num_samples = 30720;
  const float sigma = 10.0f;
  void *ctx = cuda_channel_pipeline_init(MAX_SAMPLE_LENGTH, nb_tx, nb_rx, channel_length);
  ASSERT_NE(ctx, nullptr);
  std::vector<cf_t> taps(nb_tx * nb_rx * channel_length, cf_t{0.0f, 0.0f});
  std::vector<cf_t *> chan(nb_tx * nb_rx);
  for (int l = 0; l < nb_tx * nb_rx; l++)
    chan[l] = &taps[l * channel_length];
  cuda_channel_pipeline_channel_t *gpu_chan = cuda_channel_pipeline_channel_init(ctx);
  cuda_channel_pipeline_channel_set(ctx, gpu_chan, (const cf_t **)chan.data(), nb_tx, nb_rx, channel_length);
  std::vector<std::vector<c16_t>> tx(nb_tx, std::vector<c16_t>(channel_length - 1 + num_samples));
  std::vector<const c16_t *> tx_p(nb_tx);
  for (int a = 0; a < nb_tx; a++)
    tx_p[a] = tx[a].data();
  std::vector<std::vector<c16_t>> out[2];
  for (int call = 0; call < 2; call++) {
    out[call].assign(nb_rx, std::vector<c16_t>(num_samples));
    std::vector<c16_t *> out_p(nb_rx);
    for (int r = 0; r < nb_rx; r++)
      out_p[r] = out[call][r].data();
    cuda_channel_pipeline(ctx,
                          gpu_chan,
                          tx_p.data(),
                          nullptr,
                          channel_length - 1 + num_samples,
                          out_p.data(),
                          nullptr,
                          num_samples,
                          num_samples,
                          sigma);
    for (int r = 0; r < nb_rx; r++) {
      double e = 0;
      for (auto &s : out[call][r])
        e += (double)s.r * s.r + (double)s.i * s.i;
      const double rms = std::sqrt(e / (2.0 * num_samples));
      EXPECT_GT(rms, 0.8 * sigma) << "call=" << call << " rx=" << r;
      EXPECT_LT(rms, 1.2 * sigma) << "call=" << call << " rx=" << r;
    }
  }
  auto same = [&](const std::vector<c16_t> &a, const std::vector<c16_t> &b) {
    int n = 0;
    for (int i = 0; i < num_samples; i++)
      n += a[i].r == b[i].r && a[i].i == b[i].i;
    return n;
  };
  // Two independent rounded N(0, 10^2) values are equal on about 0.1 % of the samples, a reused table window on all
  EXPECT_LT(same(out[0][0], out[0][1]), num_samples / 10) << "RX antennas share noise";
  EXPECT_LT(same(out[0][0], out[1][0]), num_samples / 10) << "calls share noise";
  cuda_channel_pipeline_channel_free(gpu_chan);
  cuda_channel_pipeline_shutdown(ctx);
}

#endif // CHANNEL_SIM_CUDA

using Signals = std::vector<std::vector<c16_t>>;

static std::pair<int, double> compare(const Signals &a, const Signals &b)
{
  int max_err = 0;
  double err_pow = 0;
  size_t n = 0;
  for (size_t r = 0; r < a.size(); r++) {
    for (size_t i = 0; i < a[r].size(); i++, n++) {
      int dr = std::abs(a[r][i].r - b[r][i].r), di = std::abs(a[r][i].i - b[r][i].i);
      max_err = std::max(max_err, std::max(dr, di));
      err_pow += (double)dr * dr + (double)di * di;
    }
  }
  return {max_err, err_pow / (2.0 * n)};
}

struct PipelineIo {
  int nb_tx, nb_rx, num_samples, L;
  Signals in, ref; // num_samples + L - 1 per tx, num_samples per rx
  std::vector<std::vector<cf_t>> channel;

  PipelineIo(int nb_tx_, int nb_rx_, int num_samples_, int L_) : nb_tx(nb_tx_), nb_rx(nb_rx_), num_samples(num_samples_), L(L_)
  {
    in.assign(nb_tx, std::vector<c16_t>(num_samples + L - 1));
    for (auto &x : in)
      generate_random_signal(x.data(), x.size());
    ref.assign(nb_rx, std::vector<c16_t>(num_samples));
    channel.assign(nb_rx * nb_tx, std::vector<cf_t>(L));
    for (auto &c : channel)
      generate_scaled_taps(c.data(), L, nb_tx);
  }

  template <typename T>
  static std::vector<T *> ptrs(std::vector<std::vector<T>> &v)
  {
    std::vector<T *> p;
    for (auto &x : v)
      p.push_back(x.data());
    return p;
  }

  void reference()
  {
    auto ch = ptrs(channel);
    auto i = ptrs(in);
    auto r = ptrs(ref);
    channel_convolution_cpu((const cf_t **)ch.data(),
                            (const c16_t **)i.data(),
                            nullptr,
                            num_samples + L - 1,
                            r.data(),
                            nullptr,
                            num_samples,
                            num_samples,
                            L,
                            nb_tx,
                            nb_rx);
  }

  // Input and output split into sig0|sig1 at in_split/out_split, as vrtsim passes them.
  Signals run(channel_pipeline_t *pipeline,
              void *tpool,
              channel_pipeline_channel_t *pc,
              int in_split,
              int out_split,
              float noise_power = 0.0f)
  {
    auto ch = ptrs(channel);
    channel_pipeline_channel_set(pc, (const cf_t **)ch.data(), nb_tx, nb_rx, L);
    Signals in0(nb_tx), in1(nb_tx), out0(nb_rx), out1(nb_rx);
    for (int t = 0; t < nb_tx; t++) {
      auto mid = in[t].begin() + std::min<size_t>(in_split, in[t].size());
      in0[t].assign(in[t].begin(), mid);
      in0[t].resize(in_split); // a split past the end leaves sig0 longer than needed
      in1[t].assign(mid, in[t].end());
      in1[t].resize(std::max<size_t>(1, in1[t].size()));
    }
    for (int r = 0; r < nb_rx; r++) {
      out0[r].resize(out_split);
      out1[r].resize(std::max(1, num_samples - out_split));
    }
    auto i0 = ptrs(in0), i1 = ptrs(in1);
    auto o0 = ptrs(out0), o1 = ptrs(out1);
    channel_pipeline(pipeline,
                     tpool,
                     pc,
                     (const c16_t **)i0.data(),
                     (const c16_t **)i1.data(),
                     in_split,
                     o0.data(),
                     o1.data(),
                     out_split,
                     num_samples,
                     noise_power);
    for (int r = 0; r < nb_rx; r++)
      out0[r].insert(out0[r].end(), out1[r].begin(), out1[r].begin() + (num_samples - out_split));
    return out0;
  }

  Signals run(channel_pipeline_t *pipeline, void *tpool, int in_split, int out_split, float noise_power = 0.0f)
  {
    channel_pipeline_channel_t *pc = channel_pipeline_channel_init();
    Signals out = run(pipeline, tpool, pc, in_split, out_split, noise_power);
    channel_pipeline_channel_free(pc);
    return out;
  }
};

using CpuParam = std::tuple<channel_pipeline_method_t, int, int, int, int>;

class ChannelPipelineCpuTest : public ::testing::TestWithParam<CpuParam> {
 protected:
  static void SetUpTestSuite()
  {
    pipeline = channel_pipeline_init(0.0f);
    tpool = init_tpool(8);
  }

  static void TearDownTestSuite()
  {
    if (tpool)
      destroy_tpool(tpool);
    channel_pipeline_shutdown(pipeline);
  }

  void SetUp() override
  {
    channel_pipeline_set_method(pipeline, std::get<0>(GetParam()));
  }

  static inline void *tpool = nullptr;
  static inline channel_pipeline_t *pipeline = nullptr;
};

TEST_P(ChannelPipelineCpuTest, MatchesReference)
{
  const int nb_rx = std::get<1>(GetParam());
  const int nb_tx = std::get<2>(GetParam());
  const int num_samples = std::get<3>(GetParam());
  const int L = std::get<4>(GetParam());
  const int total = num_samples + L - 1;
  // Input split: all in sig0; vrtsim layout (only the L - 1 history in sig0); an odd split.
  // Output split: all in sig0, or an odd split.
  const int in_splits[] = {total, L - 1, total / 2 + 3};
  const int out_splits[] = {num_samples, num_samples / 2 + 1};
  PipelineIo io(nb_tx, nb_rx, num_samples, L);
  io.reference();
  for (int in_split : in_splits)
    for (int out_split : out_splits)
      EXPECT_LE(compare(io.run(pipeline, tpool, in_split, out_split), io.ref).first, 1)
          << "in_split=" << in_split << " out_split=" << out_split;
}

// Setting new taps on a channel replaces everything built from the old ones, including the
// frequency response of an FFT size already used.
TEST_P(ChannelPipelineCpuTest, ChannelSetReplacesTaps)
{
  const int nb_rx = std::get<1>(GetParam());
  const int nb_tx = std::get<2>(GetParam());
  const int num_samples = std::get<3>(GetParam());
  const int L = std::get<4>(GetParam());
  PipelineIo a(nb_tx, nb_rx, num_samples, L);
  PipelineIo b(nb_tx, nb_rx, num_samples, L);
  // A different shape, so set also has to resize.
  PipelineIo c(nb_rx, nb_tx, num_samples, L + 3);
  channel_pipeline_channel_t *pc = channel_pipeline_channel_init();
  for (int round = 0; round < 2; round++) {
    for (PipelineIo *io : {&a, &b, &c}) {
      Signals fresh = io->run(pipeline, tpool, io->L - 1, num_samples);
      EXPECT_EQ(compare(io->run(pipeline, tpool, pc, io->L - 1, num_samples), fresh).first, 0) << "round " << round;
    }
    a.channel[0][L / 2].r += 0.5f;
    a.channel[nb_rx * nb_tx - 1][0].i -= 0.25f;
  }
  channel_pipeline_channel_free(pc);
}

static std::string cpu_param_name(const ::testing::TestParamInfo<CpuParam> &info)
{
  std::ostringstream name;
  name << (std::get<0>(info.param) == CHANNEL_PIPELINE_METHOD_FFT ? "fft" : "direct") << "_Rx" << std::get<1>(info.param) << "_Tx"
       << std::get<2>(info.param) << "_Samples" << std::get<3>(info.param) << "_ChanLen" << std::get<4>(info.param);
  return name.str();
}

static const auto cpu_methods = ::testing::Values(CHANNEL_PIPELINE_METHOD_DIRECT, CHANNEL_PIPELINE_METHOD_FFT);
static const auto cpu_samples = ::testing::Values(1, 100, 1031, 30720);
static const auto cpu_lengths = ::testing::Values(1, 7, 16, 64, 255);

INSTANTIATE_TEST_SUITE_P(ChannelPipelineCpu,
                         ChannelPipelineCpuTest,
                         ::testing::Combine(cpu_methods,
                                            ::testing::Values(1, 2, 4), // nb_rx
                                            ::testing::Values(1, 3, 4), // nb_tx
                                            cpu_samples,
                                            cpu_lengths),
                         cpu_param_name);

// Asymmetric antenna configurations: 8 gNB antennas against a 2-antenna UE, in both directions.
INSTANTIATE_TEST_SUITE_P(ChannelPipelineCpu8x2,
                         ChannelPipelineCpuTest,
                         ::testing::Combine(cpu_methods, ::testing::Values(8), ::testing::Values(2), cpu_samples, cpu_lengths),
                         cpu_param_name);

INSTANTIATE_TEST_SUITE_P(ChannelPipelineCpu2x8,
                         ChannelPipelineCpuTest,
                         ::testing::Combine(cpu_methods, ::testing::Values(2), ::testing::Values(8), cpu_samples, cpu_lengths),
                         cpu_param_name);

// Noise is added on top of the convolution with the configured standard deviation.
TEST(ChannelPipelineCpuNoise, AddsNoiseOfConfiguredPower)
{
  const float sigma = 10.0f;
  void *tpool = init_tpool(8);
  channel_pipeline_t *pipeline = channel_pipeline_init(sigma);
  for (auto method : {CHANNEL_PIPELINE_METHOD_DIRECT, CHANNEL_PIPELINE_METHOD_FFT}) {
    channel_pipeline_set_method(pipeline, method);
    PipelineIo io(2, 2, 30720, 16);
    io.reference();
    double rms = std::sqrt(compare(io.run(pipeline, tpool, 15, 30720, sigma), io.ref).second);
    EXPECT_GT(rms, 0.8 * sigma);
    EXPECT_LT(rms, 1.2 * sigma);
  }
  destroy_tpool(tpool);
  channel_pipeline_shutdown(pipeline);
}

int main(int argc, char **argv)
{
  logInit();
  randominit();
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
