/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <vector>
extern "C" {
#include "byteswap/byteswap16.h"
}

static const uint8_t sentinel = 0xa5;

static std::vector<uint16_t> pattern(size_t len)
{
  std::vector<uint16_t> v(len);
  for (size_t i = 0; i < len; i++)
    v[i] = (uint16_t)(0x0102 + i * 0x0203);
  return v;
}

// every length up to several vectors, at every byte offset, checks the words and that nothing past them is written
TEST(byteswap16, matches_scalar_reference)
{
  for (size_t len = 0; len <= 130; len++) {
    for (size_t in_off = 0; in_off < 4; in_off++) {
      for (size_t out_off = 0; out_off < 4; out_off++) {
        const std::vector<uint16_t> ref = pattern(len);
        std::vector<uint8_t> in(2 * len + 8), out(2 * len + 8, sentinel);
        if (len) // ref.data() is null when empty
          memcpy(in.data() + in_off, ref.data(), 2 * len);
        byteswap16(in.data() + in_off, out.data() + out_off, len);
        for (size_t i = 0; i < len; i++) {
          uint16_t w;
          memcpy(&w, out.data() + out_off + 2 * i, sizeof(w));
          ASSERT_EQ(w, __builtin_bswap16(ref[i])) << "len " << len << " word " << i;
        }
        for (size_t b = 0; b < out_off; b++)
          ASSERT_EQ(out[b], sentinel) << "len " << len;
        for (size_t b = out_off + 2 * len; b < out.size(); b++)
          ASSERT_EQ(out[b], sentinel) << "len " << len;
      }
    }
  }
}

TEST(byteswap16, in_place)
{
  for (size_t len = 0; len <= 70; len++) {
    std::vector<uint16_t> v = pattern(len);
    const std::vector<uint16_t> ref = v;
    byteswap16(v.data(), v.data(), len);
    for (size_t i = 0; i < len; i++)
      ASSERT_EQ(v[i], __builtin_bswap16(ref[i]));
  }
}

TEST(byteswap16, big_and_little_endian_order)
{
  const uint8_t wire[] = {0x12, 0x34, 0xfe, 0xdc, 0x00, 0x01};
  uint16_t host[3];
  byteswap16_be(wire, host, 3);
  EXPECT_EQ(host[0], 0x1234);
  EXPECT_EQ(host[1], 0xfedc);
  EXPECT_EQ(host[2], 0x0001);
  byteswap16_le(wire, host, 3);
  EXPECT_EQ(host[0], 0x3412);
  EXPECT_EQ(host[1], 0xdcfe);
  EXPECT_EQ(host[2], 0x0100);

  uint8_t back[6];
  const uint16_t values[] = {0x1234, 0xfedc, 0x0001};
  byteswap16_be(values, back, 3);
  EXPECT_EQ(memcmp(back, wire, sizeof(wire)), 0);
}

int main(int argc, char **argv)
{
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
