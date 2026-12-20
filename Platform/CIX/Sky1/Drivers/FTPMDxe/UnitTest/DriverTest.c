/** @file
  Security regressions at the real fTPM protocol boundary.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "DriverHarness.h"
#include <IndustryStandard/Tpm20.h>
#include <Library/Tpm2CommandLib.h>

STATIC UINT8  mCommand[TEST_TPM_MAX + 1];
STATIC UINT8  mOutput[TEST_TPM_MAX + 2];

/** Diagnostics carry fixed text plus a status; count the emitted lines. **/
STATIC UINTN
SerialLines (
  VOID
  )
{
  UINTN        Lines = 0;
  CONST CHAR8  *Text = TestSerial;

  while ((Text = strstr (Text, "\r\n")) != NULL) {
    Lines++;
    Text += 2;
  }

  return Lines;
}

STATIC int
Before (
  void  **State
  )
{
  TestReset ();
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_non_null (TestProtocol);
  memset (mCommand, 0x71, sizeof (mCommand));
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  memset (mOutput, 0xA5, sizeof (mOutput));
  TestCallerOutput = mOutput + 1;
  return 0;
}

STATIC EFI_STATUS
Submit (
  UINT32  *Size
  )
{
  return TestProtocol->SubmitCommand (TestProtocol, 10, mCommand, Size, mOutput + 1);
}

STATIC void
ResponseLengths (
  void  **State
  )
{
  CONST UINTN  Lengths[] = { 0, 1, 9, 10, 32, 33, MAX_UINT32, (UINTN)MAX_UINT32 + 1 };

  for (UINTN Index = 0; Index < sizeof (Lengths) / sizeof (Lengths[0]); Index++) {
    UINT32  Capacity = 32;
    UINTN   Length   = Lengths[Index];
    TestReturnedSize  = Length;
    TestResponseBytes = 32;
    TestHeader (TestResponse, TPM_ST_NO_SESSIONS, (UINT32)Length);
    memset (mOutput, 0xA5, sizeof (mOutput));
    EFI_STATUS  Status = Submit (&Capacity);
    if ((Length == 10) || (Length == 32)) {
      assert_int_equal (Status, EFI_SUCCESS);
      assert_int_equal (Capacity, Length);
      assert_memory_equal (mOutput + 1, TestResponse, Length);
    } else {
      assert_int_equal (Status, EFI_DEVICE_ERROR);
      assert_int_equal (Capacity, 0);
      for (UINTN Byte = 0; Byte < sizeof (mOutput); Byte++) {
        assert_int_equal (mOutput[Byte], 0xA5);
      }
    }

    assert_int_equal (mOutput[0], 0xA5);
    assert_int_equal (mOutput[33], 0xA5);
  }
}

STATIC void
ResponseHeaders (
  void  **State
  )
{
  CONST UINT16  Tags[] = { TPM_ST_NO_SESSIONS, TPM_ST_SESSIONS, 0, 0x8003, 0xFFFF };

  for (UINTN Index = 0; Index < sizeof (Tags) / sizeof (Tags[0]); Index++) {
    UINT32  Capacity = 32;
    TestHeader (TestResponse, Tags[Index], 10);
    assert_int_equal (Submit (&Capacity), Index < 2 ? EFI_SUCCESS : EFI_DEVICE_ERROR);
  }

  for (UINT32 Size = 0; Size <= 11; Size++) {
    UINT32  Capacity = 32;
    TestHeader (TestResponse, TPM_ST_NO_SESSIONS, Size);
    assert_int_equal (Submit (&Capacity), Size == 10 ? EFI_SUCCESS : EFI_DEVICE_ERROR);
  }
}

STATIC void
ResponseMaximumAndEmptyWrite (
  void  **State
  )
{
  UINT32  Capacity = MAX_UINT32;

  TestResponseBytes = TEST_TPM_MAX;
  TestReturnedSize  = TEST_TPM_MAX;
  memset (TestResponse, 0x3C, sizeof (TestResponse));
  TestHeader (TestResponse, TPM_ST_SESSIONS, TEST_TPM_MAX);
  assert_int_equal (Submit (&Capacity), EFI_SUCCESS);
  assert_int_equal (Capacity, TEST_TPM_MAX);
  assert_memory_equal (mOutput + 1, TestResponse, TEST_TPM_MAX);
  assert_int_equal (mOutput[TEST_TPM_MAX + 1], 0xA5);
  TestResponseBytes = 0;
  TestReturnedSize  = 10;
  Capacity          = 32;
  memset (mOutput, 0xA5, sizeof (mOutput));
  assert_int_equal (Submit (&Capacity), EFI_DEVICE_ERROR);
  assert_int_equal (Capacity, 0);
  assert_int_equal (mOutput[1], 0xA5);
}

STATIC void
CommandBoundaries (
  void  **State
  )
{
  CONST UINT32  Sizes[] = { 0, 1, 9, 10, TEST_TPM_MAX, TEST_TPM_MAX + 1, MAX_UINT32 };

  for (UINTN Index = 0; Index < sizeof (Sizes) / sizeof (Sizes[0]); Index++) {
    UINT32  Capacity = 32;
    UINT32  Size     = Sizes[Index];
    UINTN   Calls    = TestInvocations;
    TestHeader (mCommand, TPM_ST_NO_SESSIONS, Size);
    EFI_STATUS  Status = TestProtocol->SubmitCommand (TestProtocol, Size, mCommand, &Capacity, mOutput + 1);
    BOOLEAN     Valid  = Size >= 10 && Size <= TEST_TPM_MAX;
    assert_int_equal (Status, Valid ? EFI_SUCCESS : EFI_INVALID_PARAMETER);
    assert_int_equal (TestInvocations, Calls + (Valid ? 1 : 0));
  }

  UINT32  Capacity = 32;
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 11);
  UINTN  Calls = TestInvocations;
  assert_int_equal (Submit (&Capacity), EFI_INVALID_PARAMETER);
  assert_int_equal (TestInvocations, Calls);
}

STATIC void
PointerContracts (
  void  **State
  )
{
  UINT32  Size  = 32;
  UINTN   Calls = TestInvocations;

  assert_int_equal (TestProtocol->SubmitCommand (TestProtocol, 10, NULL, &Size, mOutput), EFI_INVALID_PARAMETER);
  assert_int_equal (TestProtocol->SubmitCommand (TestProtocol, 10, mCommand, NULL, mOutput), EFI_INVALID_PARAMETER);
  assert_int_equal (TestProtocol->SubmitCommand (TestProtocol, 10, mCommand, &Size, NULL), EFI_INVALID_PARAMETER);
  Size             = 0;
  TestInvokeResult = TEEC_ERROR_SHORT_BUFFER;
  TestReturnedSize = 10;
  assert_int_equal (TestProtocol->SubmitCommand (TestProtocol, 10, mCommand, &Size, NULL), EFI_BUFFER_TOO_SMALL);
  assert_int_equal (Size, 10);
  assert_int_equal (TestInvocations, Calls + 1);
}

