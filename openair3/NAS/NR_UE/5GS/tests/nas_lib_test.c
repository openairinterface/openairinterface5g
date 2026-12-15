/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <arpa/inet.h>
#include "common/utils/LOG/log.h"
#include "common/utils/ds/byte_array.h"
#include "RegistrationAccept.h"
#include "fgs_service_request.h"
#include "FGSDeregistrationRequestUEOriginating.h"
#include "fgmm_service_accept.h"
#include "fgmm_service_reject.h"
#include "fgmm_registration_reject.h"
#include "fgmm_authentication_failure.h"
#include "FGSNASSecurityModeReject.h"
#include "fgmm_authentication_reject.h"
#include "fgmm_configuration_update_command.h"
#include "nr_nas_msg.h"

configmodule_interface_t *uniqCfg = NULL;

/**
 * @brief Equality check for NAS Service Request enc/dec
 */
/** @brief Test regression of NAS Registration Accept decoding
 *         This test verifies that the NAS Registration Accept message
 *         is correctly decoded. It decodes a message as it received from
 *         the OAI CN5G and compares the output with the expected Registration Accept structure.
 *         The purpose of this regression test is to ensure that changes
 *         to the NAS decoder do not break the existing decoding behavior with OAI CN5G */
static void test_regression_registration_accept(void)
{
  // Registration Accept message
  registration_accept_msg orig = {
      .guti = malloc_or_fail(sizeof(*orig.guti)),
      .result = 0x01,
      .nas_allowed_nssai[0].sst = 0x01,
      .nas_allowed_nssai[1].sst = 0x02,
      .nas_allowed_nssai[2].sst = 0x03,
      .num_allowed_slices = 3,
      .config_nssai[0].sst = 0x01,
      .config_nssai[1].sst = 0x02,
      .config_nssai[2].sst = 0x03,
      .num_configured_slices = 3,
  };

  orig.guti->guti.typeofidentity = FGS_MOBILE_IDENTITY_5G_GUTI;
  orig.guti->guti.amfpointer = 0x01;
  orig.guti->guti.amfregionid = 0x02;
  orig.guti->guti.amfsetid = 0x01;
  orig.guti->guti.mccdigit1 = 0x00;
  orig.guti->guti.mccdigit2 = 0x00;
  orig.guti->guti.mccdigit3 = 0x01;
  orig.guti->guti.mncdigit1 = 0x00;
  orig.guti->guti.mncdigit2 = 0x01;
  orig.guti->guti.mncdigit3 = 0x0F;
  orig.guti->guti.tmsi = 0xb0207806;
  orig.guti->guti.spare = 0b1111;
  orig.guti->guti.oddeven = 0;

  // Encoded Registration Accept message from OAI CN5G
  uint8_t cn5g_msg[] = {0x01, 0x01, // Registration Result
                        0x77, 0x00, 0x0B, 0xF2, 0x00, 0xF1, 0x10, // 5G-GUTI
                        0x02, 0x00, 0x41, 0xB0, 0x20, 0x78, 0x06, // 5G-GUTI
                        0x15, 0x06, 0x01, 0x01, 0x01, 0x02, 0x01, 0x03, // Allowed N-NSSAI
                        0x31, 0x06, 0x01, 0x01, 0x01, 0x02, 0x01, 0x03}; // Configured N-NSSAI

  // Decode NAS Registration Accept
  int encoded_length;
  registration_accept_msg decoded = {0};
  byte_array_t ba = {.buf = cn5g_msg, .len = sizeof(cn5g_msg)};
  encoded_length = decode_registration_accept(&decoded, ba);
  AssertFatal(encoded_length >= 0, "encode_fgs_service_request() failed\n");

  // Compare the raw encoded buffer with expected encoded data
  bool ret = eq_fgmm_registration_accept(&orig, &decoded);
  AssertFatal(ret, "Encoding mismatch!\n");

  // Free dynamic allocated memory
  free_fgmm_registration_accept(&orig);
  free_fgmm_registration_accept(&decoded);

  // The same message cut inside the 5G-GUTI IE (cn5g_msg[2] to [15]) is rejected
  for (size_t len = 3; len < 16; len++) {
    registration_accept_msg truncated = {0};
    byte_array_t ba_truncated = {.buf = cn5g_msg, .len = len};
    int ret = decode_registration_accept(&truncated, ba_truncated);
    AssertFatal(ret < 0, "decode_registration_accept() accepted the message cut to %zu octets\n", len);
    free_fgmm_registration_accept(&truncated);
  }

  // A 5G-GUTI IE carrying another type of identity (here SUCI) is rejected
  uint8_t not_guti[sizeof(cn5g_msg)];
  memcpy(not_guti, cn5g_msg, sizeof(not_guti));
  not_guti[5] = (not_guti[5] & ~0x07) | FGS_MOBILE_IDENTITY_SUCI;
  registration_accept_msg wrong_type = {0};
  int dec = decode_registration_accept(&wrong_type, (byte_array_t){.buf = not_guti, .len = sizeof(not_guti)});
  AssertFatal(dec < 0, "decode_registration_accept() accepted a 5G-GUTI IE with type of identity SUCI\n");
  free_fgmm_registration_accept(&wrong_type);
}

/**
 * @brief Test NAS Service Request enc/dec
 */
