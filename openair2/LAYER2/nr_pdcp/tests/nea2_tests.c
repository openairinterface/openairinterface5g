/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/* 128-NEA2 test data: TS 33.501 D.4.4 reuses the 128-EEA2 test sets of TS 33.401 C.1. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "LAYER2/nr_pdcp/nr_pdcp_security_nea2.h"
#include "common/utils/assertions.h"

typedef struct {
  char *name;
  char *key;
  uint32_t count;
  int bearer;
  int direction;
  int length_in_bits;
  char *plaintext;
  char *ciphertext;
} nea2_test_t;

static const nea2_test_t tests[] = {
  {
    .name = "128-NEA2 test set 1",
    .key = "D3C5D592327FB11C4035C6680AF8C6D1",
    .count = 0x398A59B4,
    .bearer = 0x15,
    .direction = 1,
    .length_in_bits = 253,
    .plaintext =
    "981BA682 4C1BFB1A B4854720 29B71D80"
    "8CE33E2C C3C0B5FC 1F3DE8A6 DC66B1F0",
    .ciphertext =
    "E9FED8A6 3D155304 D71DF20B F3E82214"
    "B20ED7DA D2F233DC 3C22D7BD EEED8E78",
  },
  {
    .name = "128-NEA2 test set 2",
    .key = "2BD6459F82C440E0952C49104805FF48",
    .count = 0xC675A64B,
    .bearer = 0x0C,
    .direction = 1,
    .length_in_bits = 798,
    .plaintext =
    "7EC61272 743BF161 4726446A 6C38CED1"
    "66F6CA76 EB543004 4286346C EF130F92"
    "922B0345 0D3A9975 E5BD2EA0 EB55AD8E"
    "1B199E3E C4316020 E9A1B285 E7627953"
    "59B7BDFD 39BEF4B2 484583D5 AFE082AE"
    "E638BF5F D5A60619 3901A08F 4AB41AAB"
    "9B134880",
    .ciphertext =
    "59616053 53C64BDC A15B195E 288553A9"
    "10632506 D6200AA7 90C4C806 C99904CF"
    "2445CC50 BB1CF168 A4967373 4E081B57"
    "E324CE52 59C0E78D 4CD97B87 0976503C"
    "0943F2CB 5AE8F052 C7B7D392 239587B8"
    "956086BC AB188360 42E2E6CE 42432A17"
    "105C53D0",
  },
  {
    .name = "128-NEA2 test set 3",
    .key = "0A8B6BD8D9B08B08D64E32D1817777FB",
    .count = 0x544D49CD,
    .bearer = 0x04,
    .direction = 0,
    .length_in_bits = 310,
    .plaintext =
    "FD40A41D 370A1F65 74509568 7D47BA1D"
    "36D2349E 23F64439 2C8EA9C4 9D40C132"
    "71AFF264 D0F248",
    .ciphertext =
    "75750D37 B4BBA2A4 DEDB3423 5BD68C66"
    "45ACDAAC A48138A3 B0C471E2 A7041A57"
    "6423D292 7287F0",
  },
  {
    .name = "128-NEA2 test set 4",
    .key = "AA1F95AEA533BCB32EB63BF52D8F831A",
    .count = 0x72D8C671,
    .bearer = 0x10,
    .direction = 1,
    .length_in_bits = 1022,
    .plaintext =
    "FB1B96C5 C8BADFB2 E8E8EDFD E78E57F2"
    "AD81E741 03FC430A 534DCC37 AFCEC70E"
    "1517BB06 F27219DA E49022DD C47A068D"
    "E4C9496A 951A6B09 EDBDC864 C7ADBD74"
    "0AC50C02 2F3082BA FD22D781 97C5D508"
    "B977BCA1 3F32E652 E74BA728 576077CE"
    "628C535E 87DC6077 BA07D290 68590C8C"
    "B5F1088E 082CFA0E C961302D 69CF3D44",
    .ciphertext =
    "DFB440AC B3773549 EFC04628 AEB8D815"
    "6275230B DC690D94 B00D8D95 F28C4B56"
    "307F60F4 CA55EBA6 61EBBA72 AC808FA8"
    "C49E2678 8ED04A5D 606CB418 DE74878B"
    "9A22F8EF 29590BC4 EB57C9FA F7C41524"
    "A885B897 9C423F2F 8F8E0592 A9879201"
    "BE7FF977 7A162AB8 10FEB324 BA74C4C1"
    "56E04D39 09720965 3AC33E5A 5F2D8864",
  },
  {
    .name = "128-NEA2 test set 5",
    .key = "9618AE46891F86578EEBE90EF7A1202E",
    .count = 0xC675A64B,
    .bearer = 0x0C,
    .direction = 1,
    .length_in_bits = 1245,
    .plaintext =
    "8DAA17B1 AE050529 C6827F28 C0EF6A12"
    "42E93F8B 314FB18A 77F790AE 049FEDD6"
    "12267FEC AEFC4501 74D76D9F 9AA7755A"
    "30CD90A9 A5874BF4 8EAF70EE A3A62A25"
    "0A8B6BD8 D9B08B08 D64E32D1 817777FB"
    "544D49CD 49720E21 9DBF8BBE D33904E1"
    "FD40A41D 370A1F65 74509568 7D47BA1D"
    "36D2349E 23F64439 2C8EA9C4 9D40C132"
    "71AFF264 D0F24841 D6465F09 96FF84E6"
    "5FC517C5 3EFC3363 C38492A8",
    .ciphertext =
    "919C8C33 D6678970 3D05A0D7 CE82A2AE"
    "AC4EE76C 0F4DA050 335E8A84 E7897BA5"
    "DF2F36BD 513E3D0C 8578C7A0 FCF043E0"
    "3AA3A39F BAAD7D15 BE074FAA 5D9029F7"
    "1FB457B6 47834714 B0E18F11 7FCA1067"
    "7945096C 8C5F326B A8D6095E B29C3E36"
    "CF245D16 22AAFE92 1F7566C4 F5D644F2"
    "F1FC0EC6 84DDB213 49747622 E209295D"
    "27FF3F95 623371D4 9B147C0A F486171F"
    "22CD04B1 CBEB2658 223E6938",
  },
  {
    .name = "128-NEA2 test set 6",
    .key = "54F4E2E04C83786EEC8FB5ABE8E36566",
    .count = 0xACA4F50F,
    .bearer = 0x0B,
    .direction = 0,
    .length_in_bits = 3861,
    .plaintext =
    "40981BA6 824C1BFB 4286B299 783DAF44"
    "2C099F7A B0F58D5C 8E46B104 F08F01B4"
    "1AB48547 2029B71D 36BD1A3D 90DC3A41"
    "B46D5167 2AC4C966 3A2BE063 DA4BC8D2"
    "808CE33E 2CCCBFC6 34E1B259 060876A0"
    "FBB5A437 EBCC8D31 C19E4454 318745E3"
    "FA16BB11 ADAE2488 79FE52DB 2543E53C"
    "F445D3D8 28CE0BF5 C560593D 97278A59"
    "762DD0C2 C9CD68D4 496A7925 08614014"
    "B13B6AA5 1128C18C D6A90B87 978C2FF1"
    "CABE7D9F 898A411B FDB84F68 F6727B14"
    "99CDD30D F0443AB4 A6665333 0BCBA110"
    "5E4CEC03 4C73E605 B4310EAA ADCFD5B0"
    "CA27FFD8 9D144DF4 79275942 7C9CC1F8"
    "CD8C8720 2364B8A6 87954CB0 5A8D4E2D"
    "99E73DB1 60DEB180 AD0841E9 6741A5D5"
    "9FE4189F 15420026 FE4CD121 04932FB3"
    "8F735340 438AAF7E CA6FD5CF D3A195CE"
    "5ABE6527 2AF607AD A1BE65A6 B4C9C069"
    "3234092C 4D018F17 56C6DB9D C8A6D80B"
    "88813861 6B681262 F954D0E7 71174878"
    "0D92291D 86299972 DB741CFA 4F37B8B5"
    "6CDB18A7 CA8218E8 6E4B4B71 6A4D0437"
    "1FBEC262 FC5AD0B3 819B187B 97E55B1A"
    "4D7C19EE 24C8B4D7 723CFEDF 045B8ACA"
    "E4869517 D80E5061 5D9035D5 D9C5A40A"
    "F602280B 542597B0 CB18619E EB359257"
    "59D195E1 00E8E4AA 0C38A3C2 ABE0F3D8"
    "FF04F3C3 3C295069 C23694B5 BBEACDD5"
    "42E28E8A 94EDB911 9F412D05 4BE1FA72"
    "00B090",
    .ciphertext =
    "5CB72C6E DC878F15 66E10253 AFC364C9"
    "FA540D91 4DB94CBE E275D091 7CA6AF0D"
    "77ACB4EF 3BBE1A72 2B2EF5BD 1D4B8E2A"
    "A5024EC1 388A201E 7BCE7920 AEC61589"
    "5F763A55 64DCC4C4 82A2EE1D 8BFECC44"
    "98ECA83F BB75F9AB 530E0DAF BEDE2FA5"
    "895B8299 1B6277C5 29E0F252 9D7F7960"
    "6BE96706 296DEDFA 9D7412B6 16958CB5"
    "63C678C0 2825C30D 0AEE77C4 C146D276"
    "5412421A 808D13CE C819694C 75AD572E"
    "9B973D94 8B81A933 7C3B2A17 192E22C2"
    "069F7ED1 162AF44C DEA81760 3665E807"
    "CE40C8E0 DD9D6394 DC6E3115 3FE1955C"
    "47AFB51F 2617EE0C 5E3B8EF1 AD7574ED"
    "343EDC27 43CC94C9 90E1F1FD 264253C1"
    "78DEA739 C0BEFEEB CD9F9B76 D49C1015"
    "C9FECF50 E53B8B52 04DBCD3E ED863855"
    "DABCDCC9 4B31E318 02156885 5C8B9E52"
    "A981957A 112827F9 78BA960F 1447911B"
    "317B5511 FBCC7FB1 3AC153DB 74251117"
    "E4861EB9 E83BFFFF C4EB7755 579038E5"
    "7924B1F7 8B3E1AD9 0BAB2A07 871B72DB"
    "5EEF96C3 34044966 DB0C37CA FD1A89E5"
    "646A3580 EB6465F1 21DCE9CB 88D85B96"
    "CF23CCCC D4280767 BEE8EEB2 3D865246"
    "1DB64931 03003BAF 89F5E182 61EA43C8"
    "4A92EBFF FFE4909D C46C5192 F825F770"
    "600B9602 C557B5F8 B431A79D 45977DD9"
    "C41B863D A9E142E9 0020CFD0 74D6927B"
    "7AB3B672 5D1A6F3F 98B9C9DA A8982AFF"
    "067828",
  },
};

/* ASCII hexadecimal, spaces ignored, to binary; returns the number of bytes */
static int s2b(const char *s, unsigned char *out)
{
  int n = 0;
  while (*s) {
    if (*s == ' ') {
      s++;
      continue;
    }
    unsigned int v;
    AssertFatal(sscanf(s, "%2x", &v) == 1, "bad hex in test data: %s\n", s);
    out[n++] = v;
    s += 2;
  }
  return n;
}

