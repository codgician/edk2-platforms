/** @file
  Security regressions at the real fTPM protocol boundary.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <string.h>
#include "HostRows.h"
#include "DriverHarness.h"
#include <IndustryStandard/Tpm20.h>
#include <Library/Tpm2CommandLib.h>
#include <Library/Tpm2DeviceLib.h>

STATIC UINT8  mCommand[TEST_TPM_MAX + 1];
STATIC UINT8  mOutput[TEST_TPM_MAX + 2];

/** The value of "Key=" in a status line, without quotes; "" if absent. **/
STATIC CONST CHAR8 *
Field (
  CONST CHAR8  *Text,
  CONST CHAR8  *Key
  )
{
  STATIC CHAR8  Value[128];
  CHAR8         Pattern[32];
  CONST CHAR8   *Start;
  CONST CHAR8   *End;

  assert_non_null (Text);
  snprintf (Pattern, sizeof (Pattern), "%s=", Key);
  for (Start = strstr (Text, Pattern); (Start != NULL) && (Start != Text) && (Start[-1] != ' ');
       Start = strstr (Start + 1, Pattern))
  {
  }

  if (Start == NULL) {
    return "";
  }

  Start += strlen (Pattern);
  if (*Start == '"') {
    End = strchr (++Start, '"');
  } else {
    End = Start + strcspn (Start, " \r\n");
  }

  snprintf (Value, sizeof (Value), "%.*s", (int)(End - Start), Start);
  return Value;
}

/** Fresh mocks and driver state, the driver not yet started. **/
STATIC int
Fresh (
  void  **State
  )
{
  TestReset ();
  memset (mCommand, 0x71, sizeof (mCommand));
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  memset (mOutput, 0xA5, sizeof (mOutput));
  Mock.CallerOutput = mOutput + 1;
  return 0;
}

/** A healthy start: published and usable. **/
STATIC int
Before (
  void  **State
  )
{
  Fresh (State);
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_non_null (Mock.Protocol);
  assert_true (TestUsable ());
  return 0;
}

STATIC EFI_STATUS
Submit (
  UINT32  *Size
  )
{
  return Tpm2SubmitCommand (10, mCommand, Size, mOutput + 1);
}

/** Refused before the TA: no command reaches it. **/
STATIC VOID
AssertRefused (
  VOID
  )
{
  TPML_PCR_SELECTION  Pcrs;
  UINT32              Size        = 32;
  UINTN               Invocations = Mock.Invocations;

  assert_false (TestUsable ());
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (Submit (&Size), EFI_NOT_READY);
  assert_int_equal (Tpm2GetCapabilityPcrs (&Pcrs), EFI_NOT_READY);
  assert_int_equal (Mock.Invocations, Invocations);
}

typedef struct {
  TEEC_Result    Result;
  UINT16         Tag;
  UINT32         Header;    ///< The reply header's paramSize.
  UINTN          Returned;  ///< The reply memref size.
  UINT32         Capacity;
  BOOLEAN        Unwritten; ///< The TA wrote no reply bytes.
  EFI_STATUS     Expect;
  BOOLEAN        Unusable;  ///< The session is lost: revoked for the boot.
} RESPONSE_ROW;

#define NOS  TPM_ST_NO_SESSIONS
#define SES  TPM_ST_SESSIONS
#define DEV  EFI_DEVICE_ERROR
#define BIG  ((UINTN)MAX_UINT32 + 1)

STATIC CONST RESPONSE_ROW  mResponseRows[] = {
  // Complete frames, up to the TA's 4 KiB.
  { TEEC_SUCCESS,              NOS,    10,           10,               32,         FALSE, EFI_SUCCESS,          FALSE },
  { TEEC_SUCCESS,              SES,    32,           32,               32,         FALSE, EFI_SUCCESS,          FALSE },
  { TEEC_SUCCESS,              SES,    TEST_TPM_MAX, TEST_TPM_MAX,     MAX_UINT32, FALSE, EFI_SUCCESS,          FALSE },
  // Shorter than a header, or longer than the caller's buffer.
  { TEEC_SUCCESS,              NOS,    0,            0,                32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    9,            9,                32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    33,           33,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    MAX_UINT32,   MAX_UINT32,       32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    10,           BIG,              32,         FALSE, DEV,                  FALSE },
  // The memref size disagrees with the header.
  { TEEC_SUCCESS,              NOS,    11,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    9,            10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    10,           32,               32,         FALSE, DEV,                  FALSE },
  // Unknown tags, and a size with no reply behind it.
  { TEEC_SUCCESS,              0,      10,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              0x8003, 10,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              0xFFFF, 10,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_SUCCESS,              NOS,    10,           10,               32,         TRUE,  DEV,                  FALSE },
  // A short-buffer reply's size counts only above the capacity, up to 4 KiB.
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           33,               32,         FALSE, EFI_BUFFER_TOO_SMALL, FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           TEST_TPM_MAX,     32,         FALSE, EFI_BUFFER_TOO_SMALL, FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           0,                32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           9,                32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           32,               32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           TEST_TPM_MAX + 1, 32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           MAX_UINT32,       32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_SHORT_BUFFER,   NOS,    10,           BIG,              32,         FALSE, DEV,                  FALSE },
  // A failed TA call; a dead or unreachable TA takes the transport with it.
  // A malformed reply or a TA error loses only this command: the TA still
  // answers, and a measurement it served revokes through Tcg2Dxe.
  { TEEC_ERROR_GENERIC,        NOS,    10,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_OUT_OF_MEMORY,  NOS,    10,           10,               32,         FALSE, DEV,                  FALSE },
  { TEEC_ERROR_TARGET_DEAD,    NOS,    10,           10,               32,         FALSE, DEV,                  TRUE  },
  { TEEC_ERROR_COMMUNICATION,  NOS,    10,           10,               32,         FALSE, DEV,                  TRUE  },
  { TEEC_ERROR_BAD_STATE,      NOS,    10,           10,               32,         FALSE, DEV,                  TRUE  },
  { TEEC_ERROR_SECURITY,       NOS,    10,           10,               32,         FALSE, DEV,                  TRUE  },
};