static void test_service_request(void)
{
  // Dummy NAS Service Request message
  uint16_t amf_set_id = 0x48;
  uint16_t amf_pointer = 0x34;
  uint32_t tmsi = 0x56789ABC;
  uint8_t container_data[] = {0xde, 0xad, 0xbe};
  fgs_service_request_msg_t original_msg = {
      .naskeysetidentifier = {.tsc = NAS_KEY_SET_IDENTIFIER_NATIVE, .naskeysetidentifier = NAS_KEY_SET_IDENTIFIER_NOT_AVAILABLE},
      .serviceType = SERVICE_TYPE_DATA,
      .fiveg_s_tmsi = {.digit1 = DIGIT1,
                       .typeofidentity = FGS_MOBILE_IDENTITY_5GS_TMSI,
                       .amfsetid = amf_set_id,
                       .amfpointer = amf_pointer,
                       .tmsi = tmsi},
      .has_uplink_data_status = true,
      .uplink_data_status = {[2] = PDU_SESSION_ACTIVE},
      .has_pdu_session_status = true,
      .pdu_session_status = {[2] = PDU_SESSION_ACTIVE, [4] = PDU_SESSION_ACTIVE},
      .fgsnasmessagecontainer = NULL};

  original_msg.fgsnasmessagecontainer = calloc_or_fail(1, sizeof(*original_msg.fgsnasmessagecontainer));
  FGCNasMessageContainer *nas_container = original_msg.fgsnasmessagecontainer;
  OctetString *nas_container_contents = &nas_container->nasmessagecontainercontents;
  nas_container_contents->value = calloc_or_fail(sizeof(container_data), sizeof(*nas_container_contents->value));
  memcpy(nas_container_contents->value, container_data, sizeof(container_data));
  nas_container_contents->length = sizeof(container_data);

  uint8_t expected_encoded_data[] = {0x17,
                                     0x00,
                                     0x07,
                                     0xF4,
                                     (amf_set_id >> 2) & 0xFF,
                                     (amf_set_id << 6) | (amf_pointer & 0x3F),
                                     (tmsi >> 24) & 0xFF,
                                     (tmsi >> 16) & 0xFF,
                                     (tmsi >> 8) & 0xFF,
                                     tmsi & 0xFF,
                                     IEI_UPLINK_DATA_STATUS,
                                     0x02,
                                     0x04,
                                     0x00,
                                     IEI_PDU_SESSION_STATUS,
                                     0x02,
                                     0x14,
                                     0x00,
                                     IEI_FGS_NAS_MESSAGE_CONTAINER,
                                     0x00,
                                     0x03,
                                     0xde,
                                     0xad,
                                     0xbe,
                                     IEI_UE_REQUEST_TYPE,
                                     0x01,
                                     0x00};
  int encoded_service_request_len = sizeof(expected_encoded_data) - 3;

  // Buffer
  uint8_t buffer[64];
  memset(buffer, 0, sizeof(buffer));

  // Encode NAS Service Request
  int encoded_length = encode_fgs_service_request(buffer, &original_msg, sizeof(buffer));
  AssertFatal(encoded_length >= 0, "encode_fgs_service_request() failed\n");
  AssertFatal(encoded_length == encoded_service_request_len, "Unexpected encoded SERVICE REQUEST length\n");

  // Compare the raw encoded buffer with expected encoded data, excluding the skipped optional IE.
  AssertFatal(memcmp(buffer, expected_encoded_data, encoded_length) == 0, "Encoding mismatch!\n");

  // Decode NAS Service Request
  fgs_service_request_msg_t decoded_service_request = {0};
  int decoded_length = decode_fgs_service_request(&decoded_service_request, expected_encoded_data, sizeof(expected_encoded_data));
  AssertFatal(decoded_length == sizeof(expected_encoded_data), "decode_fgs_service_request() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_fgs_service_request(&original_msg, &decoded_service_request),
              "test_service_request() failed: original and decoded messages do not match\n");
  free_fgs_service_request(&decoded_service_request);
  free_fgs_service_request(&original_msg);

  // Each bitmap keeps its first occurrence, even if that occurrence is malformed.
  // clang-format off
  uint8_t duplicate_enc[] = {
      0x17, 0x00, 0x07, 0xF4, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, // Mandatory fields
      IEI_UPLINK_DATA_STATUS, 2, 0x04, 0x80, // PSI 2 and 15
      IEI_UPLINK_DATA_STATUS, 2, 0x10, 0x00, // Repeat with PSI 4
      IEI_PDU_SESSION_STATUS, 1, 0x10, // Malformed status
      IEI_PDU_SESSION_STATUS, 2, 0x10, 0x00, // Repeat with PSI 4
      IEI_FGS_NAS_MESSAGE_CONTAINER, 0, 3, 0xde, 0xad, 0xbe,
  };
  // clang-format on
  const uint8_t uplink_status[MAX_NUM_PSI] = {[2] = PDU_SESSION_ACTIVE, [15] = PDU_SESSION_ACTIVE};
  fgs_service_request_msg_t dec_duplicate = {0};
  AssertFatal(decode_fgs_service_request(&dec_duplicate, duplicate_enc, sizeof(duplicate_enc)) == sizeof(duplicate_enc),
              "Service Request: duplicate bitmap length mismatch\n");
  AssertFatal(!dec_duplicate.has_pdu_session_status, "Service Request: malformed first PDU session status must remain absent\n");
  AssertFatal(
      dec_duplicate.has_uplink_data_status && memcmp(dec_duplicate.uplink_data_status, uplink_status, sizeof(uplink_status)) == 0,
      "Service Request: first uplink data status mismatch\n");
  AssertFatal(dec_duplicate.fgsnasmessagecontainer, "Service Request: missing NAS message container after duplicate bitmaps\n");
  const OctetString *contents = &dec_duplicate.fgsnasmessagecontainer->nasmessagecontainercontents;
  AssertFatal(contents->length == sizeof(container_data) && memcmp(contents->value, container_data, sizeof(container_data)) == 0,
              "Service Request: NAS message container mismatch\n");
  free_fgs_service_request(&dec_duplicate);
}