STATIC void
ShortBuffer (
  void  **State
  )
{
  CONST UINTN  Sizes[] = { 0, 9, 10, 33, TEST_TPM_MAX, TEST_TPM_MAX + 1, MAX_UINT32, (UINTN)MAX_UINT32 + 1 };

  TestInvokeResult = TEEC_ERROR_SHORT_BUFFER;
  for (UINTN Index = 0; Index < sizeof (Sizes) / sizeof (Sizes[0]); Index++) {
    UINT32  Capacity = 32;
    TestReturnedSize = Sizes[Index];
    BOOLEAN  Valid = Sizes[Index] > Capacity && Sizes[Index] <= TEST_TPM_MAX;
    assert_int_equal (Submit (&Capacity), Valid ? EFI_BUFFER_TOO_SMALL : EFI_DEVICE_ERROR);
    assert_int_equal (Capacity, Valid ? Sizes[Index] : 0);
    for (UINTN Byte = 0; Byte < sizeof (mOutput); Byte++) {
      assert_int_equal (mOutput[Byte], 0xA5);
    }
  }
}

STATIC void
TaErrors (
  void  **State
  )
{
  CONST TEEC_Result  Results[] = {
    TEEC_ERROR_GENERIC,     TEEC_ERROR_OUT_OF_MEMORY,
    TEEC_ERROR_TARGET_DEAD, TEEC_ERROR_COMMUNICATION, TEEC_ERROR_BAD_STATE
  };

  for (UINTN Index = 0; Index < sizeof (Results) / sizeof (Results[0]); Index++) {
    Before (State);
    UINT32  Size = 32;
    TestInvokeResult = Results[Index];
    assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
    assert_int_equal (Size, 0);
    for (UINTN Byte = 0; Byte < sizeof (mOutput); Byte++) {
      assert_int_equal (mOutput[Byte], 0xA5);
    }

    assert_int_equal (TestProtocol->GetFTPMStatus (TestProtocol), Index < 2);
  }
}

STATIC void
SecretIsolation (
  void  **State
  )
{
  TestCheckZeroResponse   = TRUE;
  UINT32  Size = 32;
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_true (IsZeroBuffer (TestSavedResponse, TEST_TPM_MAX));
  assert_int_equal (mCommand[9], 0);
  assert_int_equal (mCommand[10], 0x71);
  TestInvokeResult = TEEC_ERROR_GENERIC;
  Size             = 32;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_true (IsZeroBuffer (TestSavedResponse, TEST_TPM_MAX));
  TestInvokeResult = TEEC_ERROR_SHORT_BUFFER;
  TestReturnedSize = 64;
  Size             = 32;
  assert_int_equal (Submit (&Size), EFI_BUFFER_TOO_SMALL);
  assert_true (IsZeroBuffer (TestSavedResponse, TEST_TPM_MAX));
}

STATIC void
CloseSuccessTwice (
  void  **State
  )
{
  assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
  UINTN  Writes = TestVariableWrites;
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
  assert_true (TestCloseSawReadinessRevoked);
  assert_false (TestSessionStillOpen ());
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_int_equal (TestProtocol->FTPMOpenSession (TestProtocol), EFI_UNSUPPORTED);
  UINT32  Size = 32;
  assert_int_equal (Submit (&Size), EFI_NOT_READY);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
  assert_int_equal (TestVariableWrites, Writes);
}

STATIC void
CloseFailureReturns (
  void  **State
  )
{
  CONST TEEC_Result  Failures[] = {
    TEEC_ERROR_GENERIC, TEEC_ERROR_OUT_OF_MEMORY,
    TEEC_ERROR_COMMUNICATION, TEEC_ERROR_BUSY
  };
  UINTN   Index;
  UINTN   Writes;
  UINT32  Size;

  for (Index = 0; Index < sizeof (Failures) / sizeof (Failures[0]); Index++) {
    Before (State);
    TestCloseResult = Failures[Index];
    Writes          = TestVariableWrites;
    TestExitBootServices ();
    assert_false (TestHalted);
    assert_int_equal (TestCheckedCloses, 1);
    assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
    assert_true (TestCloseSawReadinessRevoked);
    assert_true (TestSessionStillOpen ());
    Size = 32;
    assert_int_equal (Submit (&Size), EFI_NOT_READY);
    TestExitBootServices ();
    assert_int_equal (TestCheckedCloses, 2);
    assert_true (TestSessionStillOpen ());
    assert_int_equal (SerialLines (), 2);
    assert_int_equal (TestConsoleWrites, 0);
    assert_int_equal (TestVariableWrites, Writes);
    TestCloseResult = TEEC_SUCCESS;
    TestExitBootServices ();
    assert_int_equal (TestCheckedCloses, 3);
    assert_false (TestSessionStillOpen ());
    assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
    TestExitBootServices ();
    assert_int_equal (TestCheckedCloses, 3);
  }
}

STATIC void
InstallFailureCleanup (
  void  **State
  )
{
  TestReset ();
  TestInstallResult = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_null (TestProtocol);
  assert_int_equal (TestCheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
  assert_int_equal (TestCapExtends, 8);
  assert_int_equal (TestInvocations, 9);
  assert_false (TestPrivateReady ());
  assert_true (IsZeroBuffer (TestSavedResponse, TEST_TPM_MAX));
  assert_int_equal (SerialLines (), 3);
}

STATIC void
InstallAndCloseFailureRetainsResident (
  void  **State
  )
{
  TestReset ();
  TestInstallResult = EFI_OUT_OF_RESOURCES;
  TestCloseResult = TEEC_ERROR_COMMUNICATION;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_false (TestHalted);
  assert_null (TestProtocol);
  assert_true (TestSessionStillOpen ());
  assert_int_equal (TestCheckedCloses, 0);
  assert_int_equal (SerialLines (), 3);
  assert_int_equal (TestConsoleWrites, 3);
  TestExitBootServices ();
  assert_true (TestCloseSawReadinessRevoked);
  assert_true (TestSessionStillOpen ());
  assert_int_equal (TestCheckedCloses, 1);
  assert_int_equal (SerialLines (), 4);
  TestAtEbs = FALSE;
  TestCloseResult = TEEC_SUCCESS;
  TestExitBootServices ();
  assert_false (TestSessionStillOpen ());
}

STATIC void
InstallFailureCapRevokes (
  void  **State
  )
{
  // Case 0: discovery fails; 1: malformed discovery frame; 2-9: PCR n-2 fails.
  for (UINTN Case = 0; Case < 10; Case++) {
    TestReset ();
    TestInstallResult      = EFI_OUT_OF_RESOURCES;
    TestCapDiscoveryResult = (Case == 0) ? TEEC_ERROR_COMMUNICATION : TEEC_SUCCESS;
    TestCapMalformedFrame  = (Case == 1);
    TestCapResult          = (Case >= 2) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
    TestCapFailPcr         = (Case >= 2) ? Case - 2 : 0;
    assert_int_equal (TestStart (), EFI_SUCCESS);
    assert_false (TestHalted);
    assert_null (TestProtocol);
    assert_int_equal (TestCapExtends, (Case >= 2) ? Case - 1 : 0);
    // A discovery transport error already made the session unusable; the
    // TA revocation is still sent on the open session.
    assert_int_equal (TestTaRevokes, 1);
    assert_false (TestPrivateReady ());
    assert_non_null (strstr (TestSerial, "TPM FTPMDxe: TPM revoked for this boot (PCR cap unproven after protocol installation failed), "
                                         "TA revoke 0x0/4, session held ("));
    assert_int_equal (SerialLines (), 4);
    assert_non_null (strstr (TestStatusVariable, " start=unpublished warned=0 probe=0x0/4/0x0 probe-data=- held=1 "
                                                 "revoked=\"PCR cap unproven after protocol installation failed\" ta-revoke=0x0/4\r\n"));
    TestExitBootServices ();
    assert_int_equal (TestCheckedCloses, 0);
    assert_true (TestSessionStillOpen ());
    assert_int_equal (TestCapExtends, (Case >= 2) ? Case - 1 : 0);
  }
}

/** A revoked, published session refuses every command and is held at EBS. **/
STATIC VOID
AssertRevokedAndHeld (
  CONST CHAR8  *Fields
  )
{
  TPML_PCR_SELECTION  Pcrs;
  CHAR8               Expected[256];
  UINT32              Size = 32;
  UINTN               Invocations = TestInvocations;
  UINTN               Revokes = TestTaRevokes;

  assert_false (TestHalted);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_false (TestPrivateReady ());
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (Submit (&Size), EFI_NOT_READY);
  assert_int_equal (Tpm2GetCapabilityPcrs (&Pcrs), EFI_NOT_READY);
  assert_int_equal (TestInvocations, Invocations);
  // One-way: a second request keeps the first reason and calls nothing.
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "second reason", EFI_ABORTED), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, Revokes);
  assert_null (strstr (TestSerial, "second reason"));

  TestReadyToBoot ();
  TestExitBootServices ();
  assert_false (TestHalted);
  assert_int_equal (TestCheckedCloses, 0);
  assert_true (TestSessionStillOpen () == (strstr (Fields, "held=1") != NULL));
  assert_non_null (strstr (TestAcpiStatusText (), "FTPM stage=ebs-held "));
  snprintf (Expected, sizeof (Expected), " %s\n", Fields);
  assert_non_null (strstr (TestAcpiStatusText (), Expected));
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
}