/**
  Only a complete, bounded frame reaches the caller; anything else leaves
  its buffer untouched. The TA's buffer is scrubbed after every reply.
**/
STATIC void
Response (
  void  **State
  )
{
  CONST RESPONSE_ROW  *Row  = *State;
  UINT32              Size  = Row->Capacity;
  EFI_STATUS          Status;
  UINTN               Byte;
  BOOLEAN             Copied;
  UINT8               Command[sizeof (mCommand)];

  memcpy (Command, mCommand, sizeof (Command));
  memset (Mock.Response, 0x3C, sizeof (Mock.Response));
  TestHeader (Mock.Response, Row->Tag, Row->Header);
  Mock.InvokeResult  = Row->Result;
  Mock.ReturnedSize  = Row->Returned;
  Mock.ResponseBytes = Row->Unwritten ? 0 : TEST_TPM_MAX;
  Status             = Submit (&Size);
  assert_int_equal (Status, Row->Expect);
  assert_memory_equal (mCommand, Command, sizeof (mCommand));
  assert_int_equal (Size, (Status == EFI_SUCCESS || Status == EFI_BUFFER_TOO_SMALL) ? Row->Returned : 0);
  for (Byte = 0; Byte < sizeof (mOutput); Byte++) {
    Copied = (Status == EFI_SUCCESS) && (Byte >= 1) && (Byte <= Row->Returned);
    assert_int_equal (mOutput[Byte], Copied ? Mock.Response[Byte - 1] : 0xA5);
  }

  assert_true (IsZeroBuffer (Mock.SavedResponse, TEST_TPM_MAX));
  assert_int_equal (TestUsable (), !Row->Unusable);
  assert_int_equal (Mock.TaRevokes, Row->Unusable);
  assert_int_equal (Mock.RevokedSignals, Row->Unusable);
}

typedef struct {
  TEEC_Result    Result;
  BOOLEAN        Broken;  ///< The OP-TEE client latched broken.
} CLIENT_ROW;

STATIC CONST CLIENT_ROW  mClientRows[] = {
  // A thread-limit or unknown-function SMC breaks the client, which then
  // refuses every call: the session is lost.
  { TEEC_ERROR_BUSY,            TRUE  },
  { TEEC_ERROR_NOT_IMPLEMENTED, TRUE  },
  { TEEC_ERROR_BAD_PARAMETERS,  TRUE  },
  // The same results from the TA through a healthy client lose only the command.
  { TEEC_ERROR_BUSY,            FALSE },
  { TEEC_ERROR_NOT_IMPLEMENTED, FALSE },
};

/** A broken client is a lost session, whatever result the command carried. **/
STATIC void
ClientBroken (
  void  **State
  )
{
  CONST CLIENT_ROW  *Row = *State;
  UINT32            Size = 32;
  UINTN             Byte;
  UINTN             Calls;

  TestReadyToBoot ();
  Mock.InvokeResult             = Row->Result;
  Mock.ClientDiagnostics.Broken = Row->Broken;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_int_equal (Size, 0);
  for (Byte = 0; Byte < sizeof (mOutput); Byte++) {
    assert_int_equal (mOutput[Byte], 0xA5);
  }

  assert_int_equal (TestUsable (), !Row->Broken);
  assert_int_equal (Mock.RevokedSignals, Row->Broken);
  // A broken client cannot tell the TA: the revocation records its refusal.
  assert_int_equal (Mock.TaRevokes, 0);
  assert_string_equal (Field (Mock.StatusVariable, "ta-revoke"), Row->Broken ? "0xFFFF0006/1" : "-");

  // A lost session is refused before the client; a healthy one is retried.
  Calls = Mock.Invocations + Mock.TaRevokes;
  Size  = 32;
  assert_int_equal (Submit (&Size), Row->Broken ? EFI_NOT_READY : EFI_DEVICE_ERROR);
  assert_int_equal (Mock.Invocations + Mock.TaRevokes, Calls + !Row->Broken);
  TestExitBootServices ();
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), Row->Broken ? "ebs-held" : "ebs-close");
  assert_int_equal (Mock.RevokedSignals, Row->Broken);
  if (Row->Broken) {
    assert_string_equal (Field (TestAcpiStatusText (), "client-broken"), "1");
    assert_string_equal (Field (TestAcpiStatusText (), "ta-revoke"), "0xFFFF0006/1");
    assert_string_equal (Field (TestAcpiStatusText (), "held"), "1");
    assert_string_equal (Field (TestAcpiStatusText (), "revoked"), "TPM transport failed");
    assert_string_equal (Field (TestAcpiStatusText (), "closes"), "0");
  }
}

/** A well-framed TPM error is the caller's to handle, not a transport fault. **/
STATIC void
TpmError (
  void  **State
  )
{
  UINT32  Size = 32;

  WriteUnaligned32 ((UINT32 *)(Mock.Response + 6), SwapBytes32 (TPM_RC_FAILURE));
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_int_equal (Size, 10);
  assert_memory_equal (mOutput + 1, Mock.Response, 10);
  assert_true (TestUsable ());
  assert_int_equal (Mock.TaRevokes + Mock.RevokedSignals, 0);
}

STATIC void
CommandContract (
  void  **State
  )
{
  CONST UINT32  Sizes[] = { 0, 1, 9, TEST_TPM_MAX + 1, MAX_UINT32 };
  UINT32        Size;
  UINTN         Index;

  // Malformed commands and pointer contracts never reach the TA.
  for (Index = 0; Index < ARRAY_SIZE (Sizes); Index++) {
    TestHeader (mCommand, TPM_ST_NO_SESSIONS, Sizes[Index]);
    Size = 32;
    assert_int_equal (Tpm2SubmitCommand (Sizes[Index], mCommand, &Size, mOutput + 1), EFI_INVALID_PARAMETER);
  }

  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 11);
  assert_int_equal (Submit (&Size), EFI_INVALID_PARAMETER);
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  assert_int_equal (Tpm2SubmitCommand (10, NULL, &Size, mOutput), EFI_INVALID_PARAMETER);
  assert_int_equal (Tpm2SubmitCommand (10, mCommand, NULL, mOutput), EFI_INVALID_PARAMETER);
  assert_int_equal (Tpm2SubmitCommand (10, mCommand, &Size, NULL), EFI_INVALID_PARAMETER);
  assert_int_equal (Mock.Invocations, 0);

  // The largest command is accepted; a size query needs no output buffer.
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, TEST_TPM_MAX);
  Size = 32;
  assert_int_equal (Tpm2SubmitCommand (TEST_TPM_MAX, mCommand, &Size, mOutput + 1), EFI_SUCCESS);
  TestHeader (mCommand, TPM_ST_NO_SESSIONS, 10);
  Mock.InvokeResult = TEEC_ERROR_SHORT_BUFFER;
  Size              = 0;
  assert_int_equal (Tpm2SubmitCommand (10, mCommand, &Size, NULL), EFI_BUFFER_TOO_SMALL);
  assert_int_equal (Size, 10);
  assert_int_equal (Mock.Invocations, 2);
}