/**
 * @brief Test NAS Deregistration Request (UE originating) enc
 */
static void test_deregistration_request_ue_originating(void)
{
  fgs_deregistration_request_ue_originating_msg original_msg = {
      .deregistrationtype =
          {
              .switchoff = NORMAL_DEREGISTRATION,
              .access_type = TGPP_ACCESS,
          },
      .naskeysetidentifier =
          {
              .tsc = NAS_KEY_SET_IDENTIFIER_NATIVE,
              .naskeysetidentifier = 0,
          },
      .fgsmobileidentity.guti =
          {
              .typeofidentity = FGS_MOBILE_IDENTITY_5G_GUTI,
              .mccdigit1 = 0,
              .mccdigit2 = 0,
              .mccdigit3 = 1,
              .mncdigit1 = 0,
              .mncdigit2 = 1,
              .mncdigit3 = 0xF,
              .amfregionid = 2,
              .amfsetid = 1,
              .amfpointer = 1,
              .tmsi = 0xB0207806,
          },
  };

  const uint8_t expected_encoded_data[] = {0x01, 0x00, 0x0B, 0xF2, 0x00, 0xF1, 0x10, 0x02, 0x00, 0x41, 0xB0, 0x20, 0x78, 0x06};
  uint8_t buffer[64] = {0};

  int encoded_length = encode_fgs_deregistration_request_ue_originating(&original_msg, buffer, sizeof(buffer));
  AssertFatal(encoded_length == sizeof(expected_encoded_data),
              "Unexpected encoded Deregistration Request length: %d\n",
              encoded_length);
  AssertFatal(memcmp(buffer, expected_encoded_data, sizeof(expected_encoded_data)) == 0,
              "Deregistration Request encoding mismatch\n");
}

/**
 * @brief Test NAS Service Accept enc/dec
 */