STATIC void
RevokeTaAcknowledges (
  void  **State
  )
{
  FTPM_START_FAILURE  Failure;
  UINT32              Size = 32;

  // Tcg2Dxe could not prove its PCR cap on a healthy, published session.
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR cap failed, protection unproven", EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, 1);
  assert_string_equal (
                       TestSerial,
                       "TPM FTPMDxe: TPM revoked for this boot (PCR cap failed, protection unproven), TA revoke 0x0/4, "
                       "session held (Device Error)\r\n"
                       );
  assert_int_equal (TestConsoleWrites, 1);
  assert_string_equal (
                       TestStatusVariable,
                       "client=Success open=0x0/4 session=open commands=1 failures=0 last-failure=0x0/0 "
                       "open-attempts=1 opens=0x0/4 start=ok warned=0 probe=0x0/4/0x0 probe-data=- held=1 "
                       "revoked=\"PCR cap failed, protection unproven\" ta-revoke=0x0/4\r\n"
                       );

  // The boot manager warns with the reason; the start itself succeeded.
  memset (&Failure, 0xA5, sizeof (Failure));
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
  assert_int_equal (Failure.ClientStatus, EFI_SUCCESS);
  assert_int_equal (Failure.OpenResult, TEEC_SUCCESS);
  assert_string_equal (Failure.RevokeReason, "PCR cap failed, protection unproven");
  assert_non_null (strstr (TestStatusVariable, " start=ok warned=1 "));
  AssertRevokedAndHeld ("held=1 revoked=\"PCR cap failed, protection unproven\" ta-revoke=0x0/4");
  assert_string_equal (
                       TestAcpiStatusText (),
                       "FTPM stage=ebs-held client=Success open=0x0/4 commands=1 failures=0 first-failure=0x0/0 "
                       "closes=0 close=0x0 client-broken=0 broken-call=0 broken-rpcs=0 "
                       "rejects=0 first-reject=\"-\" value=0x0 status=0x0 "
                       "open-attempts=1 opens=0x0/4 start=ok warned=1 probe=0x0/4/0x0 probe-data=- held=1 "
                       "revoked=\"PCR cap failed, protection unproven\" ta-revoke=0x0/4\n"
                       );
  assert_int_equal (((CONST EFI_ACPI_DESCRIPTION_HEADER *)TestAcpiStatusText () - 1)->Revision, 4);
}

STATIC void
RevokeTaRefuses (
  void  **State
  )
{
  // The TA call fails: the transport still refuses and the session is held.
  TestTaRevokeResult = TEEC_ERROR_GENERIC;
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR cap failed, protection unproven", EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, 1);
  AssertRevokedAndHeld ("held=1 revoked=\"PCR cap failed, protection unproven\" ta-revoke=0xFFFF0000/4");
}

STATIC void
RevokeTaDead (
  void  **State
  )
{
  UINT32  Size = 32;

  // The instance died mid-boot: its commands fail, then the revocation does.
  TestInvokeResult = TEEC_ERROR_TARGET_DEAD;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  TestTaRevokeResult = TEEC_ERROR_TARGET_DEAD;
  TestTaRevokeOrigin = TEEC_ORIGIN_TEE;
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR bank discovery failed, protection unproven", EFI_NOT_READY), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, 1);
  AssertRevokedAndHeld ("held=1 revoked=\"PCR bank discovery failed, protection unproven\" ta-revoke=0xFFFF3024/3 ta=dead");
}

STATIC void
RevokeAfterTransportError (
  void  **State
  )
{
  UINT32  Size = 32;

  // A broken transport (no TA reply) already refuses; the TA is still told.
  TestInvokeResult = TEEC_ERROR_COMMUNICATION;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  TestInvokeResult   = TEEC_SUCCESS;
  TestTaRevokeResult = TEEC_ERROR_COMMUNICATION;
  TestTaRevokeOrigin = TEEC_ORIGIN_COMMS;
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR cap failed, protection unproven", EFI_NOT_READY), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, 1);
  AssertRevokedAndHeld ("held=1 revoked=\"PCR cap failed, protection unproven\" ta-revoke=0xFFFF000E/2");
}

STATIC void
RevokeWithoutSession (
  void  **State
  )
{
  // No TA session (open or client failure): nothing to call or hold.
  for (UINTN Case = 0; Case < 2; Case++) {
    TestReset ();
    if (Case == 0) {
      TestOpenResult = TEEC_ERROR_ITEM_NOT_FOUND;
    } else {
      TestClientResult = EFI_UNSUPPORTED;
    }

    assert_int_equal (TestStart (), EFI_SUCCESS);
    assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR cap failed, protection unproven", EFI_DEVICE_ERROR), EFI_SUCCESS);
    assert_int_equal (TestTaRevokes, 0);
    assert_non_null (strstr (TestSerial, "TPM revoked for this boot (PCR cap failed, protection unproven), no TA session (Device Error)\r\n"));
    AssertRevokedAndHeld ("held=0 revoked=\"PCR cap failed, protection unproven\" ta-revoke=-");
  }
}

STATIC void
RevokeDuringCommand (
  void  **State
  )
{
  UINT32  Size = 32;

  // Never re-enter the OP-TEE client: the TA call is skipped, the rest holds.
  TestRevokeDuringCommand = TRUE;
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  TestRevokeDuringCommand = FALSE;
  assert_int_equal (TestTaRevokes, 0);
  AssertRevokedAndHeld ("held=1 revoked=\"nested revocation\" ta-revoke=0xFFFF000D/1");
}