/** The real Tpm2CommandLib consumer sees only validated replies. **/
STATIC void
CapabilityConsumer (
  void  **State
  )
{
  STATIC CONST UINT8    Data[8] = { 0, 0, 0, 6, 0, 0, 0, 0 };
  TPMS_CAPABILITY_DATA  Capability;
  TPMI_YES_NO           More = 0xA5;

  memset (&Capability, 0xA5, sizeof (Capability));
  Mock.ReturnedSize = MAX_UINT32;
  TestHeader (Mock.Response, TPM_ST_NO_SESSIONS, MAX_UINT32);
  assert_int_equal (Tpm2GetCapability (TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 1, &More, &Capability), EFI_DEVICE_ERROR);
  assert_int_equal (More, 0xA5);
  assert_int_equal (((UINT8 *)&Capability)[0], 0xA5);
  Mock.ReturnedSize = Mock.ResponseBytes = 19;
  TestHeader (Mock.Response, TPM_ST_NO_SESSIONS, 19);
  Mock.Response[10] = 0;
  memcpy (Mock.Response + 11, Data, sizeof (Data));
  assert_int_equal (Tpm2GetCapability (TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 1, &More, &Capability), EFI_SUCCESS);
  assert_int_equal (More, 0);
  assert_memory_equal (&Capability, Data, sizeof (Data));
}

/** OEMF as the OS reads it after an unrevoked close attempt; checksum included. **/
STATIC VOID
AssertClosed (
  UINTN        Closes,
  TEEC_Result  Result
  )
{
  CHAR8  Expected[16];

  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "ebs-close");
  snprintf (Expected, sizeof (Expected), "%u", (unsigned)Closes);
  assert_string_equal (Field (TestAcpiStatusText (), "closes"), Expected);
  snprintf (Expected, sizeof (Expected), "0x%X", Result);
  assert_string_equal (Field (TestAcpiStatusText (), "close"), Expected);
  assert_string_equal (Field (TestAcpiStatusText (), "held"), "0");
  assert_string_equal (Field (TestAcpiStatusText (), "revoked"), "-");
}

STATIC CONST TEEC_Result  mCloseRows[] = {
  TEEC_SUCCESS, TEEC_ERROR_GENERIC, TEEC_ERROR_OUT_OF_MEMORY, TEEC_ERROR_COMMUNICATION, TEEC_ERROR_BUSY
};

/**
  ExitBootServices closes a healthy session for the OS, after the transport
  stopped taking commands, with serial-only diagnostics. A failed close
  keeps the session and is retried on the next ExitBootServices call.
**/
STATIC void
Close (
  void  **State
  )
{
  CONST TEEC_Result  *Row   = *State;
  BOOLEAN            Failed = (*Row != TEEC_SUCCESS);
  UINTN              Writes;
  UINTN              Serial;

  TestReadyToBoot ();
  Writes           = Mock.VariableWrites;
  Serial           = strlen (Mock.Serial);
  Mock.CloseResult = *Row;
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 1);
  AssertClosed (1, *Row);
  assert_true (Mock.CloseSawRevokedReadiness);
  assert_int_equal (TestSessionStillOpen (), Failed);
  AssertRefused ();
  assert_int_equal (Mock.VariableWrites, Writes);
  assert_int_equal (Mock.ConsoleWrites, 0);
  assert_int_equal (strlen (Mock.Serial) > Serial, Failed);
  // The session itself is never handed out.
  assert_int_equal (Mock.Protocol->FTPMOpenSession (Mock.Protocol), EFI_UNSUPPORTED);
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, Failed ? 2 : 1);
  if (Failed) {
    Mock.CloseResult = TEEC_SUCCESS;
    TestExitBootServices ();
    assert_false (TestSessionStillOpen ());
    TestExitBootServices ();
    assert_int_equal (Mock.CheckedCloses, 3);
    AssertClosed (3, TEEC_SUCCESS);
  }
}

/** Tcg2Dxe's final measurements run between BeforeExitBootServices and the close. **/
STATIC void
CommandsUntilClose (
  void  **State
  )
{
  UINT32  Size = 32;

  TestBeforeExitBootServices ();
  assert_true (Mock.SerialOnly);
  Mock.AtEbs = TRUE;
  assert_int_equal (Submit (&Size), EFI_SUCCESS);
  assert_int_equal (Mock.CheckedCloses, 0);
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 1);
  assert_int_equal (Mock.VariableWrites, 1);
}

typedef enum {
  Healthy,          ///< After a successful command.
  AfterDeath,       ///< The TA died during a command.
  AfterTransport,   ///< A command got no reply.
  Nested,           ///< Revoked from a notification inside a command.
  NoSession,        ///< The open failed.
  NoClient          ///< The OP-TEE client never started.
} REVOKE_SETUP;

typedef struct {
  REVOKE_SETUP    Setup;
  TEEC_Result     TaResult;
  UINT32          TaOrigin;
  CONST CHAR8     *TaRevoke;  ///< The ta-revoke status field.
} REVOKE_ROW;