static void test_service_accept(void)
{
  // Dummy NAS Service Accept message
  fgs_service_accept_msg_t orig = {
      .has_psi_status = true,
      .has_psi_res = true,
      .num_errors = 1,
      .t3448 = malloc_or_fail(sizeof(*orig.t3448)),
  };
  orig.psi_status[1] = PDU_SESSION_ACTIVE;
  orig.psi_status[2] = PDU_SESSION_INACTIVE;
  orig.psi_status[3] = PDU_SESSION_ACTIVE;
  orig.psi_res[1] = REACTIVATION_FAILED;
  orig.psi_res[2] = REACTIVATION_SUCCESS;
  orig.cause[0].cause = Illegal_UE;
  orig.cause[0].pdu_session_id = 1;
  orig.t3448->value = 16;
  orig.t3448->unit = TWO_SECONDS;

  // Expected encoded data
  uint8_t expected_enc[] = {0x50, 0x02, 0x0a, 0x00, 0x26, 0x02, 0x02, 0x00, 0x72, 0x00, 0x00, 0x01, 0x03, 0x6B, 0x01, 0x10};
  uint16_t len_status = 2;
  expected_enc[9] = (len_status >> 8) & 0xFF;
  expected_enc[10] = len_status & 0xFF;

  // Buffer
  uint8_t buf[64] = {0};
  byte_array_t buffer = {.buf = &buf[0], .len = sizeof(expected_enc)};

  // Encode NAS Service Accept
  int encoded_length = encode_fgs_service_accept(&buffer, &orig);
  AssertFatal(encoded_length == sizeofArray(expected_enc), "encode_fgs_service_accept() failed\n");

  // Compare the raw encoded buffer with expected encoded data
  AssertFatal(memcmp(buffer.buf, expected_enc, buffer.len) == 0, "Encoding mismatch!\n");

  // Decode NAS Service Accept
  fgs_service_accept_msg_t dec = {0};
  int decoded_length = decode_fgs_service_accept(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgs_service_accept() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_service_accept(&orig, &dec), "test_service_accept() failed: original and decoded messages do not match\n");
  free_fgs_service_accept(&dec);
  free_fgs_service_accept(&orig);

  // The same message cut inside the PDU session reactivation result error cause IE (expected_enc[8] to [12])
  // or the T3448 value IE (expected_enc[13] to [15]) is rejected
  const size_t truncated_len[] = {9, 10, 11, 12, 14, 15};
  for (size_t i = 0; i < sizeofArray(truncated_len); i++) {
    byte_array_t truncated = {.buf = expected_enc, .len = truncated_len[i]};
    fgs_service_accept_msg_t dec_truncated = {0};
    AssertFatal(decode_fgs_service_accept(&dec_truncated, &truncated) < 0,
                "decode_fgs_service_accept() accepted the message cut to %zu octets\n",
                truncated_len[i]);
    free_fgs_service_accept(&dec_truncated);
  }

  // EAP message IE, which encode_fgs_service_accept() doesn't encode
  const uint8_t eap[] = {0x01, 0x02, 0x00, 0x04};
  uint8_t eap_enc[] = {IEI_EAPMSG, 0x00, 0x04, 0x01, 0x02, 0x00, 0x04};
  byte_array_t eap_ba = {.buf = eap_enc, .len = sizeof(eap_enc)};
  fgs_service_accept_msg_t dec_eap = {0};
  AssertFatal(decode_fgs_service_accept(&dec_eap, &eap_ba) == sizeof(eap_enc), "decode_fgs_service_accept() failed\n");
  AssertFatal(dec_eap.eap_msg.len == sizeof(eap) && memcmp(dec_eap.eap_msg.buf, eap, sizeof(eap)) == 0,
              "Service Accept: EAP message mismatch\n");
  free_fgs_service_accept(&dec_eap);

  // A malformed first reactivation result stays absent, while a later malformed status leaves the first status intact.
  // clang-format off
  uint8_t duplicate_enc[] = {
      IEI_PDU_SESSION_STATUS, 2, 0x02, 0x80, // PSI 1 and 15
      IEI_PDU_SESSION_STATUS, 1, 0x04, // Malformed repeat
      IEI_PDU_SESSION_REACT_RESULT, 0, // Malformed result
      IEI_PDU_SESSION_REACT_RESULT, 2, 0x04, 0x00, // Well-formed repeat
      IEI_T3448_VALUE, 1, 0x21,
  };
  // clang-format on
  const uint8_t status[MAX_NUM_PSI] = {[1] = PDU_SESSION_ACTIVE, [15] = PDU_SESSION_ACTIVE};
  byte_array_t duplicate = {.buf = duplicate_enc, .len = sizeof(duplicate_enc)};
  fgs_service_accept_msg_t dec_duplicate = {0};
  AssertFatal(decode_fgs_service_accept(&dec_duplicate, &duplicate) == sizeof(duplicate_enc),
              "Service Accept: duplicate bitmap length mismatch\n");
  AssertFatal(!dec_duplicate.has_psi_res, "Service Accept: malformed first reactivation result must remain absent\n");
  AssertFatal(dec_duplicate.has_psi_status && memcmp(dec_duplicate.psi_status, status, sizeof(status)) == 0,
              "Service Accept: first PDU session status mismatch\n");
  AssertFatal(dec_duplicate.t3448 && dec_duplicate.t3448->unit == ONE_MINUTE && dec_duplicate.t3448->value == 1,
              "Service Accept: T3448 mismatch after duplicate bitmaps\n");
  free_fgs_service_accept(&dec_duplicate);

  // All Service Accept IEs are optional, so an empty body decodes with no IEs set
  const byte_array_t empty = {0};
  fgs_service_accept_msg_t dec_empty = {0};
  AssertFatal(decode_fgs_service_accept(&dec_empty, &empty) == 0, "decode_fgs_service_accept() failed on empty body\n");
  AssertFatal(eq_service_accept(&dec_empty, &(fgs_service_accept_msg_t){0}) && dec_empty.eap_msg.len == 0,
              "Service Accept: empty body must have no IEs\n");
  free_fgs_service_accept(&dec_empty);
}

