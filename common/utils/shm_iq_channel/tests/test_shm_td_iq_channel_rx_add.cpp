/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>
extern "C" {
#include "shm_td_iq_channel.h"
}

// CIRCULAR_BUFFER_SIZE in shm_td_iq_channel.c
static const uint64_t kRing = 30720 * 20;

static sample_t iq(int16_t re, int16_t im)
{
  return (uint16_t)re | ((uint32_t)(uint16_t)im << 16);
}
static int16_t re(sample_t s)
{
  return (int16_t)(s & 0xffff);
}
static int16_t im(sample_t s)
{
  return (int16_t)(s >> 16);
}
static int16_t sat(int32_t v)
{
  return (int16_t)std::min(32767, std::max(-32768, v));
}

// A server with 2 UL streams and a client of it in the same process: what the client transmits on a stream, the
// server receives on it.
class ShmRxAdd : public testing::Test {
 protected:
  void SetUp() override
  {
    name = "/test_rx_add_" + std::to_string(getpid());
    server = shm_td_iq_channel_create(name.c_str(), 1, 2);
    client = shm_td_iq_channel_connect(name.c_str(), 1);
  }
  void TearDown() override
  {
    shm_td_iq_channel_destroy(client);
    shm_td_iq_channel_destroy(server);
  }
  std::string name;
  ShmTDIQChannel *server;
  ShmTDIQChannel *client;
};

// A span across the end of the ring, of a length that is not a whole number of SIMD vectors, with values that
// saturate both ways.
TEST_F(ShmRxAdd, AddsSaturatingAndClears)
{
  const uint64_t ts = kRing - 37;
  const int n = 101;
  std::vector<sample_t> ue(n), out(n), want(n);
  for (int i = 0; i < n; i++) {
    ue[i] = iq(i % 3 == 0 ? 1000 : -7 * i, i % 5 == 0 ? -1000 : 3 * i);
    out[i] = iq(i % 3 == 0 ? 32000 : 100 + i, i % 5 == 0 ? -32000 : -50);
    want[i] = iq(sat(re(out[i]) + re(ue[i])), sat(im(out[i]) + im(ue[i])));
  }
  shm_td_iq_channel_produce_samples(server, ts - 10);
  ASSERT_EQ(shm_td_iq_channel_tx(client, ts, n, 1, ue.data()), CHANNEL_NO_ERROR);
  shm_td_iq_channel_produce_samples(server, n + 20);

  ASSERT_EQ(shm_td_iq_channel_rx_add(server, ts, n, 1, out.data()), CHANNEL_NO_ERROR);
  for (int i = 0; i < n; i++) {
    EXPECT_EQ(re(out[i]), re(want[i])) << "sample " << i;
    EXPECT_EQ(im(out[i]), im(want[i])) << "sample " << i;
  }
  std::vector<sample_t> again(n, iq(1, 1));
  ASSERT_EQ(shm_td_iq_channel_rx(server, ts, n, 1, again.data()), CHANNEL_NO_ERROR);
  for (int i = 0; i < n; i++)
    EXPECT_EQ(again[i], 0u) << "the ring must be cleared, sample " << i;
}

// The sum of two streams with rx_add equals rx of each and an add.
TEST_F(ShmRxAdd, SumsStreams)
{
  const uint64_t ts = 5000;
  const int n = 2192;
  std::vector<sample_t> a(n), b(n);
  for (int i = 0; i < n; i++) {
    a[i] = iq(i - 1000, 2 * i - 3000);
    b[i] = iq(-3 * i, 500 - i);
  }
  shm_td_iq_channel_produce_samples(server, ts);
  ASSERT_EQ(shm_td_iq_channel_tx(client, ts, n, 0, a.data()), CHANNEL_NO_ERROR);
  ASSERT_EQ(shm_td_iq_channel_tx(client, ts, n, 1, b.data()), CHANNEL_NO_ERROR);
  shm_td_iq_channel_produce_samples(server, n);

  std::vector<sample_t> out(n);
  ASSERT_EQ(shm_td_iq_channel_rx(server, ts, n, 0, out.data()), CHANNEL_NO_ERROR);
  ASSERT_EQ(shm_td_iq_channel_rx_add(server, ts, n, 1, out.data()), CHANNEL_NO_ERROR);
  for (int i = 0; i < n; i++) {
    EXPECT_EQ(re(out[i]), sat(re(a[i]) + re(b[i]))) << "sample " << i;
    EXPECT_EQ(im(out[i]), sat(im(a[i]) + im(b[i]))) << "sample " << i;
  }
}

TEST_F(ShmRxAdd, EarlyOrLateLeavesTheBuffer)
{
  const int n = 64;
  std::vector<sample_t> out(n, iq(11, -11)), before = out;
  shm_td_iq_channel_produce_samples(server, 1000);
  EXPECT_EQ(shm_td_iq_channel_rx_add(server, 1001, n, 0, out.data()), CHANNEL_ERROR_TOO_EARLY);
  EXPECT_EQ(out, before);
  shm_td_iq_channel_produce_samples(server, kRing + n);
  EXPECT_EQ(shm_td_iq_channel_rx_add(server, 1000 - n, n, 0, out.data()), CHANNEL_ERROR_TOO_LATE);
  EXPECT_EQ(out, before);
}

int main(int argc, char **argv)
{
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