STATIC CONST REVOKE_ROW  mRevokeRows[] = {
  { Healthy,        TEEC_SUCCESS,             TEEC_ORIGIN_TRUSTED_APP, "0x0/4"        },
  { Healthy,        TEEC_ERROR_GENERIC,       TEEC_ORIGIN_TRUSTED_APP, "0xFFFF0000/4" },
  { AfterDeath,     TEEC_ERROR_TARGET_DEAD,   TEEC_ORIGIN_TEE,         "0xFFFF3024/3" },
  { AfterTransport, TEEC_ERROR_COMMUNICATION, TEEC_ORIGIN_COMMS,       "0xFFFF000E/2" },
  // Never re-enter the OP-TEE client: the TA call is skipped, the rest holds.
  { Nested,         TEEC_SUCCESS,             TEEC_ORIGIN_TRUSTED_APP, "0xFFFF000D/1" },
  { NoSession,      TEEC_SUCCESS,             TEEC_ORIGIN_TRUSTED_APP, "-"            },
  { NoClient,       TEEC_SUCCESS,             TEEC_ORIGIN_TRUSTED_APP, "-"            },
};

/**
  A revocation, whatever the TA answers, refuses every later command, keeps
  its first cause, is reported to Tcg2Dxe once and holds an open session
  through ExitBootServices.
**/
STATIC void
Revoke (
  void  **State
  )
{
  CONST REVOKE_ROW    *Row = *State;
  CONST CHAR8         *Reason;
  FTPM_START_FAILURE  Failure;
  BOOLEAN             Session;
  BOOLEAN             Lost;
  UINTN               Calls;
  UINTN               Published;
  UINT32              Size = 32;

  Mock.OpenResult   = (Row->Setup == NoSession) ? TEEC_ERROR_ITEM_NOT_FOUND : TEEC_SUCCESS;
  Mock.ClientResult = (Row->Setup == NoClient) ? EFI_UNSUPPORTED : EFI_SUCCESS;
  assert_int_equal (TestStart (), EFI_SUCCESS);
  Session             = TestSessionStillOpen ();
  Mock.TaRevokeResult = Row->TaResult;
  Mock.TaRevokeOrigin = Row->TaOrigin;
  // A lost session revokes itself; the caller's revocation then changes nothing.
  Lost      = Session && ((Row->Setup == AfterDeath) || (Row->Setup == AfterTransport));
  Reason    = (Row->Setup == Nested) ? "nested revocation" : Lost ? "TPM transport failed" : "first reason";
  Published = TestPublished ();
  if (Row->Setup == Nested) {
    Mock.RevokeDuringCommand = TRUE;
    assert_int_equal (Submit (&Size), EFI_SUCCESS);
    Mock.RevokeDuringCommand = FALSE;
  } else {
    if (Session) {
      Mock.InvokeResult = (Row->Setup == AfterDeath) ? TEEC_ERROR_TARGET_DEAD :
                          (Row->Setup == AfterTransport) ? TEEC_ERROR_COMMUNICATION : TEEC_SUCCESS;
      assert_int_equal (Submit (&Size), (Row->Setup == Healthy) ? EFI_SUCCESS : EFI_DEVICE_ERROR);
      Mock.InvokeResult = TEEC_SUCCESS;
    }

    assert_int_equal (Mock.TaRevokes, Lost);
    assert_int_equal (Mock.Revoke->RevokeForBoot ("first reason", EFI_DEVICE_ERROR), EFI_SUCCESS);
  }

  assert_int_equal (Mock.TaRevokes, (Session && (Row->Setup != Nested)) ? 1 : 0);
  AssertRefused ();
  // Tcg2Dxe learns first, before the TA call and every diagnostic.
  assert_int_equal (Mock.RevokedSignals, 1);
  assert_int_equal (Mock.SignalSawPublished, Published);
  assert_true (Mock.ConsoleWrites > 0);

  // One-way: a second request keeps the first cause and calls nothing.
  Calls = Mock.TaRevokes;
  assert_int_equal (Mock.Revoke->RevokeForBoot ("second reason", EFI_ABORTED), EFI_SUCCESS);
  assert_int_equal (Mock.TaRevokes, Calls);
  assert_int_equal (Mock.RevokedSignals, 1);
  assert_null (strstr (Mock.Serial, "second reason"));
  assert_string_equal (Field (Mock.StatusVariable, "revoked"), Reason);

  // The boot manager warns with that cause.
  memset (&Failure, 0xA5, sizeof (Failure));
  assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &Failure), EFI_SUCCESS);
  assert_string_equal (Failure.RevokeReason, Reason);

  // The OS finds the single-session TA busy: no close, now or on a retried EBS.
  TestReadyToBoot ();
  TestExitBootServices ();
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 0);
  assert_int_equal (TestSessionStillOpen (), Session);
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "ebs-held");
  assert_string_equal (Field (TestAcpiStatusText (), "held"), Session ? "1" : "0");
  assert_string_equal (Field (TestAcpiStatusText (), "ta-revoke"), Row->TaRevoke);
  assert_int_equal (strstr (TestAcpiStatusText (), " ta=dead") != NULL, Row->TaResult == TEEC_ERROR_TARGET_DEAD);
}

/** Tcg2Dxe hears of a revocation forced by exhausted pool. **/
STATIC void
RevokeWithoutPool (
  void  **State
  )
{
  Mock.NoPool = TRUE;
  assert_int_equal (Mock.Revoke->RevokeForBoot ("out of resources", EFI_OUT_OF_RESOURCES), EFI_SUCCESS);
  assert_int_equal (Mock.RevokedSignals, 1);
  assert_int_equal (Mock.TaRevokes, 1);
  AssertRefused ();
}