STATIC void
RevokeAtExitBootServices (
  void  **State
  )
{
  UINTN  Writes;
  UINTN  Console;

  // Tcg2Dxe's final measurements fail their cap inside ExitBootServices:
  // serial and OEMF only, then the session is held.
  TestReadyToBoot ();
  Writes  = TestVariableWrites;
  Console = TestConsoleWrites;
  TestBeforeExitBootServices ();
  TestAtEbs = TRUE;
  assert_int_equal (TestProtocol->Revoke (TestProtocol, "PCR cap failed, protection unproven", EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_int_equal (TestTaRevokes, 1);
  assert_int_equal (TestVariableWrites, Writes);
  assert_int_equal (TestConsoleWrites, Console);
  assert_non_null (strstr (TestAcpiStatusText (), " held=1 revoked=\"PCR cap failed, protection unproven\" ta-revoke=0x0/4\n"));
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
  assert_non_null (strstr (TestAcpiStatusText (), "FTPM stage=ebs-held "));
}

STATIC void
RevokeLongReason (
  void  **State
  )
{
  CHAR8  Reason[200];

  // Every field still fits both records.
  memset (Reason, 'r', sizeof (Reason) - 1);
  Reason[sizeof (Reason) - 1] = 0;
  TestTaRevokeResult = TEEC_ERROR_TARGET_DEAD;
  TestReadyToBoot ();
  assert_int_equal (TestProtocol->Revoke (TestProtocol, Reason, EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_non_null (strstr (TestStatusVariable, "\" ta-revoke=0xFFFF3024/4 ta=dead\r\n"));
  assert_non_null (strstr (TestAcpiStatusText (), "\" ta-revoke=0xFFFF3024/4 ta=dead\n"));
}

STATIC void
InstallFailureAbsentTaSkipsCap (
  void  **State
  )
{
  TestReset ();
  TestOpenResult = TEEC_ERROR_ITEM_NOT_FOUND;
  TestInstallResult = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_false (TestHalted);
  assert_null (TestProtocol);
  assert_false (TestSessionStillOpen ());
  assert_false (TestPrivateReady ());
  assert_int_equal (TestInvocations, 0);
  assert_int_equal (TestCapExtends, 0);
  assert_int_equal (SerialLines (), 2);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
}

STATIC void
OpenFailure (
  void  **State
  )
{
  TestReset ();
  TestOpenResult = TEEC_ERROR_GENERIC;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_int_equal (SerialLines (), 1);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
}

STATIC void
EventRegistrationFailure (
  void  **State
  )
{
  TestReset ();
  TestEventResult = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_OUT_OF_RESOURCES);
  assert_null (TestProtocol);
  assert_int_equal (SerialLines (), 1);
}

STATIC void
LateEventRegistrationFailure (
  void  **State
  )
{
  // A failed second registration must not leave the first event pointing
  // into an image that is about to be unloaded.
  TestReset ();
  TestEventResult   = EFI_OUT_OF_RESOURCES;
  TestEventFailCall = 2;
  assert_int_equal (TestStart (), EFI_OUT_OF_RESOURCES);
  assert_null (TestProtocol);
  assert_int_equal (TestClosedEvents, 1);
  assert_int_equal (TestInvocations, 0);
  assert_int_equal (SerialLines (), 1);
}

STATIC void
InitializationDiagnostics (
  void  **State
  )
{
  TestReset ();
  TestClientResult = EFI_DEVICE_ERROR;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_int_equal (SerialLines (), 1);
  assert_int_equal (TestConsoleWrites, 1);
  TestReset ();
  TestReadyEventResult = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_int_equal (SerialLines (), 1);
}

STATIC void
FinalMeasurementBeforeClose (
  void  **State
  )
{
  // DXE Core signals BeforeExitBootServices before accepting the map key;
  // Tcg2Dxe's TPL_NOTIFY final measurements then run on serial-only output.
  UINT32  Size = 32;
  TestBeforeExitBootServices ();
  assert_true (TestSerialOnly);
  TestAtEbs               = TRUE;
  TestCheckZeroResponse   = TRUE;
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_int_equal (TestInvocations, 1);
  assert_int_equal (TestCheckedCloses, 0);
  assert_int_equal (TestVariableWrites, 1);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
  assert_int_equal (TestVariableWrites, 1);
}


STATIC void
DiagnosticsBeforeEbs (
  void  **State
  )
{
  UINT32  Size = 32;

  TestInvokeResult = TEEC_ERROR_GENERIC;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  TestReadyToBoot ();
  assert_int_equal (TestVariableWrites, 2);
  assert_int_equal (TestLastDiagnosticCommands, 1);
  assert_int_equal (TestLastDiagnosticFailures, 1);
  TestExitBootServices ();
  assert_int_equal (TestVariableWrites, 2);
}


STATIC void
CapabilityConsumer (
  void  **State
  )
{
  TPMS_CAPABILITY_DATA  Capability;
  TPMI_YES_NO           More = 0xA5;

  memset (&Capability, 0xA5, sizeof (Capability));
  TestReturnedSize = MAX_UINT32;
  TestHeader (TestResponse, TPM_ST_NO_SESSIONS, MAX_UINT32);
  assert_int_equal (Tpm2GetCapability (TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 1, &More, &Capability), EFI_DEVICE_ERROR);
  assert_int_equal (More, 0xA5);
  assert_int_equal (((UINT8 *)&Capability)[0], 0xA5);
  TestReturnedSize  = 19;
  TestResponseBytes = 19;
  TestHeader (TestResponse, TPM_ST_NO_SESSIONS, 19);
  TestResponse[10] = 0;
  CONST UINT8  Data[8] = { 0, 0, 0, 6, 0, 0, 0, 0 };
  memcpy (TestResponse + 11, Data, sizeof (Data));
  assert_int_equal (Tpm2GetCapability (TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 1, &More, &Capability), EFI_SUCCESS);
  assert_int_equal (More, 0);
  assert_memory_equal (&Capability, Data, sizeof (Data));
}

STATIC void
AcpiStatusHealthy (
  void  **State
  )
{
  UINT32  Size = 32;

  assert_null (TestAcpiStatusText ());
  TestReadyToBoot ();
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  TestExitBootServices ();
  assert_string_equal (
                       TestAcpiStatusText (),
                       "FTPM stage=ebs-close client=Success open=0x0/4 commands=1 failures=0 first-failure=0x0/0 "
                       "closes=1 close=0x0 client-broken=0 broken-call=0 broken-rpcs=0 "
                       "rejects=0 first-reject=\"-\" value=0x0 status=0x0 "
                       "open-attempts=1 opens=0x0/4 start=ok warned=0 probe=0x0/4/0x0 probe-data=- held=0 revoked=- ta-revoke=-\n"
                       );
  // The appended fields are announced by the table revision.
  assert_int_equal (((CONST EFI_ACPI_DESCRIPTION_HEADER *)TestAcpiStatusText () - 1)->Revision, 4);
}

STATIC void
AcpiStatusFailures (
  void  **State
  )
{
  UINT32  Size = 32;
  UINTN   Writes;

  TestReadyToBoot ();
  Writes = TestVariableWrites;
  assert_non_null (strstr (TestAcpiStatusText (), "stage=rtb "));

  // A boot loader's command fails after ReadyToBoot; the client abandoned a call.
  TestClientDiagnostics.FirstCheck  = "RPC loop bound";
  TestClientDiagnostics.FirstValue  = 1024;
  TestClientDiagnostics.FirstStatus = TEEC_ERROR_COMMUNICATION;
  TestClientDiagnostics.Rejects     = 1;
  TestClientDiagnostics.Broken      = TRUE;
  TestClientDiagnostics.BrokenCall  = 37;
  TestClientDiagnostics.BrokenRpcs  = 1024;
  TestInvokeResult                  = TEEC_ERROR_GENERIC;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_non_null (strstr (TestAcpiStatusText (), "stage=rtb client=Success open=0x0/4 commands=1 failures=1 first-failure=0xFFFF0000/4 "));
  assert_non_null (strstr (TestAcpiStatusText (), " client-broken=1 broken-call=37 broken-rpcs=1024 rejects=1 first-reject=\"RPC loop bound\" value=0x400 status=0xFFFF000E open-attempts=1 "));

  // Tcg2Dxe's final measurement fails inside the EBS window.
  TestBeforeExitBootServices ();
  assert_non_null (strstr (TestAcpiStatusText (), "stage=before-ebs "));
  TestAtEbs        = TRUE;
  TestInvokeResult = TEEC_ERROR_COMMUNICATION;
  Size             = 32;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_non_null (strstr (TestAcpiStatusText (), "stage=before-ebs client=Success open=0x0/4 commands=2 failures=2 "));

  TestCloseResult = TEEC_ERROR_BUSY;
  TestExitBootServices ();
  assert_true (TestSessionStillOpen ());
  assert_string_equal (
                       TestAcpiStatusText (),
                       "FTPM stage=ebs-close client=Success open=0x0/4 commands=2 failures=2 first-failure=0xFFFF0000/4 "
                       "closes=1 close=0xFFFF000D client-broken=1 broken-call=37 broken-rpcs=1024 "
                       "rejects=1 first-reject=\"RPC loop bound\" value=0x400 status=0xFFFF000E "
                       "open-attempts=1 opens=0x0/4 start=ok warned=0 probe=0x0/4/0x0 probe-data=- held=0 revoked=- ta-revoke=-\n"
                       );
  assert_int_equal (TestVariableWrites, Writes);
  assert_int_equal (TestConsoleWrites, 0);
}

STATIC void
AcpiStatusUnavailable (
  void  **State
  )
{
  TestAcpiLocateResult = EFI_NOT_FOUND;
  TestReadyToBoot ();
  assert_null (TestAcpiStatusText ());
  assert_non_null (strstr (TestSerial, "TPM FTPMDxe: ACPI status table unavailable (Not Found)\r\n"));
  assert_int_equal (TestConsoleWrites, 0);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
  assert_false (TestSessionStillOpen ());

  // A table whose live copy cannot be found would freeze at ReadyToBoot.
  Before (State);
  TestAcpiCopyHidden = TRUE;
  TestReadyToBoot ();
  assert_null (TestAcpiStatusText ());
  assert_int_equal (TestAcpiUninstalls, 1);
  assert_int_equal (SerialLines (), 1);
  TestReadyToBoot ();
  assert_int_equal (TestAcpiUninstalls, 1);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
}

/** Script the TA's OpenSession outcomes, one per attempt. **/
STATIC VOID
ScriptOpens (
  UINTN              Count,
  CONST TEEC_Result  *Results,
  CONST UINT32       *Origins
  )
{
  TestRequire (Count <= TEST_OPEN_SCRIPT_MAX);
  memcpy (TestOpenScript, Results, Count * sizeof (*Results));
  memcpy (TestOpenScriptOrigin, Origins, Count * sizeof (*Origins));
  TestOpenScriptLength = Count;
}

STATIC void
OpenRetrySucceeds (
  void  **State
  )
{
  STATIC CONST TEEC_Result  Results[] = { TEEC_ERROR_TARGET_DEAD, TEEC_SUCCESS };
  STATIC CONST UINT32       Origins[] = { TEEC_ORIGIN_TEE, TEEC_ORIGIN_TRUSTED_APP };
  FTPM_START_FAILURE        Failure;
  UINT32                    Size = 32;

  TestReset ();
  ScriptOpens (ARRAY_SIZE (Results), Results, Origins);
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (TestOpenCalls, 2);
  assert_int_equal (TestStallCalls, 1);
  assert_true (TestStalledMicroseconds >= 400000);
  assert_non_null (TestProtocol);
  assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_string_equal (
                       TestSerial,
                       "TPM FTPMDxe: TA died while opening, attempt 1/3, reloading (0xFFFF3024)\r\n"
                       );
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_NOT_FOUND);
  assert_non_null (strstr (TestStatusVariable, " open-attempts=2 opens=0xFFFF3024/3,0x0/4 start=ok warned=0"));

  // The recovered session carries the boot normally.
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  TestReadyToBoot ();
  assert_non_null (strstr (TestAcpiStatusText (), "open=0x0/4 "));
  assert_non_null (
                   strstr (
                           TestAcpiStatusText (),
                           " open-attempts=2 opens=0xFFFF3024/3,0x0/4 start=ok warned=0 probe=0x0/4/0x0 probe-data=- held=0 revoked=- ta-revoke=-\n"
                           )
                   );
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
}

STATIC void
OpenRetryExhausted (
  void  **State
  )
{
  // A fourth scripted success proves the bound, not the script, stops it.
  STATIC CONST TEEC_Result  Results[] = {
    TEEC_ERROR_TARGET_DEAD, TEEC_ERROR_TARGET_DEAD, TEEC_ERROR_TARGET_DEAD, TEEC_SUCCESS
  };
  STATIC CONST UINT32       Origins[] = {
    TEEC_ORIGIN_TEE, TEEC_ORIGIN_TEE, TEEC_ORIGIN_TEE, TEEC_ORIGIN_TRUSTED_APP
  };
  FTPM_START_FAILURE        Failure;
  UINTN                     Writes;
  UINT32                    Size = 32;

  TestReset ();
  ScriptOpens (ARRAY_SIZE (Results), Results, Origins);
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (TestOpenCalls, 3);
  assert_int_equal (TestStallCalls, 2);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_false (TestSessionStillOpen ());
  assert_string_equal (
                       TestSerial,
                       "TPM FTPMDxe: TA died while opening, attempt 1/3, reloading (0xFFFF3024)\r\n"
                       "TPM FTPMDxe: TA died while opening, attempt 2/3, reloading (0xFFFF3024)\r\n"
                       "TPM FTPMDxe: session open failed, origin 3, attempt 3/3, TPM skipped (0xFFFF3024)\r\n"
                       );
  assert_int_equal (TestConsoleWrites, 3);
  assert_non_null (strstr (TestStatusVariable, " warned=0"));
  assert_int_equal (Submit (&Size), EFI_NOT_READY);
  assert_int_equal (TestInvocations, 0);

  // The boot manager's query returns the last attempt and records the warning once.
  memset (&Failure, 0xA5, sizeof (Failure));
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
  assert_int_equal (Failure.ClientStatus, EFI_SUCCESS);
  assert_int_equal (Failure.OpenResult, TEEC_ERROR_TARGET_DEAD);
  assert_int_equal (Failure.OpenOrigin, TEEC_ORIGIN_TEE);
  assert_int_equal (Failure.OpenAttempts, 3);
  assert_string_equal (
                       TestStatusVariable,
                       "client=Success open=0xFFFF3024/3 session=closed commands=0 failures=0 last-failure=0x0/0 "
                       "open-attempts=3 opens=0xFFFF3024/3,0xFFFF3024/3,0xFFFF3024/3 start=failed warned=1 "
                       "probe=- probe-data=- held=0 revoked=- ta-revoke=-\r\n"
                       );
  Writes = TestVariableWrites;
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
  assert_int_equal (TestVariableWrites, Writes);

  TestReadyToBoot ();
  assert_non_null (strstr (TestAcpiStatusText (), "stage=rtb client=Success open=0xFFFF3024/3 commands=0 "));
  assert_non_null (
                   strstr (
                           TestAcpiStatusText (),
                           " open-attempts=3 opens=0xFFFF3024/3,0xFFFF3024/3,0xFFFF3024/3 start=failed warned=1 "
                           "probe=- probe-data=- held=0 revoked=- ta-revoke=-\n"
                           )
                   );
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
}

STATIC void
OpenOtherErrorsNotRetried (
  void  **State
  )
{
  // Only a TA death reported by the TEE core is retried.
  STATIC CONST struct {
    TEEC_Result    Result;
    UINT32         Origin;
  } Cases[] = {
    { TEEC_ERROR_TARGET_DEAD,   TEEC_ORIGIN_TRUSTED_APP },
    { TEEC_ERROR_TARGET_DEAD,   TEEC_ORIGIN_COMMS       },
    { TEEC_ERROR_TARGET_DEAD,   TEEC_ORIGIN_API         },
    { TEEC_ERROR_GENERIC,       TEEC_ORIGIN_TEE         },
    { TEEC_ERROR_ITEM_NOT_FOUND, TEEC_ORIGIN_TEE        },
    { TEEC_ERROR_OUT_OF_MEMORY, TEEC_ORIGIN_TEE         },
    { TEEC_ERROR_BUSY,          TEEC_ORIGIN_TEE         },
    { TEEC_ERROR_COMMUNICATION, TEEC_ORIGIN_COMMS       },
    { TEEC_ERROR_SECURITY,      TEEC_ORIGIN_TEE         }
  };
  TEEC_Result         Results[2];
  UINT32              Origins[2];
  FTPM_START_FAILURE  Failure;
  CHAR8               Expected[64];
  UINTN               Index;

  for (Index = 0; Index < ARRAY_SIZE (Cases); Index++) {
    TestReset ();
    Results[0] = Cases[Index].Result;
    Origins[0] = Cases[Index].Origin;
    Results[1] = TEEC_SUCCESS;
    Origins[1] = TEEC_ORIGIN_TRUSTED_APP;
    ScriptOpens (2, Results, Origins);
    assert_int_equal (TestStart (), EFI_SUCCESS);
    assert_int_equal (TestOpenCalls, 1);
    assert_int_equal (TestStallCalls, 0);
    assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
    assert_int_equal (SerialLines (), 1);
    assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
    assert_int_equal (Failure.OpenResult, Cases[Index].Result);
    assert_int_equal (Failure.OpenOrigin, Cases[Index].Origin);
    assert_int_equal (Failure.OpenAttempts, 1);
    snprintf (Expected, sizeof (Expected), " open-attempts=1 opens=0x%X/%u start=failed", Cases[Index].Result, Cases[Index].Origin);
    assert_non_null (strstr (TestStatusVariable, Expected));
  }
}

STATIC void
StartStates (
  void  **State
  )
{
  FTPM_START_FAILURE  Failure;

  // The client never started: no open was attempted.
  TestReset ();
  TestClientResult = EFI_UNSUPPORTED;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (TestOpenCalls, 0);
  memset (&Failure, 0xA5, sizeof (Failure));
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
  assert_int_equal (Failure.ClientStatus, EFI_UNSUPPORTED);
  assert_int_equal (Failure.OpenAttempts, 0);
  TestReadyToBoot ();
  assert_non_null (strstr (TestAcpiStatusText (), "client=Unsupported "));
  assert_non_null (strstr (TestAcpiStatusText (), " open-attempts=0 opens=- start=failed warned=1 probe=- probe-data=- held=0 revoked=- ta-revoke=-\n"));

  // A live session whose protocol could not be published was capped, not failed.
  TestReset ();
  TestInstallResult = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (TestCapExtends, 8);
  TestReadyToBoot ();
  assert_non_null (
                   strstr (
                           TestAcpiStatusText (),
                           " open-attempts=1 opens=0x0/4 start=unpublished warned=0 probe=0x0/4/0x0 probe-data=- held=0 revoked=- ta-revoke=-\n"
                           )
                   );
  assert_non_null (strstr (TestStatusVariable, " start=unpublished warned=0"));
}

/** A failed probe leaves a published protocol with no usable transport, and holds the session. **/
STATIC VOID
AssertProbeFailedAndHeld (
  TEEC_Result  Result,
  UINT32       Code
  )
{
  FTPM_START_FAILURE  Failure;
  TPML_PCR_SELECTION  Pcrs;
  UINT32              Size = 32;

  assert_false (TestHalted);
  assert_int_equal (TestProbes, 1);
  assert_int_equal (TestTaRevokes, 1);
  assert_non_null (TestProtocol);
  assert_false (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_false (TestPrivateReady ());
  assert_true (TestSessionStillOpen ());
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (TestProtocol->SubmitCommand (TestProtocol, 10, mCommand, &Size, mOutput + 1), EFI_NOT_READY);
  assert_int_equal (Tpm2GetCapabilityPcrs (&Pcrs), EFI_NOT_READY);
  assert_int_equal (TestInvocations, 0);

  memset (&Failure, 0xA5, sizeof (Failure));
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_SUCCESS);
  // The boot manager's warning names the query's TEEC error, or else its TPM code.
  assert_int_equal (Failure.ClientStatus, EFI_SUCCESS);
  assert_int_equal (Failure.OpenResult, (Result != TEEC_SUCCESS) ? Result : Code);
  assert_int_equal (Failure.OpenOrigin, TEEC_ORIGIN_TRUSTED_APP);
  assert_int_equal (Failure.OpenAttempts, 1);
  assert_string_equal (Failure.RevokeReason, "self-test query failed");
  assert_non_null (strstr (TestStatusVariable, "session=open commands=0 failures=0 "));
  assert_non_null (strstr (TestStatusVariable, " start=probe-failed warned=1 probe="));
  assert_non_null (strstr (TestStatusVariable, " held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\r\n"));

  // The OS must find the single-session TA busy: no close, now or on a retried EBS.
  TestReadyToBoot ();
  TestExitBootServices ();
  assert_false (TestHalted);
  assert_int_equal (TestCheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
  assert_non_null (strstr (TestAcpiStatusText (), "FTPM stage=ebs-held "));
  assert_non_null (strstr (TestAcpiStatusText (), " start=probe-failed warned=1 probe="));
  assert_non_null (strstr (TestAcpiStatusText (), " held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\n"));
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
}

STATIC void
ProbeUpstreamContract (
  void  **State
  )
{
  // optee_ftpm as built into the 2026-12-05 image: correct replies, but the
  // response memref size is left at capacity.
  TestReset ();
  TestSizeAtCapacity = TRUE;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_string_equal (
                       TestSerial,
                       "TPM FTPMDxe: self-test query failed, origin 4, TPM code 0x0, TPM skipped, session held (0xFFFF0005)\r\n"
                       "TPM FTPMDxe: TPM revoked for this boot (self-test query failed), TA revoke 0x0/4, session held (Device Error)\r\n"
                       );
  assert_int_equal (TestConsoleWrites, 2);
  AssertProbeFailedAndHeld (TEEC_ERROR_BAD_FORMAT, 0);
  assert_string_equal (
                       TestAcpiStatusText (),
                       "FTPM stage=ebs-held client=Success open=0x0/4 commands=0 failures=0 first-failure=0x0/0 "
                       "closes=0 close=0x0 client-broken=0 broken-call=0 broken-rpcs=0 "
                       "rejects=0 first-reject=\"-\" value=0x0 status=0x0 "
                       "open-attempts=1 opens=0x0/4 start=probe-failed warned=1 probe=0xFFFF0005/4/0x0 probe-data=- held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\n"
                       );

  // Unpublished as well: a TPM that never answered is not capped, and nothing stops.
  TestReset ();
  TestSizeAtCapacity = TRUE;
  TestInstallResult  = EFI_OUT_OF_RESOURCES;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_false (TestHalted);
  assert_null (TestProtocol);
  assert_false (TestPrivateReady ());
  assert_int_equal (TestInvocations, 0);
  assert_int_equal (TestCapExtends, 0);
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
}

STATIC void
UpstreamContractWithoutProbe (
  void  **State
  )
{
  // The 2026-12-05 failure: without the probe, the driver published the
  // upstream-contract session as usable. Every reply then fails the frame
  // check, so Tcg2Dxe's capability queries and PCR bank discovery fail and
  // it stops the boot. Here the probe is answered vendor-style, so the
  // session is published exactly as the pre-probe driver published it.
  STATIC CONST UINT8  PcrResponse[] = {
    0x80, 0x01, 0, 0, 0, 25, 0, 0, 0, 0,
    0, 0, 0, 0, 5, 0, 0, 0, 1, 0, 0x0b, 3, 0xff, 0xff, 0xff
  };
  STATIC CONST UINT8  FamilyResponse[] = {
    0x80, 0x01, 0, 0, 0, 27, 0, 0, 0, 0,
    0, 0, 0, 0, 6, 0, 0, 0, 1, 0, 0, 1, 0, 0x32, 0x2e, 0x30, 0
  };
  TPML_PCR_SELECTION    Pcrs;
  TPMS_CAPABILITY_DATA  Capability;
  TPMI_YES_NO           More;
  UINT32                Size;
  UINTN                 Round;

  TestReset ();
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_true (TestPrivateReady ());
  for (Round = 0; Round < 2; Round++) {
    // Same replies; only the vendor TA's size contract differs between rounds.
    TestSizeAtCapacity = (Round == 0);
    memcpy (TestResponse, FamilyResponse, sizeof (FamilyResponse));
    TestResponseBytes = sizeof (FamilyResponse);
    TestReturnedSize  = sizeof (FamilyResponse);
    assert_int_equal (
                      Tpm2GetCapability (TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 1, &More, &Capability),
                      (Round == 0) ? EFI_DEVICE_ERROR : EFI_SUCCESS
                      );
    memcpy (TestResponse, PcrResponse, sizeof (PcrResponse));
    TestResponseBytes = sizeof (PcrResponse);
    TestReturnedSize  = sizeof (PcrResponse);
    assert_int_equal (Tpm2GetCapabilityPcrs (&Pcrs), (Round == 0) ? EFI_DEVICE_ERROR : EFI_SUCCESS);
    TestHeader (TestResponse, TPM_ST_NO_SESSIONS, 10);
    TestResponseBytes = 10;
    TestReturnedSize  = 10;
    Size              = 32;
    assert_int_equal (Submit (&Size), (Round == 0) ? EFI_DEVICE_ERROR : EFI_SUCCESS);
    if (Round == 0) {
      // Rejected as malformed; the session itself stays up, failing forever.
      assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
      TestReadyToBoot ();
      assert_non_null (strstr (TestAcpiStatusText (), " commands=3 failures=3 first-failure=0xFFFF0005/4 "));
    }
  }

  assert_int_equal (TestInvocations, 6);
  assert_int_equal (Pcrs.count, 1);
}

STATIC void
ProbeFailureMode (
  void  **State
  )
{
  // TPM2_GetTestResult from failure mode: failing function, line and code.
  STATIC CONST UINT8  FailData[] = {
    0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x01, 0x34, 0x00, 0x00, 0x00, 0x03, 0xde, 0xad, 0xbe, 0xef
  };

  TestReset ();
  TestProbeTestResult = TPM_RC_FAILURE;
  memcpy (TestProbeData, FailData, 12);
  TestProbeDataSize = 12;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_string_equal (
                       TestSerial,
                       "TPM FTPMDxe: self-test query failed, origin 4, TPM code 0x101, TPM skipped, session held (0x00000000)\r\n"
                       "TPM FTPMDxe: TPM revoked for this boot (self-test query failed), TA revoke 0x0/4, session held (Device Error)\r\n"
                       );
  assert_non_null (strstr (TestStatusVariable, " start=probe-failed warned=0 probe=0x0/4/0x101 probe-data=0000002A0000013400000003 held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\r\n"));
  AssertProbeFailedAndHeld (TEEC_SUCCESS, TPM_RC_FAILURE);
  assert_non_null (strstr (TestAcpiStatusText (), " probe=0x0/4/0x101 probe-data=0000002A0000013400000003 held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\n"));

  // Only the leading bytes are kept.
  TestReset ();
  TestProbeTestResult = TPM_RC_FAILURE;
  memcpy (TestProbeData, FailData, sizeof (FailData));
  TestProbeDataSize = sizeof (FailData);
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_non_null (strstr (TestStatusVariable, " probe-data=0000002A0000013400000003 held=1 revoked=\"self-test query failed\" ta-revoke=0x0/4\r\n"));
  AssertProbeFailedAndHeld (TEEC_SUCCESS, TPM_RC_FAILURE);
}

STATIC void
ProbeOutcomes (
  void  **State
  )
{
  STATIC CONST struct {
    TEEC_Result    Invoke;
    UINT32         ResponseCode;
    UINT32         TestResult;
    UINT16         Skew;
    BOOLEAN        Healthy;
    TEEC_Result    Result;
    UINT32         Code;
  } Cases[] = {
    // A started TPM, self-tested or not: continue as before.
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_SUCCESS,          0, TRUE,  TEEC_SUCCESS,           TPM_RC_SUCCESS          },
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_TESTING,          0, TRUE,  TEEC_SUCCESS,           TPM_RC_TESTING          },
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_NEEDS_TEST,       0, TRUE,  TEEC_SUCCESS,           TPM_RC_NEEDS_TEST       },
    // Failure mode after unrecoverable NV.
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_NV_UNINITIALIZED, 0, FALSE, TEEC_SUCCESS,           TPM_RC_NV_UNINITIALIZED },
    // The command itself failed, including with a test-status warning.
    { TEEC_SUCCESS,           TPM_RC_FAILURE,  0,                       0, FALSE, TEEC_SUCCESS,           TPM_RC_FAILURE          },
    { TEEC_SUCCESS,           TPM_RC_TESTING,  0,                       0, FALSE, TEEC_SUCCESS,           TPM_RC_TESTING          },
    { TEEC_SUCCESS,           TPM_RC_INITIALIZE, 0,                     0, FALSE, TEEC_SUCCESS,           TPM_RC_INITIALIZE       },
    // A framed reply whose outData does not fit its frame.
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_SUCCESS,          1, FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
    { TEEC_SUCCESS,           TPM_RC_SUCCESS,  TPM_RC_SUCCESS,     0xFFFF, FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
    // The TA call failed.
    { TEEC_ERROR_TARGET_DEAD, TPM_RC_SUCCESS,  TPM_RC_SUCCESS,          0, FALSE, TEEC_ERROR_TARGET_DEAD, 0                       },
    { TEEC_ERROR_GENERIC,     TPM_RC_SUCCESS,  TPM_RC_SUCCESS,          0, FALSE, TEEC_ERROR_GENERIC,     0                       },
    { TEEC_ERROR_SHORT_BUFFER, TPM_RC_SUCCESS, TPM_RC_SUCCESS,          0, FALSE, TEEC_ERROR_BAD_FORMAT,  0                       }
  };
  UINTN   Index;
  UINT32  Size;

  for (Index = 0; Index < ARRAY_SIZE (Cases); Index++) {
    TestReset ();
    TestProbeInvokeResult = Cases[Index].Invoke;
    TestProbeResponseCode = Cases[Index].ResponseCode;
    TestProbeTestResult   = Cases[Index].TestResult;
    TestProbeDataSizeSkew = Cases[Index].Skew;
    TestProbeData[0]      = 0x5a;
    TestProbeDataSize     = 1;
    assert_int_equal (TestStart (), EFI_SUCCESS);
    if (!Cases[Index].Healthy) {
      AssertProbeFailedAndHeld (Cases[Index].Result, Cases[Index].Code);
      continue;
    }

    assert_int_equal (TestProbes, 1);
    assert_string_equal (TestSerial, "");
    assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
    Size = 32;
    TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
    assert_int_equal (Submit (&Size), EFI_SUCCESS);
    TestExitBootServices ();
    assert_int_equal (TestCheckedCloses, 1);
    assert_false (TestSessionStillOpen ());
  }
}