static int check(const char *name, const char *what, unsigned char *got, unsigned char *expected, int bits)
{
  int length = (bits + 7) / 8;
  unsigned char mask = 0xff << (length * 8 - bits);
  int ret = memcmp(got, expected, length - 1) != 0 || (got[length - 1] & mask) != (expected[length - 1] & mask);
  printf("%s, %s: %s\n", name, what, ret ? "FAIL" : "OK");
  return ret;
}

static int run(const nea2_test_t *t)
{
  unsigned char key[16], plain[512], cipher[512], buf[512];
  s2b(t->key, key);
  s2b(t->plaintext, plain);
  s2b(t->ciphertext, cipher);
  int length = (t->length_in_bits + 7) / 8;
  int bearer = t->bearer + 1; /* nr_pdcp_security_nea2_cipher() takes the RB identity */
  int ret = 0;

  stream_security_context_t *ctx = nr_pdcp_security_nea2_init(key);

  memcpy(buf, plain, length);
  nr_pdcp_security_nea2_cipher(ctx, buf, length, bearer, t->count, t->direction);
  ret |= check(t->name, "cipher", buf, cipher, t->length_in_bits);

  /* the context is reused: a message whose length is not a multiple of the AES block must not
   * leave counter state behind for the next one */
  unsigned char other[17] = {0};
  nr_pdcp_security_nea2_cipher(ctx, other, sizeof(other), bearer, t->count + 1, t->direction);

  memcpy(buf, cipher, length);
  nr_pdcp_security_nea2_cipher(ctx, buf, length, bearer, t->count, t->direction);
  ret |= check(t->name, "decipher, same context", buf, plain, t->length_in_bits);

  nr_pdcp_security_nea2_free_security(ctx);
  return ret;
}

int main(void)
{
  int ret = 0;
  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    ret |= run(&tests[i]);
  return ret;
}