/** A failed signal is reported; the revocation itself stands. **/
STATIC void
RevokeSignalFails (
  void  **State
  )
{
  Mock.SignalResult = EFI_INVALID_PARAMETER;
  assert_int_equal (Mock.Revoke->RevokeForBoot ("first reason", EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_non_null (strstr (Mock.Serial, "Invalid Parameter"));
  assert_int_equal (Mock.TaRevokes, 1);
  AssertRefused ();
  assert_string_equal (Field (Mock.StatusVariable, "revoked"), "first reason");
}

/** Tcg2Dxe's final measurements fail inside ExitBootServices: serial and OEMF only. **/
STATIC void
RevokeAtExitBootServices (
  void  **State
  )
{
  UINTN  Writes;

  TestReadyToBoot ();
  Writes = Mock.VariableWrites;
  TestBeforeExitBootServices ();
  Mock.AtEbs = TRUE;
  assert_int_equal (Mock.Revoke->RevokeForBoot ("measurement failed", EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_int_equal (Mock.TaRevokes, 1);
  assert_int_equal (Mock.VariableWrites, Writes);
  assert_int_equal (Mock.ConsoleWrites, 0);
  assert_int_equal (Mock.RevokedSignals, 0);
  assert_string_equal (Field (TestAcpiStatusText (), "revoked"), "measurement failed");
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "ebs-held");
}

typedef struct {
  EFI_STATUS     Client;
  UINTN          Opens;           ///< Scripted opens; 0: every open succeeds.
  TEEC_Result    Results[TEST_OPEN_SCRIPT_MAX];
  UINT32         Origins[TEST_OPEN_SCRIPT_MAX];
  EFI_STATUS     Install;
  EFI_STATUS     Event;
  UINTN          EventFailCall;
  EFI_STATUS     ReadyEvent;
  //
  // Outcome.
  //
  EFI_STATUS     Entry;
  UINTN          Attempts;
  BOOLEAN        Usable;
  BOOLEAN        Revoked;         ///< The TA was told, and the session is held.
  CONST CHAR8    *Start;          ///< The start status field.
} START_ROW;

#define DEAD  TEEC_ERROR_TARGET_DEAD
#define TEE   TEEC_ORIGIN_TEE
#define TA    TEEC_ORIGIN_TRUSTED_APP
#define NOMEM EFI_OUT_OF_RESOURCES
#define NOT_RETRIED(Result, Origin) \
  { 0, 2, { Result, TEEC_SUCCESS }, { Origin, TA }, 0, 0, 0, 0, EFI_SUCCESS, 1, FALSE, FALSE, "failed" }

STATIC CONST START_ROW  mStartRows[] = {
  { 0, 0, { 0 }, { 0 }, 0, 0, 0, 0, EFI_SUCCESS, 1, TRUE, FALSE, "ok" },
  // Only a TA death reported by the TEE core is retried, a bounded number of times.
  { 0, 2, { DEAD, 0 }, { TEE, TA }, 0, 0, 0, 0, EFI_SUCCESS, 2, TRUE, FALSE, "ok" },
  { 0, 4, { DEAD, DEAD, DEAD, 0 }, { TEE, TEE, TEE, TA }, 0, 0, 0, 0, EFI_SUCCESS, 3, FALSE, FALSE, "failed" },
  NOT_RETRIED (DEAD, TA),
  NOT_RETRIED (DEAD, TEEC_ORIGIN_COMMS),
  NOT_RETRIED (DEAD, TEEC_ORIGIN_API),
  NOT_RETRIED (TEEC_ERROR_GENERIC, TEE),
  NOT_RETRIED (TEEC_ERROR_ITEM_NOT_FOUND, TEE),
  NOT_RETRIED (TEEC_ERROR_OUT_OF_MEMORY, TEE),
  NOT_RETRIED (TEEC_ERROR_BUSY, TEE),
  NOT_RETRIED (TEEC_ERROR_COMMUNICATION, TEEC_ORIGIN_COMMS),
  NOT_RETRIED (TEEC_ERROR_SECURITY, TEE),
  // The client never started: no open was attempted.
  { EFI_UNSUPPORTED, 0, { 0 }, { 0 }, 0, 0, 0, 0, EFI_SUCCESS, 0, FALSE, FALSE, "failed" },
  { EFI_DEVICE_ERROR, 0, { 0 }, { 0 }, 0, 0, 0, 0, EFI_SUCCESS, 0, FALSE, FALSE, "failed" },
  // A live session that could not be published is revoked, not failed.
  { 0, 0, { 0 }, { 0 }, NOMEM, 0, 0, 0, EFI_SUCCESS, 1, FALSE, TRUE, "unpublished" },
  { 0, 1, { TEEC_ERROR_ITEM_NOT_FOUND }, { TA }, NOMEM, 0, 0, 0, EFI_SUCCESS, 1, FALSE, FALSE, "failed" },
  // No ExitBootServices callbacks or revocation event: nothing starts. A
  // failed later registration must not leave earlier ones pointing into an
  // unloaded image.
  { 0, 0, { 0 }, { 0 }, 0, NOMEM, 0, 0, NOMEM, 0, FALSE, FALSE, NULL },
  { 0, 0, { 0 }, { 0 }, 0, NOMEM, 2, 0, NOMEM, 0, FALSE, FALSE, NULL },
  { 0, 0, { 0 }, { 0 }, 0, NOMEM, 3, 0, NOMEM, 0, FALSE, FALSE, NULL },
  // ReadyToBoot diagnostics are optional.
  { 0, 0, { 0 }, { 0 }, 0, 0, 0, NOMEM, EFI_SUCCESS, 1, TRUE, FALSE, "ok" },
};

STATIC void
Start (
  void  **State
  )
{
  CONST START_ROW     *Row = *State;
  FTPM_START_FAILURE  Failure;
  CHAR8               Opens[96] = "-";
  UINTN               Length    = 0;
  UINTN               Index;
  UINTN               Writes;
  UINT32              Size = 32;

  Mock.ClientResult     = Row->Client;
  Mock.OpenScriptLength = Row->Opens;
  memcpy (Mock.OpenScript, Row->Results, sizeof (Row->Results));
  memcpy (Mock.OpenOrigins, Row->Origins, sizeof (Row->Origins));
  Mock.InstallResult    = Row->Install;
  Mock.EventResult      = Row->Event;
  Mock.EventFailCall    = Row->EventFailCall;
  Mock.ReadyEventResult = Row->ReadyEvent;
  assert_int_equal (TestStart (), Row->Entry);
  assert_int_equal (Mock.OpenCalls, Row->Attempts);
  assert_int_equal (TestUsable (), Row->Usable);
  assert_int_equal (Mock.TaRevokes, Row->Revoked);
  assert_int_equal (Mock.Invocations, 0);
  if (EFI_ERROR (Row->Entry)) {
    assert_null (Mock.Protocol);
    assert_int_equal (Mock.ClosedEvents, (Row->EventFailCall != 0) ? Row->EventFailCall - 1 : 0);
    return;
  }

  // TA deaths wait out the dead instance's NOR erase before reopening.
  assert_int_equal (Mock.StallCalls, (Row->Attempts > 1) ? Row->Attempts - 1 : 0);
  assert_true (Mock.StalledMicroseconds >= Mock.StallCalls * 400000);
  for (Index = 0; Index < Row->Attempts; Index++) {
    Length += snprintf (
                Opens + Length,
                sizeof (Opens) - Length,
                "%s0x%X/%u",
                (Index == 0) ? "" : ",",
                (Row->Opens != 0) ? Row->Results[Index] : TEEC_SUCCESS,
                (Row->Opens != 0) ? Row->Origins[Index] : TA
                );
  }

  assert_string_equal (Field (Mock.StatusVariable, "opens"), Opens);
  assert_string_equal (Field (Mock.StatusVariable, "start"), Row->Start);
  assert_int_equal (Mock.Protocol != NULL, Row->Install == EFI_SUCCESS);
  if (strcmp (Row->Start, "ok") == 0) {
    assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &Failure), EFI_NOT_FOUND);
    assert_int_equal (Submit (&Size), EFI_SUCCESS);
  } else if (strcmp (Row->Start, "failed") == 0) {
    // Shown on the console, and reported to the boot manager, which warns once.
    assert_true (Mock.ConsoleWrites > 0);
    AssertRefused ();
    if (Mock.Protocol != NULL) {
      memset (&Failure, 0xA5, sizeof (Failure));
      assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &Failure), EFI_SUCCESS);
      assert_int_equal (Failure.ClientStatus, Row->Client);
      assert_int_equal (Failure.OpenAttempts, Row->Attempts);
      if (Row->Opens != 0) {
        assert_int_equal (Failure.OpenResult, Row->Results[Row->Attempts - 1]);
        assert_int_equal (Failure.OpenOrigin, Row->Origins[Row->Attempts - 1]);
      }

      assert_null (Failure.RevokeReason);
      assert_string_equal (Field (Mock.StatusVariable, "warned"), "1");
      Writes = Mock.VariableWrites;
      assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &Failure), EFI_SUCCESS);
      assert_int_equal (Mock.VariableWrites, Writes);
    }
  }

  if (Row->ReadyEvent == EFI_SUCCESS) {
    TestReadyToBoot ();
    assert_string_equal (Field (TestAcpiStatusText (), "start"), Row->Start);
  }

  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, Row->Usable ? 1 : 0);
  assert_int_equal (TestSessionStillOpen (), Row->Revoked);
}