STATIC void
ProbeVendorContract (
  void  **State
  )
{
  FTPM_START_FAILURE  Failure;
  UINT32              Size = 32;

  // The vendor TA sets the response size; its TPM passed its self-tests.
  TestReset ();
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (TestProbes, 1);
  assert_int_equal (TestInvocations, 0);
  assert_string_equal (TestSerial, "");
  assert_true (TestProtocol->GetFTPMStatus (TestProtocol));
  assert_int_equal (TestProtocol->ReportStartFailure (TestProtocol, &Failure), EFI_NOT_FOUND);
  assert_string_equal (
                       TestStatusVariable,
                       "client=Success open=0x0/4 session=open commands=0 failures=0 last-failure=0x0/0 "
                       "open-attempts=1 opens=0x0/4 start=ok warned=0 probe=0x0/4/0x0 probe-data=- held=0 revoked=- ta-revoke=-\r\n"
                       );
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_int_equal (TestInvocations, 1);
  TestReadyToBoot ();
  TestExitBootServices ();
  assert_int_equal (TestCheckedCloses, 1);
  assert_false (TestSessionStillOpen ());
  assert_non_null (strstr (TestAcpiStatusText (), "FTPM stage=ebs-close client=Success open=0x0/4 commands=1 failures=0 "));
  assert_int_equal (TestProbes, 1);
}