/** @brief Test NAS Service Reject enc/dec */
static void test_service_reject(void)
{
  // Dummy NAS Service Reject message
  fgs_service_reject_msg_t orig = {
      .cause = Illegal_UE,
      .has_psi_status = true,
      .t3446 = malloc_or_fail(sizeof(*orig.t3446)),
      .t3448 = malloc_or_fail(sizeof(*orig.t3448)),
  };
  orig.psi_status[1] = PDU_SESSION_INACTIVE; // PDU Session 1
  orig.psi_status[2] = PDU_SESSION_ACTIVE; // PDU Session 2
  orig.t3446->value = 10;
  orig.t3446->unit = TWO_SECONDS;
  orig.t3448->value = 1;
  orig.t3448->unit = ONE_MINUTE;

  // Expected encoded data
  uint8_t expected_enc[] = {0x03, 0x50, 0x02, 0x04, 0x00, 0x5F, 0x01, 0x0A, 0x6B, 0x01, 0x21};

  // Buffer
  uint8_t buf[64] = {0};
  byte_array_t buffer = {.buf = &buf[0], .len = sizeof(expected_enc)};

  // Encode NAS Service Reject
  int encoded_length = encode_fgs_service_reject(&buffer, &orig);
  AssertFatal(encoded_length == sizeofArray(expected_enc), "encode_fgs_service_reject() failed: %d != %ld\n", encoded_length, sizeofArray(expected_enc));

  // Compare the raw encoded buffer with expected encoded data
  AssertFatal(memcmp(buffer.buf, expected_enc, buffer.len) == 0, "Encoding mismatch!\n");

  // Decode NAS Service Reject
  fgs_service_reject_msg_t dec = {0};
  int decoded_length = decode_fgs_service_reject(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgs_service_reject() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_service_reject(&orig, &dec), "test_service_reject() failed: original and decoded messages do not match\n");
  free_fgs_service_reject(&dec);
  free_fgs_service_reject(&orig);

  // The same message cut inside the T3346 value IE (expected_enc[5] to [7]) or the T3448 value IE (expected_enc[8] to [10])
  // is rejected
  const size_t truncated_len[] = {6, 7, 9, 10};
  for (size_t i = 0; i < sizeofArray(truncated_len); i++) {
    byte_array_t truncated = {.buf = expected_enc, .len = truncated_len[i]};
    fgs_service_reject_msg_t dec_truncated = {0};
    AssertFatal(decode_fgs_service_reject(&dec_truncated, &truncated) < 0,
                "decode_fgs_service_reject() accepted the message cut to %zu octets\n",
                truncated_len[i]);
    free_fgs_service_reject(&dec_truncated);
  }

  // 5GMM cause, then a CAG information list IE, which encode_fgs_service_reject() doesn't encode: 16 octets announced, 1 present
  uint8_t cag_enc[] = {Illegal_UE, IEI_CAG_INFO_LIST, 0x00, 0x10, 0x01};
  byte_array_t cag_ba = {.buf = cag_enc, .len = sizeof(cag_enc)};
  fgs_service_reject_msg_t dec_cag = {0};
  AssertFatal(decode_fgs_service_reject(&dec_cag, &cag_ba) < 0, "decode_fgs_service_reject() accepted a truncated CAG list\n");
  free_fgs_service_reject(&dec_cag);

  // 5GMM cause, then an EAP message IE
  const uint8_t eap[] = {0x01, 0x02, 0x00, 0x04};
  uint8_t eap_enc[] = {Illegal_UE, IEI_EAPMSG, 0x00, 0x04, 0x01, 0x02, 0x00, 0x04};
  byte_array_t eap_ba = {.buf = eap_enc, .len = sizeof(eap_enc)};
  fgs_service_reject_msg_t dec_eap = {0};
  AssertFatal(decode_fgs_service_reject(&dec_eap, &eap_ba) == sizeof(eap_enc), "decode_fgs_service_reject() failed\n");
  AssertFatal(dec_eap.cause == Illegal_UE, "Service Reject: cause mismatch\n");
  AssertFatal(dec_eap.eap_msg && dec_eap.eap_msg->len == sizeof(eap) && memcmp(dec_eap.eap_msg->buf, eap, sizeof(eap)) == 0,
              "Service Reject: EAP message mismatch\n");
  free_fgs_service_reject(&dec_eap);

  const uint8_t status[MAX_NUM_PSI] = {[1] = PDU_SESSION_ACTIVE, [15] = PDU_SESSION_ACTIVE};
  uint8_t terminal_enc[] = {Illegal_UE, IEI_PDU_SESSION_STATUS, 2, 0x02, 0x80};
  byte_array_t terminal = {.buf = terminal_enc, .len = sizeof(terminal_enc)};
  fgs_service_reject_msg_t dec_terminal = {0};
  AssertFatal(decode_fgs_service_reject(&dec_terminal, &terminal) == sizeof(terminal_enc),
              "Service Reject: terminal bitmap length mismatch\n");
  AssertFatal(dec_terminal.has_psi_status && memcmp(dec_terminal.psi_status, status, sizeof(status)) == 0,
              "Service Reject: terminal PDU session status mismatch\n");
  free_fgs_service_reject(&dec_terminal);

  // An incomplete repeat at the end leaves the first bitmap intact.
  uint8_t repeat_no_length[] = {Illegal_UE, IEI_PDU_SESSION_STATUS, 2, 0x02, 0x80, IEI_PDU_SESSION_STATUS};
  uint8_t repeat_short[] = {Illegal_UE, IEI_PDU_SESSION_STATUS, 2, 0x02, 0x80, IEI_PDU_SESSION_STATUS, 2, 0xff};
  const byte_array_t repeats[] = {
      {.buf = repeat_no_length, .len = sizeof(repeat_no_length)},
      {.buf = repeat_short, .len = sizeof(repeat_short)},
  };
  for (size_t i = 0; i < sizeofArray(repeats); i++) {
    fgs_service_reject_msg_t msg = {0};
    AssertFatal(decode_fgs_service_reject(&msg, &repeats[i]) == (int)repeats[i].len,
                "Service Reject: incomplete repeat length mismatch\n");
    AssertFatal(msg.has_psi_status && memcmp(msg.psi_status, status, sizeof(status)) == 0,
                "Service Reject: incomplete repeat changed the first bitmap\n");
    free_fgs_service_reject(&msg);
  }

  // T3446 must still be decoded after the extension octets, including a length above the known maximum of 32.
  const uint8_t status_lengths[] = {3, 32, 33};
  const uint8_t timer[] = {IEI_T3446_VALUE, 1, 0x0a};
  for (size_t i = 0; i < sizeofArray(status_lengths); i++) {
    const uint8_t len = status_lengths[i];
    uint8_t enc[3 + 33 + sizeof(timer)] = {Illegal_UE, IEI_PDU_SESSION_STATUS, len, 0x02, 0x80};
    const size_t timer_offset = 3 + len;
    memcpy(enc + timer_offset, timer, sizeof(timer));
    byte_array_t with_extensions = {.buf = enc, .len = timer_offset + sizeof(timer)};
    fgs_service_reject_msg_t dec_extended = {0};
    AssertFatal(decode_fgs_service_reject(&dec_extended, &with_extensions) == (int)with_extensions.len,
                "Service Reject: extended bitmap length mismatch for length %u\n",
                len);
    AssertFatal(dec_extended.has_psi_status && memcmp(dec_extended.psi_status, status, sizeof(status)) == 0,
                "Service Reject: extended PDU session status mismatch for length %u\n",
                len);
    AssertFatal(dec_extended.t3446 && dec_extended.t3446->unit == TWO_SECONDS && dec_extended.t3446->value == 10,
                "Service Reject: T3446 mismatch after bitmap of length %u\n",
                len);
    free_fgs_service_reject(&dec_extended);
  }

  // Use exact-size buffers for incomplete tails so sanitizer runs can detect reads past the message.
  uint8_t missing_len[] = {Illegal_UE, IEI_T3446_VALUE, 1, 0x0a, IEI_PDU_SESSION_STATUS};
  uint8_t short_bitmap[] = {Illegal_UE, IEI_T3446_VALUE, 1, 0x0a, IEI_PDU_SESSION_STATUS, 2, 0x02};
  uint8_t short_extensions[] = {Illegal_UE, IEI_T3446_VALUE, 1, 0x0a, IEI_PDU_SESSION_STATUS, 3, 0x02, 0x80};
  const byte_array_t incomplete[] = {
      {.buf = missing_len, .len = sizeof(missing_len)},
      {.buf = short_bitmap, .len = sizeof(short_bitmap)},
      {.buf = short_extensions, .len = sizeof(short_extensions)},
  };
  for (size_t i = 0; i < sizeofArray(incomplete); i++) {
    fgs_service_reject_msg_t dec_incomplete = {0};
    AssertFatal(decode_fgs_service_reject(&dec_incomplete, &incomplete[i]) == (int)incomplete[i].len,
                "Service Reject: incomplete bitmap length mismatch for %zu-byte message\n",
                incomplete[i].len);
    AssertFatal(!dec_incomplete.has_psi_status, "Service Reject: incomplete PDU session status must be absent\n");
    AssertFatal(dec_incomplete.cause == Illegal_UE && dec_incomplete.t3446 && dec_incomplete.t3446->unit == TWO_SECONDS
                    && dec_incomplete.t3446->value == 10,
                "Service Reject: incomplete bitmap must preserve cause and T3446\n");
    free_fgs_service_reject(&dec_incomplete);
  }
}

