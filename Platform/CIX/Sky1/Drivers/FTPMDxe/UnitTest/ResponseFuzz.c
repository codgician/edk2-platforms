/** @file
  Feed TA response bytes/status/size through production SubmitCommand.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "DriverHarness.h"
#include <IndustryStandard/Tpm20.h>

int
LLVMFuzzerTestOneInput (
  const uint8_t  *Data,
  size_t         Size
  )
{
  if (Size < 14) {
    return 0;
  }

  TestReset ();
  TestRequire (TestStart () == EFI_SUCCESS);
  UINT8  Command[10];
  UINT8  Output[TEST_TPM_MAX + 2];
  TestHeader (Command, TPM_ST_NO_SESSIONS, sizeof (Command));
  memset (Output, 0xA5, sizeof (Output));
  uint64_t  Reported = 0;
  memcpy (&Reported, Data, sizeof (Reported));
  UINT32  Capacity         = ((UINT32)Data[8] | ((UINT32)Data[9] << 8)) % (TEST_TPM_MAX + 1);
  UINT32  OriginalCapacity = Capacity;
  switch (Data[10] % 4) {
    case 0: Mock.InvokeResult = TEEC_SUCCESS;
      break;
    case 1: Mock.InvokeResult = TEEC_ERROR_SHORT_BUFFER;
      break;
    case 2: Mock.InvokeResult = TEEC_ERROR_TARGET_DEAD;
      break;
    default: Mock.InvokeResult = TEEC_ERROR_GENERIC;
      break;
  }

  Mock.ResponseBytes = Size - 14 < TEST_TPM_MAX ? Size - 14 : TEST_TPM_MAX;
  memset (Mock.Response, 0, sizeof (Mock.Response));
  memcpy (Mock.Response, Data + 14, Mock.ResponseBytes);
  // Structured modes keep valid frames and exact boundary cases reachable.
  if (((Data[11] & 1) != 0) && (Mock.ResponseBytes >= 10)) {
    TestHeader (
                Mock.Response,
                (Data[12] & 1) ? TPM_ST_SESSIONS : TPM_ST_NO_SESSIONS,
                (UINT32)Mock.ResponseBytes
                );
  }

  if ((Data[11] & 2) != 0) {
    Reported = Mock.ResponseBytes;
  }

  Mock.ReturnedSize        = Reported;
  Mock.CallerOutput        = Output + 1;
  EFI_STATUS  Status     = Mock.Protocol->SubmitCommand (Mock.Protocol, sizeof (Command), Command, &Capacity, Output + 1);
  UINT32      HeaderSize = ((UINT32)Mock.Response[2] << 24) | ((UINT32)Mock.Response[3] << 16) |
                           ((UINT32)Mock.Response[4] << 8) | Mock.Response[5];
  UINT16   Tag   = ((UINT16)Mock.Response[0] << 8) | Mock.Response[1];
  BOOLEAN  Valid = Reported >= 10 && Reported <= OriginalCapacity &&
                   HeaderSize == Reported && (Tag == TPM_ST_SESSIONS || Tag == TPM_ST_NO_SESSIONS);
  if ((Mock.InvokeResult == TEEC_SUCCESS) && Valid) {
    TestRequire (Status == EFI_SUCCESS && Capacity == Reported);
    TestRequire (memcmp (Output + 1, Mock.Response, Capacity) == 0);
  } else if ((Mock.InvokeResult == TEEC_ERROR_SHORT_BUFFER) && (Reported > OriginalCapacity) &&
             (Reported >= 10) && (Reported <= TEST_TPM_MAX))
  {
    TestRequire (Status == EFI_BUFFER_TOO_SMALL && Capacity == Reported);
  } else {
    TestRequire (Status == EFI_DEVICE_ERROR && Capacity == 0);
  }

  if (Status != EFI_SUCCESS) {
    TestRequire (Output[1] == 0xA5);
  }

  TestRequire (Output[0] == 0xA5 && Output[OriginalCapacity + 1] == 0xA5);
  TestRequire (IsZeroBuffer (Mock.SavedResponse, TEST_TPM_MAX));
  return 0;
}