int
main (
  void
  )
{
  if (getenv ("FTPM_TEST_FILTER") != NULL) {
    cmocka_set_test_filter (getenv ("FTPM_TEST_FILTER"));
  }

  const struct CMUnitTest  Tests[] = {
    cmocka_unit_test_setup (ResponseLengths,              Before),
    cmocka_unit_test_setup (ResponseHeaders,              Before),
    cmocka_unit_test_setup (ResponseMaximumAndEmptyWrite, Before),
    cmocka_unit_test_setup (CommandBoundaries,            Before),
    cmocka_unit_test_setup (PointerContracts,             Before),
    cmocka_unit_test_setup (ShortBuffer,                  Before),
    cmocka_unit_test_setup (TaErrors,                     Before),
    cmocka_unit_test_setup (SecretIsolation,              Before),
    cmocka_unit_test_setup (CloseSuccessTwice,            Before),
    cmocka_unit_test_setup (CloseFailureReturns,          Before),
    cmocka_unit_test_setup (InstallFailureCleanup,        Before),
    cmocka_unit_test_setup (InstallAndCloseFailureRetainsResident, Before),
    cmocka_unit_test_setup (InstallFailureCapRevokes,     Before),
    cmocka_unit_test_setup (RevokeTaAcknowledges,         Before),
    cmocka_unit_test_setup (RevokeTaRefuses,              Before),
    cmocka_unit_test_setup (RevokeTaDead,                 Before),
    cmocka_unit_test_setup (RevokeAfterTransportError,    Before),
    cmocka_unit_test (RevokeWithoutSession),
    cmocka_unit_test_setup (RevokeDuringCommand,          Before),
    cmocka_unit_test_setup (RevokeAtExitBootServices,     Before),
    cmocka_unit_test_setup (RevokeLongReason,             Before),
    cmocka_unit_test_setup (InstallFailureAbsentTaSkipsCap, Before),
    cmocka_unit_test_setup (OpenFailure,                  Before),
    cmocka_unit_test_setup (EventRegistrationFailure,     Before),
    cmocka_unit_test_setup (LateEventRegistrationFailure, Before),
    cmocka_unit_test_setup (InitializationDiagnostics,    Before),
    cmocka_unit_test_setup (FinalMeasurementBeforeClose,  Before),
    cmocka_unit_test_setup (DiagnosticsBeforeEbs,         Before),
    cmocka_unit_test_setup (CapabilityConsumer,           Before),
    cmocka_unit_test_setup (AcpiStatusHealthy,            Before),
    cmocka_unit_test_setup (AcpiStatusFailures,           Before),
    cmocka_unit_test_setup (AcpiStatusUnavailable,        Before),
    cmocka_unit_test (OpenRetrySucceeds),
    cmocka_unit_test (OpenRetryExhausted),
    cmocka_unit_test (OpenOtherErrorsNotRetried),
    cmocka_unit_test (StartStates),
    cmocka_unit_test (ProbeUpstreamContract),
    cmocka_unit_test (UpstreamContractWithoutProbe),
    cmocka_unit_test (ProbeFailureMode),
    cmocka_unit_test (ProbeOutcomes),
    cmocka_unit_test (ProbeVendorContract)
  };
  return cmocka_run_group_tests (Tests, NULL, NULL);
}