typedef struct {
  TEEC_Result    Invoke;
  UINT32         ResponseCode;
  UINT32         TestResult;
  UINT16         Skew;          ///< outData size error.
  BOOLEAN        AtCapacity;    ///< Upstream optee_ftpm's size contract.
  UINT16         DataSize;
  EFI_STATUS     Install;
  BOOLEAN        Healthy;
  TEEC_Result    Result;        ///< Reported failure: TEEC result, else TPM code.
  UINT32         Code;
} PROBE_ROW;

#define PASS  TEEC_SUCCESS, TPM_RC_SUCCESS

STATIC CONST PROBE_ROW  mProbeRows[] = {
  // A started TPM, self-tested or not, with any amount of outData.
  { PASS, TPM_RC_SUCCESS,          0,      FALSE, 1,  0,     TRUE,  0,                      TPM_RC_SUCCESS          },
  { PASS, TPM_RC_SUCCESS,          0,      FALSE, 0,  0,     TRUE,  0,                      TPM_RC_SUCCESS          },
  { PASS, TPM_RC_TESTING,          0,      FALSE, 1,  0,     TRUE,  0,                      TPM_RC_TESTING          },
  { PASS, TPM_RC_NEEDS_TEST,       0,      FALSE, 1,  0,     TRUE,  0,                      TPM_RC_NEEDS_TEST       },
  // Failure mode: the failing function, line and code are kept, truncated.
  { PASS, TPM_RC_FAILURE,          0,      FALSE, 12, 0,     FALSE, 0,                      TPM_RC_FAILURE          },
  { PASS, TPM_RC_FAILURE,          0,      FALSE, 16, 0,     FALSE, 0,                      TPM_RC_FAILURE          },
  { PASS, TPM_RC_NV_UNINITIALIZED, 0,      FALSE, 1,  0,     FALSE, 0,                      TPM_RC_NV_UNINITIALIZED },
  // The command itself failed, including with a test-status warning.
  { TEEC_SUCCESS, TPM_RC_FAILURE,    0, 0, FALSE, 1, 0, FALSE, 0,                      TPM_RC_FAILURE          },
  { TEEC_SUCCESS, TPM_RC_TESTING,    0, 0, FALSE, 1, 0, FALSE, 0,                      TPM_RC_TESTING          },
  { TEEC_SUCCESS, TPM_RC_INITIALIZE, 0, 0, FALSE, 1, 0, FALSE, 0,                      TPM_RC_INITIALIZE       },
  // A framed reply whose outData does not fit its frame.
  { PASS, TPM_RC_SUCCESS,          1,      FALSE, 1,  0,     FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
  { PASS, TPM_RC_SUCCESS,          0xFFFF, FALSE, 1,  0,     FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
  // The 2026-12-05 TA: correct replies, the memref size left at capacity;
  // unpublished as well, it is revoked once and nothing stops.
  { PASS, TPM_RC_SUCCESS,          0,      TRUE,  0,  0,     FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
  { PASS, TPM_RC_SUCCESS,          0,      TRUE,  0,  NOMEM, FALSE, TEEC_ERROR_BAD_FORMAT,  0                       },
  // The TA call failed.
  { TEEC_ERROR_TARGET_DEAD,  TPM_RC_SUCCESS, TPM_RC_SUCCESS, 0, FALSE, 1, 0, FALSE, TEEC_ERROR_TARGET_DEAD, 0 },
  { TEEC_ERROR_GENERIC,      TPM_RC_SUCCESS, TPM_RC_SUCCESS, 0, FALSE, 1, 0, FALSE, TEEC_ERROR_GENERIC,     0 },
  { TEEC_ERROR_SHORT_BUFFER, TPM_RC_SUCCESS, TPM_RC_SUCCESS, 0, FALSE, 1, 0, FALSE, TEEC_ERROR_BAD_FORMAT,  0 },
};

/**
  The TA answers TPM2_GetTestResult before publication. A TPM that cannot
  serve Tcg2Dxe is published unusable, revoked once and its session held.
**/
STATIC void
Probe (
  void  **State
  )
{
  STATIC CONST UINT8  FailData[16] = {
    0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x01, 0x34, 0x00, 0x00, 0x00, 0x03, 0xde, 0xad, 0xbe, 0xef
  };
  CONST PROBE_ROW     *Row = *State;
  FTPM_START_FAILURE  Failure;
  CHAR8               Expected[64];
  BOOLEAN             Parsed;
  UINTN               Index;
  UINT32              Size = 32;

  Mock.ProbeInvokeResult = Row->Invoke;
  Mock.ProbeResponseCode = Row->ResponseCode;
  Mock.ProbeTestResult   = Row->TestResult;
  Mock.ProbeDataSizeSkew = Row->Skew;
  Mock.SizeAtCapacity    = Row->AtCapacity;
  Mock.ProbeDataSize     = Row->DataSize;
  Mock.InstallResult     = Row->Install;
  memcpy (Mock.ProbeData, FailData, sizeof (FailData));
  assert_int_equal (TestStart (), EFI_SUCCESS);
  assert_int_equal (Mock.Probes, 1);
  assert_int_equal (TestUsable (), Row->Healthy);
  assert_int_equal (Mock.TaRevokes, !Row->Healthy);
  assert_int_equal (Mock.Invocations, 0);
  if (!EFI_ERROR (Row->Install)) {
    // Only the leading outData bytes of a well-framed reply are kept.
    Parsed = (Row->Invoke == TEEC_SUCCESS) && (Row->ResponseCode == TPM_RC_SUCCESS) && (Row->Result == TEEC_SUCCESS);
    snprintf (Expected, sizeof (Expected), "-");
    for (Index = 0; Parsed && Index < MIN (Row->DataSize, 12); Index++) {
      snprintf (Expected + 2 * Index, sizeof (Expected) - 2 * Index, "%02X", FailData[Index]);
    }

    assert_string_equal (Field (Mock.StatusVariable, "probe-data"), Expected);
    snprintf (Expected, sizeof (Expected), "0x%X/4/0x%X", Row->Result, Row->Healthy ? Row->TestResult : Row->Code);
    assert_string_equal (Field (Mock.StatusVariable, "probe"), Expected);
  }

  if (Row->Healthy) {
    assert_string_equal (Mock.Serial, "");
    assert_int_equal (Submit (&Size), EFI_SUCCESS);
    TestExitBootServices ();
    assert_int_equal (Mock.CheckedCloses, 1);
    assert_false (TestSessionStillOpen ());
    return;
  }

  AssertRefused ();
  if (Mock.Protocol != NULL) {
    // The boot manager's warning names the query's TEEC error, or else its TPM code.
    memset (&Failure, 0xA5, sizeof (Failure));
    assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &Failure), EFI_SUCCESS);
    assert_int_equal (Failure.ClientStatus, EFI_SUCCESS);
    assert_int_equal (Failure.OpenResult, (Row->Result != TEEC_SUCCESS) ? Row->Result : Row->Code);
    assert_int_equal (Failure.OpenOrigin, TA);
    assert_int_equal (Failure.OpenAttempts, 1);
    assert_non_null (Failure.RevokeReason);
    assert_string_equal (Field (Mock.StatusVariable, "start"), "probe-failed");
    assert_string_equal (Field (Mock.StatusVariable, "commands"), "0");
    TestReadyToBoot ();
  }

  // The OS must find the single-session TA busy: no close, now or on a retried EBS.
  TestExitBootServices ();
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 0);
  assert_true (TestSessionStillOpen ());
}