/** @brief Test NAS Registration Reject enc/dec (plain AMF reject: cause only) */
static void test_registration_reject(void)
{
  fgs_registration_reject_msg_t orig = {
      .cause = Illegal_UE,
  };

  uint8_t expected_enc[] = {0x03};

  uint8_t buf[64] = {0};
  byte_array_t buffer = {.buf = buf, .len = sizeof(expected_enc)};

  int encoded_length = encode_fgs_registration_reject(&buffer, &orig);
  AssertFatal(encoded_length == sizeofArray(expected_enc),
              "encode_fgs_registration_reject() failed: %d != %ld\n",
              encoded_length,
              sizeofArray(expected_enc));
  AssertFatal(memcmp(buffer.buf, expected_enc, buffer.len) == 0, "Encoding mismatch!\n");

  fgs_registration_reject_msg_t dec = {0};
  int decoded_length = decode_fgs_registration_reject(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgs_registration_reject() failed\n");
  AssertFatal(eq_registration_reject(&orig, &dec),
              "test_registration_reject() failed: original and decoded messages do not match\n");
  free_fgs_registration_reject(&dec);
}

/** @brief Test NAS Authentication Failure enc/dec */
static void test_auth_failure(void)
{
  // Dummy NAS Authentication Failure message
  uint8_t afp[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  const fgmm_auth_failure_t orig = {
      .cause = Synch_failure,
      .authentication_failure_param.len = 6,
      .authentication_failure_param.buf = afp,
  };

  // Expected encoded data
  uint8_t expected_enc[] = {0x15, 0x30, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};

  // Buffer
  uint8_t buf[16] = {0};
  byte_array_t buffer = {.buf = buf, .len = sizeof(buf)};

  // Encode
  int encoded_length = encode_fgmm_auth_failure(&buffer, &orig);
  AssertFatal(encoded_length == sizeofArray(expected_enc), "encode_fgmm_auth_failure() failed\n");

  // Compare the raw encoded buffer with expected encoded data
  AssertFatal(memcmp(buffer.buf, expected_enc, encoded_length) == 0, "Encoding mismatch!\n");

  // Decode
  fgmm_auth_failure_t dec = {0};
  int decoded_length = decode_fgmm_auth_failure(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgmm_auth_failure() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_fgmm_auth_failure(&orig, &dec), "test_auth_failure() failed: original and decoded messages do not match\n");
  free_fgmm_auth_failure(&dec);
}

/** @brief Test NAS Security Mode Reject enc/dec */
static void test_security_mode_reject(void)
{
  // Dummy NAS Security Mode Reject message
  const fgs_security_mode_reject_msg orig = {
      .cause = Illegal_UE,
  };

  // Expected encoded data
  uint8_t expected_enc[] = {0x03};

  // Buffer
  uint8_t buf[8] = {0};
  byte_array_t buffer = {.buf = buf, .len = sizeof(buf)};

  // Encode
  int encoded_length = encode_fgs_security_mode_reject(&buffer, &orig);
  AssertFatal(encoded_length == sizeofArray(expected_enc), "encode_fgs_security_mode_reject() failed\n");

  // Compare the raw encoded buffer with expected encoded data
  AssertFatal(memcmp(buffer.buf, expected_enc, encoded_length) == 0, "Encoding mismatch!\n");

  // Decode
  fgs_security_mode_reject_msg dec = {0};
  int decoded_length = decode_fgs_security_mode_reject(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgs_security_mode_reject() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_sec_mode_reject(&orig, &dec), "test_sec_mode_reject() failed: original and decoded messages do not match\n");
}

/**
 * @brief Test NAS Authentication Reject enc/dec
 */
static void test_auth_reject(void)
{
  // Dummy NAS Authentication Reject message
  uint8_t dummy_eap_msg[] = {0x12, 0x34, 0x56, 0x78, 0x91, 0x01, 0x23}; // Example EAP message
  fgmm_auth_reject_msg_t orig = {
      .eap_msg.len = sizeof(dummy_eap_msg),
  };
  orig.eap_msg.buf = dummy_eap_msg;

  // Expected encoded data
  uint8_t expected_enc[] = {0x78, 0x00, 0x07, 0x12, 0x34, 0x56, 0x78, 0x91, 0x01, 0x23};

  // Buffer
  uint8_t buf[10] = {0};
  byte_array_t buffer = {.buf = buf, .len = sizeof(buf)};

  // Encode
  int encoded_length = encode_fgmm_auth_reject(&buffer, &orig);
  AssertFatal(encoded_length >= 0, "encode_fgmm_auth_reject() failed\n");

  // Compare the raw encoded buffer with expected encoded data
  AssertFatal(encoded_length == sizeof(expected_enc), "Encoded length mismatch %d != %ld \n", encoded_length, sizeof(expected_enc));
  AssertFatal(memcmp(buffer.buf, expected_enc, encoded_length) == 0, "Encoding mismatch!\n");

  // Decode
  fgmm_auth_reject_msg_t dec = {0};
  uint8_t eap_msg[1500] = {0};
  dec.eap_msg.buf = eap_msg;
  int decoded_length = decode_fgmm_auth_reject(&dec, &buffer);
  AssertFatal(decoded_length >= 0, "decode_fgmm_auth_reject() failed\n");

  // Compare original and decoded messages
  AssertFatal(eq_auth_reject(&orig, &dec), "test_auth_reject() failed: original and decoded messages do not match\n");
}

/** @brief Test the plain 5GMM header enc/dec and the 5GSM header decoder; decoding must fail on a truncated header */
static void test_msg_headers(void)
{
  const fgmm_msg_header_t mm_orig = {
      .ex_protocol_discriminator = FGS_MOBILITY_MANAGEMENT_MESSAGE,
      .security_header_type = PLAIN_5GS_MSG,
      .message_type = FGS_SERVICE_ACCEPT,
  };
  const uint8_t mm_expected[] = {FGS_MOBILITY_MANAGEMENT_MESSAGE, PLAIN_5GS_MSG, FGS_SERVICE_ACCEPT};
  uint8_t mm[sizeof(mm_expected)] = {0};
  AssertFatal(_nas_mm_msg_encode_header(&mm_orig, mm, sizeof(mm)) == sizeof(mm), "_nas_mm_msg_encode_header() failed\n");
  AssertFatal(memcmp(mm, mm_expected, sizeof(mm)) == 0, "Encoding mismatch!\n");
  fgmm_msg_header_t mm_dec = {0};
  AssertFatal(decode_5gmm_msg_header(&mm_dec, mm, sizeof(mm)) == sizeof(mm), "decode_5gmm_msg_header() failed\n");
  AssertFatal(mm_dec.ex_protocol_discriminator == mm_orig.ex_protocol_discriminator
                  && mm_dec.security_header_type == mm_orig.security_header_type && mm_dec.message_type == mm_orig.message_type,
              "5GMM header: original and decoded headers do not match\n");
  AssertFatal(decode_5gmm_msg_header(&mm_dec, mm, sizeof(mm) - 1) < 0, "decode_5gmm_msg_header() accepted a truncated header\n");

  const uint8_t sm[] = {FGS_SESSION_MANAGEMENT_MESSAGE, 1, 0, FGS_PDU_SESSION_ESTABLISHMENT_ACC};
  fgsm_msg_header_t sm_header = {0};
  AssertFatal(decode_5gsm_msg_header(&sm_header, sm, sizeof(sm)) == sizeof(sm)
                  && sm_header.message_type == FGS_PDU_SESSION_ESTABLISHMENT_ACC,
              "decode_5gsm_msg_header() failed\n");
  AssertFatal(decode_5gsm_msg_header(&sm_header, sm, sizeof(sm) - 1) < 0, "decode_5gsm_msg_header() accepted a truncated header\n");
}

/**
 * @brief Test NAS Configuration Update Command enc/dec, with IEs the UE skips
 */
static void test_configuration_update_command(void)
{
  fgmm_configuration_update_command_t orig = {
      .ack_requested = true,
      .guti = calloc_or_fail(1, sizeof(*orig.guti)),
  };
  orig.guti->guti.spare = 0b1111;
  orig.guti->guti.typeofidentity = FGS_MOBILE_IDENTITY_5G_GUTI;
  orig.guti->guti.mccdigit1 = 2;
  orig.guti->guti.mccdigit2 = 0;
  orig.guti->guti.mccdigit3 = 8;
  orig.guti->guti.mncdigit1 = 9;
  orig.guti->guti.mncdigit2 = 9;
  orig.guti->guti.mncdigit3 = 0xf;
  orig.guti->guti.amfregionid = 0x01;
  orig.guti->guti.amfsetid = 0x01;
  orig.guti->guti.amfpointer = 0x01;
  orig.guti->guti.tmsi = 0x12345678;

  uint8_t buf[64] = {0};
  byte_array_t buffer = {.buf = buf, .len = sizeof(buf)};
  int encoded_length = encode_fgmm_configuration_update_command(&buffer, &orig);
  AssertFatal(encoded_length == 1 + 14, "encode_fgmm_configuration_update_command() failed (%d)\n", encoded_length);
  AssertFatal(buf[0] == 0xd1, "Configuration update indication mismatch: 0x%02x\n", buf[0]);

  // IEs not used by the UE (Local time zone, Full name for network) follow the 5G-GUTI: decoding stops there
  const uint8_t unused[] = {0x46, 0x40, 0x43, 0x02, 0xaa, 0xbb};
  memcpy(buf + encoded_length, unused, sizeof(unused));
  buffer.len = encoded_length + sizeof(unused);

  fgmm_configuration_update_command_t dec = {0};
  int decoded_length = decode_fgmm_configuration_update_command(&dec, &buffer);
  AssertFatal(decoded_length == encoded_length, "decode_fgmm_configuration_update_command() failed (%d)\n", decoded_length);
  AssertFatal(eq_fgmm_configuration_update_command(&orig, &dec),
              "test_configuration_update_command() failed: original and decoded messages do not match\n");

  // truncated 5G-GUTI: treated as not present (TS 24.501 7.7.1), the indication is kept
  byte_array_t trunc_buffer = {.buf = buf, .len = encoded_length - 1};
  fgmm_configuration_update_command_t trunc = {0};
  decoded_length = decode_fgmm_configuration_update_command(&trunc, &trunc_buffer);
  AssertFatal(decoded_length == 1, "truncated 5G-GUTI: unexpected decoded length %d\n", decoded_length);
  AssertFatal(trunc.ack_requested && trunc.guti == NULL, "truncated 5G-GUTI not treated as not present\n");

  // syntactically incorrect 5G-GUTI (type of identity SUCI): treated as not present, the indication is kept
  uint8_t bad_guti[1 + 14];
  memcpy(bad_guti, buf, sizeof(bad_guti));
  bad_guti[1 + 3] = 0xf1;
  byte_array_t bad_buffer = {.buf = bad_guti, .len = sizeof(bad_guti)};
  fgmm_configuration_update_command_t bad = {0};
  decoded_length = decode_fgmm_configuration_update_command(&bad, &bad_buffer);
  AssertFatal(decoded_length == 1, "incorrect 5G-GUTI: unexpected decoded length %d\n", decoded_length);
  AssertFatal(bad.ack_requested && !bad.registration_requested && bad.guti == NULL, "incorrect 5G-GUTI not treated as not present\n");

  // repeated IEs: only the first one is handled (TS 24.501 7.6.3)
  uint8_t rep[1 + 1 + 14 + 14];
  rep[0] = buf[0];
  rep[1] = 0xd2; // second Configuration update indication: registration requested
  memcpy(rep + 2, buf + 1, 14);
  memcpy(rep + 2 + 14, buf + 1, 14); // second 5G-GUTI with another TMSI
  rep[sizeof(rep) - 1] ^= 0xff;
  byte_array_t rep_buffer = {.buf = rep, .len = sizeof(rep)};
  fgmm_configuration_update_command_t first = {0};
  decoded_length = decode_fgmm_configuration_update_command(&first, &rep_buffer);
  AssertFatal(decoded_length == 2 + 14, "repeated IEs: unexpected decoded length %d\n", decoded_length);
  AssertFatal(eq_fgmm_configuration_update_command(&orig, &first), "repeated IEs: the first occurrence was not kept\n");

  free_fgmm_configuration_update_command(&first);
  free_fgmm_configuration_update_command(&bad);
  free_fgmm_configuration_update_command(&trunc);
  free_fgmm_configuration_update_command(&dec);
  free_fgmm_configuration_update_command(&orig);
}

int main()
{
  // Initialize logging system
  logInit();
  // Set logging level for NAS to show INFO messages
  set_log(NAS, OAILOG_DEBUG);
  // Tests list
  test_regression_registration_accept();
  test_service_request();
  test_deregistration_request_ue_originating();
  test_service_accept();
  test_service_reject();
  test_registration_reject();
  test_auth_failure();
  test_auth_reject();
  test_security_mode_reject();
  test_msg_headers();
  test_configuration_update_command();
  return 0;
}