/**
  Large-capacity negative control: without the probe, the upstream-contract
  session is published as usable, every reply then fails the frame check,
  and Tcg2Dxe's capability queries fail. The vendor contract passes them.
**/
STATIC void
UpstreamContractWithoutProbe (
  void  **State
  )
{
  STATIC CONST UINT8  PcrResponse[] = {
    0x80, 0x01, 0, 0, 0, 25, 0, 0, 0, 0,
    0, 0, 0, 0, 5, 0, 0, 0, 1, 0, 0x0b, 3, 0xff, 0xff, 0xff
  };
  TPML_PCR_SELECTION  Pcrs;
  UINTN               Round;

  memcpy (Mock.Response, PcrResponse, sizeof (PcrResponse));
  Mock.ResponseBytes = Mock.ReturnedSize = sizeof (PcrResponse);
  for (Round = 0; Round < 2; Round++) {
    Mock.SizeAtCapacity = (Round == 0);
    assert_int_equal (Tpm2GetCapabilityPcrs (&Pcrs), (Round == 0) ? EFI_DEVICE_ERROR : EFI_SUCCESS);
    // Rejected as malformed; the session itself stays up, failing forever.
    assert_true (TestUsable ());
  }

  assert_int_equal (Pcrs.count, 1);
}

/**
  One compatibility example per shipped status format, FtpmStatus and OEMF:
  every field, a broken client refusing the TA revocation, with a reason
  too long for the record.
**/
STATIC void
StatusFormats (
  void  **State
  )
{
  CHAR8   Reason[200];
  CHAR8   Kept[80];
  CHAR8   Expected[768];
  UINT32  Size = 32;

  memset (Reason, 'r', sizeof (Reason) - 1);
  Reason[sizeof (Reason) - 1] = 0;
  snprintf (Kept, sizeof (Kept), "%s", Reason);
  Mock.InvokeResult = TEEC_ERROR_GENERIC;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  Mock.ClientDiagnostics = (OPTEE_CLIENT_DIAGNOSTICS){ "RPC loop bound", 1024, TEEC_ERROR_COMMUNICATION, 1, TRUE, 37, 1024 };
  TestReadyToBoot ();
  assert_int_equal (Mock.Revoke->RevokeForBoot (Reason, EFI_DEVICE_ERROR), EFI_SUCCESS);
  assert_int_equal (Mock.Protocol->ReportStartFailure (Mock.Protocol, &(FTPM_START_FAILURE){ 0 }), EFI_SUCCESS);
  snprintf (
    Expected,
    sizeof (Expected),
    "client=Success open=0x0/4 session=open commands=1 failures=1 last-failure=0xFFFF0000/4 "
    "open-attempts=1 opens=0x0/4 start=ok warned=1 probe=0x0/4/0x0 probe-data=- held=1 "
    "revoked=\"%s\" ta-revoke=0xFFFF0006/1\r\n",
    Kept
    );
  assert_string_equal (Mock.StatusVariable, Expected);
  TestExitBootServices ();
  snprintf (
    Expected,
    sizeof (Expected),
    "FTPM stage=ebs-held client=Success open=0x0/4 commands=1 failures=1 first-failure=0xFFFF0000/4 "
    "closes=0 close=0x0 client-broken=1 broken-call=37 broken-rpcs=1024 "
    "rejects=1 first-reject=\"RPC loop bound\" value=0x400 status=0xFFFF000E "
    "open-attempts=1 opens=0x0/4 start=ok warned=1 probe=0x0/4/0x0 probe-data=- held=1 "
    "revoked=\"%s\" ta-revoke=0xFFFF0006/1\n",
    Kept
    );
  assert_string_equal (TestAcpiStatusText (), Expected);
  assert_int_equal (TestAcpiStatusRevision (), 4);
}

/**
  OEMF follows the boot from ReadyToBoot through ExitBootServices in place,
  where variables and the console are off limits; the first failure stays.
**/
STATIC void
AcpiStatusLifecycle (
  void  **State
  )
{
  UINT32  Size = 32;
  UINTN   Writes;

  assert_null (TestAcpiStatusText ());
  Mock.InvokeResult = TEEC_ERROR_GENERIC;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  TestReadyToBoot ();
  Writes = Mock.VariableWrites;
  assert_string_equal (Field (Mock.StatusVariable, "failures"), "1");
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "rtb");
  assert_string_equal (Field (TestAcpiStatusText (), "failures"), "1");

  TestBeforeExitBootServices ();
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "before-ebs");
  Mock.AtEbs        = TRUE;
  Mock.InvokeResult = TEEC_ERROR_COMMUNICATION;
  Size              = 32;
  assert_int_equal (Submit (&Size), EFI_DEVICE_ERROR);
  assert_string_equal (Field (TestAcpiStatusText (), "commands"), "2");
  assert_string_equal (Field (TestAcpiStatusText (), "failures"), "2");
  assert_string_equal (Field (TestAcpiStatusText (), "first-failure"), "0xFFFF0000/4");
  // The lost session is revoked and held, recorded without a signal.
  assert_string_equal (Field (TestAcpiStatusText (), "revoked"), "TPM transport failed");
  assert_int_equal (Mock.RevokedSignals, 0);

  TestExitBootServices ();
  assert_string_equal (Field (TestAcpiStatusText (), "stage"), "ebs-held");
  assert_true (TestSessionStillOpen ());
  assert_int_equal (Mock.VariableWrites, Writes);
  assert_int_equal (Mock.ConsoleWrites, 0);
}

typedef struct {
  EFI_STATUS    Locate;
  EFI_STATUS    Install;
  BOOLEAN       Hidden;
} ACPI_ROW;

STATIC CONST ACPI_ROW  mAcpiRows[] = {
  { EFI_NOT_FOUND, EFI_SUCCESS, FALSE },
  { EFI_SUCCESS,   NOMEM,       FALSE },
  // A table whose live copy cannot be found would freeze at ReadyToBoot.
  { EFI_SUCCESS,   EFI_SUCCESS, TRUE  },
};

/** Without OEMF the boot goes on, noted on serial only, attempted once. **/
STATIC void
AcpiStatusUnavailable (
  void  **State
  )
{
  CONST ACPI_ROW  *Row = *State;

  Mock.AcpiLocateResult  = Row->Locate;
  Mock.AcpiInstallResult = Row->Install;
  Mock.AcpiCopyHidden    = Row->Hidden;
  TestReadyToBoot ();
  TestReadyToBoot ();
  assert_null (TestAcpiStatusText ());
  assert_int_equal (Mock.AcpiUninstalls, Row->Hidden);
  assert_string_not_equal (Mock.Serial, "");
  assert_int_equal (Mock.ConsoleWrites, 0);
  TestExitBootServices ();
  assert_int_equal (Mock.CheckedCloses, 1);
  assert_false (TestSessionStillOpen ());
}

int
main (
  void
  )
{
  STATIC HOST_TESTS  Tests;

  HOST_ROWS (&Tests, Response, Before, mResponseRows);
  HOST_ROWS (&Tests, ClientBroken, Before, mClientRows);
  HOST_TEST (&Tests, TpmError, Before);
  HOST_TEST (&Tests, CommandContract, Before);
  HOST_TEST (&Tests, CapabilityConsumer, Before);
  HOST_ROWS (&Tests, Close, Before, mCloseRows);
  HOST_TEST (&Tests, CommandsUntilClose, Before);
  HOST_ROWS (&Tests, Revoke, Fresh, mRevokeRows);
  HOST_TEST (&Tests, RevokeWithoutPool, Before);
  HOST_TEST (&Tests, RevokeSignalFails, Before);
  HOST_TEST (&Tests, RevokeAtExitBootServices, Before);
  HOST_ROWS (&Tests, Start, Fresh, mStartRows);
  HOST_ROWS (&Tests, Probe, Fresh, mProbeRows);
  HOST_TEST (&Tests, UpstreamContractWithoutProbe, Before);
  HOST_TEST (&Tests, StatusFormats, Before);
  HOST_TEST (&Tests, AcpiStatusLifecycle, Before);
  HOST_ROWS (&Tests, AcpiStatusUnavailable, Before, mAcpiRows);
  return HOST_RUN (&Tests);
}
