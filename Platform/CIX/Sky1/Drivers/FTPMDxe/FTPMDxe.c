/** @file
  Firmware TPM on Sky1: loads CIX's fTPM trusted application into OP-TEE and
  exposes it to Tcg2Dxe through FTPM_INIT_PROTOCOL.

  The TA is a single-instance, keep-alive instance without multi-session
  support, and keeps its NV in OP-TEE's secure NOR storage. Firmware closes
  its session after Tcg2Dxe has recorded the ExitBootServices events, so the
  OS can open the same instance and observe the PCRs firmware extended.
  A TA that fails the start-up self-test query is never published as usable,
  and is revoked for the rest of the boot; see ProbeFtpm. Any later TPM or
  measurement fault revokes it the same way instead of stopping the boot
  (EDKII_TPM2_REVOKE_PROTOCOL): the TA refuses every later command and
  session, the transport refuses every later command, and the session is
  held through ExitBootServices, so the OS cannot use it either; Tcg2Dxe
  then reports the TPM absent. See RevokeForBoot.

  The outcome is published in the volatile variable FtpmStatus under
  gCixFtpmInitProtocolGuid, readable from the OS for diagnostics. From
  ReadyToBoot on, the OEM ACPI table OEMF also carries it as one ASCII line,
  rewritten in place through ExitBootServices, where variables are unsafe.
  Both record every OpenSession attempt, whether the TPM started, whether
  it was revoked, and whether the boot manager warned that a failed TPM
  leaves the boot unmeasured.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Guid/EventGroup.h>
#include <IndustryStandard/Acpi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/OpteeClientApiLib.h>
#include <Library/OpteeTrustedAppGuids.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/tee_client_api.h>
#include <Protocol/FTPMInitProtocol.h>
#include <Protocol/AcpiSystemDescriptionTable.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/Tpm2Revoke.h>
#include "../../Library/OpteeClientApiLib/OpteeClientDiagnostics.h"

//
// fTPM TA command: [in] memref[0] TPM command, [in/out] memref[1] response.
//
#define FTPM_TA_SUBMIT_COMMAND  0
//
// One-way for the instance (SINGLE_INSTANCE | KEEP_ALIVE: until reboot):
// every later command and new session gets TEE_ERROR_ACCESS_DENIED.
// No parameters. optee-ftpm-sky1 363c8ff, include/ftpm_ta.h.
//
#define FTPM_TA_REVOKE          0x80000001
#define FTPM_TA_MAX_COMMAND     0x1000
#define FTPM_TA_MAX_RESPONSE    0x1000

#define FTPM_STATUS_VARIABLE  L"FtpmStatus"

//
// OpenSession attempts when the TA dies while being created; see OpenFtpmSession.
// The delay outlasts a 4 KiB sector erase (W25Q64JW tSE max 400 ms) that the
// dead instance may have left running on the secure NOR.
//
#define FTPM_OPEN_ATTEMPTS_MAX     3
#define FTPM_OPEN_RETRY_DELAY_US   500000

//
// "OEMx" signatures are reserved for OEM tables; Linux exposes this one at
// /sys/firmware/acpi/tables/OEMF and never loads it as AML. Revision 2 grew
// the text and appended the open-attempts, opens, start and warned fields;
// revision 3 appended the probe, probe-data and held fields; revision 4
// grew the text and appended the revoked, ta-revoke and ta fields.
//
#define FTPM_ACPI_STATUS_SIGNATURE  SIGNATURE_32 ('O', 'E', 'M', 'F')
#define FTPM_ACPI_STATUS_REVISION   4
#define FTPM_ACPI_STATUS_TEXT_SIZE  768

//
// Leading outData bytes of the probe reply kept for diagnostics: in TPM
// failure mode, the reference implementation's failing function, line and code.
//
#define FTPM_PROBE_DATA_MAX  12

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER    Header;
  CHAR8                          Text[FTPM_ACPI_STATUS_TEXT_SIZE];
} FTPM_ACPI_STATUS_TABLE;
#pragma pack()

STATIC TEEC_Context  mContext;
STATIC TEEC_Session  mSession;
STATIC BOOLEAN       mSessionOpen;
STATIC EFI_EVENT     mBeforeExitBootServicesEvent;
STATIC EFI_EVENT     mExitBootServicesEvent;
STATIC EFI_EVENT     mRevokedEvent;
STATIC BOOLEAN       mSessionUsable;
STATIC BOOLEAN       mCommandBusy;
STATIC UINT8         mResponseBuffer[FTPM_TA_MAX_RESPONSE];

//
// Diagnostics, published by PublishStatus().
//
STATIC EFI_STATUS   mClientStatus = EFI_NOT_STARTED;
STATIC TEEC_Result  mOpenResult;
STATIC UINT32       mOpenOrigin;
STATIC UINT32       mCommands;
STATIC UINT32       mFailures;
STATIC TEEC_Result  mLastFailure;
STATIC UINT32       mLastFailureOrigin;
STATIC TEEC_Result  mCloseResult;
STATIC UINT32       mCloses;
STATIC UINT32       mOpenAttempts;
STATIC TEEC_Result  mOpenResults[FTPM_OPEN_ATTEMPTS_MAX];
STATIC UINT32       mOpenOrigins[FTPM_OPEN_ATTEMPTS_MAX];
STATIC EFI_STATUS   mPublishStatus = EFI_SUCCESS;
STATIC BOOLEAN      mStartFailureWarned;
STATIC BOOLEAN      mProbed;
STATIC BOOLEAN      mProbeFailed;
STATIC TEEC_Result  mProbeResult;
STATIC UINT32       mProbeOrigin;
STATIC UINT32       mProbeCode;
STATIC UINT8        mProbeData[FTPM_PROBE_DATA_MAX];
STATIC UINTN        mProbeDataSize;
STATIC BOOLEAN      mRevoked;
STATIC CHAR8        mRevokeReason[80];
STATIC BOOLEAN      mTaRevokeSent;
STATIC TEEC_Result  mTaRevokeResult;
STATIC UINT32       mTaRevokeOrigin;
STATIC BOOLEAN      mBootServicesExiting;

//
// The installed OEMF copy, written in place after ReadyToBoot.
//
STATIC FTPM_ACPI_STATUS_TABLE  *mAcpiStatus;
STATIC BOOLEAN                 mAcpiStatusAttempted;
STATIC BOOLEAN                 mAcpiStatusBusy;
STATIC BOOLEAN                 mAcpiStatusDirty;
STATIC CONST CHAR8             *mStage = "rtb";

/** Emit status-only diagnostics without allocation, including at EBS. **/
STATIC
VOID
ReportDecision (
  IN CONST CHAR8  *Decision,
  IN UINTN        Status,
  IN BOOLEAN      TeecStatus,
  IN BOOLEAN      SerialOnly
  )
{
  CHAR8   Text[192];
  CHAR16  ConsoleText[192];
  UINTN   Length;
  UINTN   Index;

  if (TeecStatus) {
    Length = AsciiSPrint (Text, sizeof (Text), "TPM FTPMDxe: %a (0x%08x)\r\n", Decision, (UINT32)Status);
  } else {
    Length = AsciiSPrint (Text, sizeof (Text), "TPM FTPMDxe: %a (%r)\r\n", Decision, Status);
  }

  SerialPortWrite ((UINT8 *)Text, Length);
  if (!SerialOnly && (gST != NULL) && (gST->ConOut != NULL)) {
    for (Index = 0; Index <= Length; Index++) {
      ConsoleText[Index] = (CHAR16)(UINT8)Text[Index];
    }

    gST->ConOut->OutputString (gST->ConOut, ConsoleText);
  }
}

/**
  Erase owned authorization-bearing copies even under link-time optimization.

  @param[in,out] Buffer  Storage owned by this driver.
  @param[in]     Size    Number of bytes to erase.
**/
STATIC
VOID
ScrubBuffer (
  IN OUT VOID  *Buffer,
  IN UINTN     Size
  )
{
  volatile UINT8  *Byte;

  Byte = (volatile UINT8 *)Buffer;
  while (Size-- != 0) {
    *Byte++ = 0;
  }
}

/**
  The OP-TEE client or the TA session failed to start, or the session failed
  the self-test query: nothing is measured.
**/
STATIC
BOOLEAN
StartFailed (
  VOID
  )
{
  return EFI_ERROR (mClientStatus) || (mOpenResult != TEEC_SUCCESS) || mProbeFailed;
}

STATIC
CONST CHAR8 *
StartState (
  VOID
  )
{
  if (mProbeFailed) {
    return "probe-failed";
  }

  if (StartFailed ()) {
    return "failed";
  }

  return EFI_ERROR (mPublishStatus) ? "unpublished" : "ok";
}

/**
  Render every OpenSession result as "result/origin[,result/origin...]",
  or "-" before the first attempt. Plain memory writes only.
**/
STATIC
VOID
FormatOpenHistory (
  OUT CHAR8  *Buffer,
  IN  UINTN  Size
  )
{
  UINTN  Index;
  UINTN  Length;

  Buffer[0] = '-';
  Buffer[1] = '\0';
  Length = 0;
  for (Index = 0; Index < mOpenAttempts; Index++) {
    Length += AsciiSPrint (
                           Buffer + Length,
                           Size - Length,
                           "%a0x%x/%u",
                           (Index == 0) ? "" : ",",
                           mOpenResults[Index],
                           mOpenOrigins[Index]
                           );
  }
}

/**
  Render "probe=result/origin/code probe-data=hex held=0|1", with "-" for
  a probe that did not run and for empty data; held is a revoked, still
  open session. Plain memory writes only.
**/
STATIC
VOID
FormatProbe (
  OUT CHAR8  *Buffer,
  IN  UINTN  Size
  )
{
  UINTN  Index;
  UINTN  Length;

  if (mProbed) {
    Length = AsciiSPrint (Buffer, Size, "probe=0x%x/%u/0x%x probe-data=", mProbeResult, mProbeOrigin, mProbeCode);
  } else {
    Length = AsciiSPrint (Buffer, Size, "probe=- probe-data=");
  }

  if (mProbeDataSize == 0) {
    Length += AsciiSPrint (Buffer + Length, Size - Length, "-");
  }

  for (Index = 0; Index < mProbeDataSize; Index++) {
    Length += AsciiSPrint (Buffer + Length, Size - Length, "%02x", mProbeData[Index]);
  }

  AsciiSPrint (Buffer + Length, Size - Length, " held=%u", (UINT32)(mRevoked && mSessionOpen));
}

/**
  Render "revoked=\"reason\" ta-revoke=result/origin", with "-" before a
  revocation and for a TA call that was not made, and " ta=dead" if the TA
  instance was already dead. Plain memory writes only.
**/
STATIC
VOID
FormatRevoke (
  OUT CHAR8  *Buffer,
  IN  UINTN  Size
  )
{
  UINTN  Length;

  if (!mRevoked) {
    AsciiSPrint (Buffer, Size, "revoked=- ta-revoke=-");
    return;
  }

  Length = AsciiSPrint (Buffer, Size, "revoked=\"%a\" ta-revoke=", mRevokeReason);
  if (!mTaRevokeSent) {
    AsciiSPrint (Buffer + Length, Size - Length, "-");
    return;
  }

  Length += AsciiSPrint (Buffer + Length, Size - Length, "0x%x/%u", mTaRevokeResult, mTaRevokeOrigin);
  if (mTaRevokeResult == TEEC_ERROR_TARGET_DEAD) {
    AsciiSPrint (Buffer + Length, Size - Length, " ta=dead");
  }
}

STATIC
VOID
PublishStatus (
  VOID
  )
{
  CHAR8  Text[512];
  CHAR8  Opens[FTPM_OPEN_ATTEMPTS_MAX * 24];
  CHAR8  Probe[96];
  CHAR8  Revoke[144];
  UINTN  Length;

  FormatOpenHistory (Opens, sizeof (Opens));
  FormatProbe (Probe, sizeof (Probe));
  FormatRevoke (Revoke, sizeof (Revoke));
  Length = AsciiSPrint (
                        Text,
                        sizeof (Text),
                        "client=%r open=0x%x/%u session=%a commands=%u failures=%u last-failure=0x%x/%u "
                        "open-attempts=%u opens=%a start=%a warned=%u %a %a\n",
                        mClientStatus,
                        mOpenResult,
                        mOpenOrigin,
                        mSessionOpen ? "open" : "closed",
                        mCommands,
                        mFailures,
                        mLastFailure,
                        mLastFailureOrigin,
                        mOpenAttempts,
                        Opens,
                        StartState (),
                        (UINT32)mStartFailureWarned,
                        Probe,
                        Revoke
                        );
  gRT->SetVariable (
                    FTPM_STATUS_VARIABLE,
                    &gCixFtpmInitProtocolGuid,
                    EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Length,
                    Text
                    );
}

/**
  Render the status line into Table and fix its checksum. Plain memory
  writes only (no allocation, protocol, variable or console), so it is safe
  inside ExitBootServices notifications.
**/
STATIC
VOID
RenderAcpiStatus (
  OUT FTPM_ACPI_STATUS_TABLE  *Table
  )
{
  OPTEE_CLIENT_DIAGNOSTICS  Client;
  CHAR8                     Opens[FTPM_OPEN_ATTEMPTS_MAX * 24];
  CHAR8                     Probe[96];
  CHAR8                     Revoke[144];
  UINTN                     Length;

  OpteeClientGetDiagnostics (&Client);
  FormatOpenHistory (Opens, sizeof (Opens));
  FormatProbe (Probe, sizeof (Probe));
  FormatRevoke (Revoke, sizeof (Revoke));
  ZeroMem (Table->Text, sizeof (Table->Text));
  Length = AsciiSPrint (
                        Table->Text,
                        sizeof (Table->Text),
                        "FTPM stage=%a client=%r open=0x%x/%u commands=%u failures=%u first-failure=0x%x/%u "
                        "closes=%u close=0x%x client-broken=%u broken-call=%u broken-rpcs=%u "
                        "rejects=%u first-reject=\"%a\" value=0x%lx status=0x%lx "
                        "open-attempts=%u opens=%a start=%a warned=%u %a %a",
                        mStage,
                        mClientStatus,
                        mOpenResult,
                        mOpenOrigin,
                        mCommands,
                        mFailures,
                        mLastFailure,
                        mLastFailureOrigin,
                        mCloses,
                        mCloseResult,
                        (UINT32)Client.Broken,
                        Client.BrokenCall,
                        Client.BrokenRpcs,
                        Client.Rejects,
                        (Client.FirstCheck != NULL) ? Client.FirstCheck : "-",
                        Client.FirstValue,
                        Client.FirstStatus,
                        mOpenAttempts,
                        Opens,
                        StartState (),
                        (UINT32)mStartFailureWarned,
                        Probe,
                        Revoke
                        );

  // PrintLib would expand "\n" to CR LF; end the line Unix-style. The
  // buffer was zeroed, so the terminator and padding stay NUL.
  if (Length < sizeof (Table->Text) - 1) {
    Table->Text[Length] = '\n';
  }

  Table->Header.Checksum = 0;
  Table->Header.Checksum = CalculateCheckSum8 ((CONST UINT8 *)Table, sizeof (*Table));
}

/**
  Refresh the installed table, optionally advancing the stage. A failure
  submitted from a higher-TPL notification while a refresh is in progress
  marks it dirty and the outer refresh renders again.

  @param[in] Stage  New stage literal, or NULL to keep the current one.
**/
STATIC
VOID
UpdateAcpiStatus (
  IN CONST CHAR8  *Stage OPTIONAL
  )
{
  if (Stage != NULL) {
    mStage = Stage;
  }

  if (mAcpiStatus == NULL) {
    return;
  }

  mAcpiStatusDirty = TRUE;
  if (mAcpiStatusBusy) {
    return;
  }

  mAcpiStatusBusy = TRUE;
  while (mAcpiStatusDirty) {
    mAcpiStatusDirty = FALSE;
    RenderAcpiStatus (mAcpiStatus);
  }

  mAcpiStatusBusy = FALSE;
}

/**
  Install OEMF and keep the address of AcpiTableDxe's copy for in-place
  updates. Any failure only loses the table; boot continues.
**/
STATIC
VOID
InstallAcpiStatus (
  VOID
  )
{
  EFI_ACPI_TABLE_PROTOCOL  *AcpiTable;
  EFI_ACPI_SDT_PROTOCOL    *AcpiSdt;
  EFI_ACPI_SDT_HEADER      *Installed;
  EFI_ACPI_TABLE_VERSION   Version;
  FTPM_ACPI_STATUS_TABLE   Table;
  UINTN                    TableKey;
  UINTN                    Key;
  UINTN                    Index;
  EFI_STATUS               Status;

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&AcpiTable);
  if (!EFI_ERROR (Status)) {
    Status = gBS->LocateProtocol (&gEfiAcpiSdtProtocolGuid, NULL, (VOID **)&AcpiSdt);
  }

  if (EFI_ERROR (Status)) {
    ReportDecision ("ACPI status table unavailable", Status, FALSE, TRUE);
    return;
  }

  ZeroMem (&Table, sizeof (Table));
  Table.Header.Signature       = FTPM_ACPI_STATUS_SIGNATURE;
  Table.Header.Length          = sizeof (Table);
  Table.Header.Revision        = FTPM_ACPI_STATUS_REVISION;
  CopyMem (Table.Header.OemId, "CIXTEK", sizeof (Table.Header.OemId));
  Table.Header.OemTableId      = SIGNATURE_64 ('F', 'T', 'P', 'M', 'D', 'I', 'A', 'G');
  Table.Header.OemRevision     = 1;
  Table.Header.CreatorId       = SIGNATURE_32 ('C', 'I', 'X', ' ');
  Table.Header.CreatorRevision = 1;
  RenderAcpiStatus (&Table);
  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Table, sizeof (Table), &TableKey);
  if (EFI_ERROR (Status)) {
    ReportDecision ("ACPI status table not installed", Status, FALSE, TRUE);
    return;
  }

  for (Index = 0; !EFI_ERROR (AcpiSdt->GetAcpiTable (Index, &Installed, &Version, &Key)); Index++) {
    if (Key == TableKey) {
      if ((Installed->Signature == FTPM_ACPI_STATUS_SIGNATURE) && (Installed->Length == sizeof (Table))) {
        mAcpiStatus = (FTPM_ACPI_STATUS_TABLE *)Installed;
      }

      break;
    }
  }

  if (mAcpiStatus == NULL) {
    // A frozen ReadyToBoot snapshot would misreport the EBS windows.
    AcpiTable->UninstallAcpiTable (AcpiTable, TableKey);
    ReportDecision ("ACPI status table copy not found, removed", EFI_NOT_FOUND, FALSE, TRUE);
  }
}

/** The single TA session is private to this driver; never hand it out. **/
STATIC
EFI_STATUS
EFIAPI
FtpmOpenSession (
  IN FTPM_INIT_PROTOCOL  *This
  )
{
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
FtpmGetSession (
  IN  FTPM_INIT_PROTOCOL  *This,
  OUT TEEC_Context        *Context,
  OUT TEEC_Session        *Session
  )
{
  return EFI_UNSUPPORTED;
}

STATIC
BOOLEAN
EFIAPI
FtpmGetStatus (
  IN FTPM_INIT_PROTOCOL  *This
  )
{
  return mSessionUsable;
}

STATIC
EFI_STATUS
EFIAPI
FtpmReportStartFailure (
  IN  FTPM_INIT_PROTOCOL  *This,
  OUT FTPM_START_FAILURE  *Failure
  )
{
  if (!StartFailed () && !mRevoked) {
    return EFI_NOT_FOUND;
  }

  Failure->ClientStatus = mClientStatus;
  Failure->OpenResult   = mOpenResult;
  Failure->OpenOrigin   = mOpenOrigin;
  Failure->OpenAttempts = mOpenAttempts;
  Failure->RevokeReason = mRevoked ? mRevokeReason : NULL;
  if (mProbeFailed) {
    Failure->OpenResult = (mProbeResult != TEEC_SUCCESS) ? mProbeResult : mProbeCode;
    Failure->OpenOrigin = mProbeOrigin;
  }

  if (!mStartFailureWarned) {
    // The boot manager runs before ReadyToBoot: the variable is still safe.
    mStartFailureWarned = TRUE;
    PublishStatus ();
    UpdateAcpiStatus (NULL);
  }

  return EFI_SUCCESS;
}

/**
  Run one command in the TA and validate the complete frame before
  publishing any response bytes.

  @param[in]     InputSize   Command bytes, including the ten-byte header.
  @param[in]     Input       TPM command in wire byte order.
  @param[in,out] OutputSize  Capacity on entry; validated or required size on exit.
  @param[out]    Output      Receives bytes only after a validated success.
  @param[out]    Result      TEEC result; TEEC_ERROR_BAD_FORMAT for a reply
                             that failed the frame checks.
  @param[out]    Origin      TEEC origin of the call.

  @retval EFI_SUCCESS            A complete, bounded TPM response was returned.
  @retval EFI_BUFFER_TOO_SMALL   A genuine short-buffer reply supplied its size.
  @retval EFI_DEVICE_ERROR       The TA failed or returned malformed framing.
**/
STATIC
EFI_STATUS
ExchangeCommand (
  IN     UINT32       InputSize,
  IN     UINT8        *Input,
  IN OUT UINT32       *OutputSize,
  OUT    UINT8        *Output,
  OUT    TEEC_Result  *Result,
  OUT    UINT32       *Origin
  )
{
  TEEC_Operation            Operation;
  OPTEE_CLIENT_DIAGNOSTICS  Client;
  UINT32                    Capacity;
  UINTN                     ResponseSize;
  UINT16                    Tag;
  EFI_STATUS                Status;

  //
  // The client copies the command into shared memory before the TA runs.
  // The response buffer is fixed DXE storage, including during Tcg2Dxe's
  // final EBS measurements; caller output is never written before checks.
  //
  Capacity    = MIN (*OutputSize, sizeof (mResponseBuffer));
  *OutputSize = 0;
  ZeroMem (mResponseBuffer, sizeof (mResponseBuffer));
  ZeroMem (&Operation, sizeof (Operation));
  Operation.paramTypes = TEEC_PARAM_TYPES (
                                           TEEC_MEMREF_TEMP_INPUT,
                                           TEEC_MEMREF_TEMP_INOUT,
                                           TEEC_NONE,
                                           TEEC_NONE
                                           );
  Operation.params[0].tmpref.buffer = Input;
  Operation.params[0].tmpref.size   = InputSize;
  Operation.params[1].tmpref.buffer = mResponseBuffer;
  Operation.params[1].tmpref.size   = Capacity;

  *Origin      = TEEC_ORIGIN_API;
  *Result      = TEEC_InvokeCommand (&mSession, FTPM_TA_SUBMIT_COMMAND, &Operation, Origin);
  ResponseSize = Operation.params[1].tmpref.size;
  Status       = EFI_DEVICE_ERROR;
  if (*Result == TEEC_ERROR_SHORT_BUFFER) {
    if ((ResponseSize > Capacity) && (ResponseSize >= sizeof (TPM2_RESPONSE_HEADER)) &&
        (ResponseSize <= sizeof (mResponseBuffer)))
    {
      *OutputSize = (UINT32)ResponseSize;
      Status      = EFI_BUFFER_TOO_SMALL;
    }
  } else if (*Result == TEEC_SUCCESS) {
    if ((ResponseSize >= sizeof (TPM2_RESPONSE_HEADER)) && (ResponseSize <= Capacity)) {
      Tag = SwapBytes16 (ReadUnaligned16 ((CONST UINT16 *)mResponseBuffer));
      if (((Tag == TPM_ST_NO_SESSIONS) || (Tag == TPM_ST_SESSIONS)) &&
          (SwapBytes32 (ReadUnaligned32 ((CONST UINT32 *)(mResponseBuffer + 2))) == ResponseSize))
      {
        CopyMem (Output, mResponseBuffer, ResponseSize);
        *OutputSize = (UINT32)ResponseSize;
        Status      = EFI_SUCCESS;
      }
    }
  } else {
    // A client latched broken (thread limit, unknown SMC) refuses every later call.
    OpteeClientGetDiagnostics (&Client);
    if (Client.Broken || (*Result == TEEC_ERROR_TARGET_DEAD) || (*Result == TEEC_ERROR_COMMUNICATION) ||
        (*Result == TEEC_ERROR_BAD_STATE) || (*Result == TEEC_ERROR_SECURITY))
    {
      mSessionUsable = FALSE;
    }
  }

  if ((Status == EFI_DEVICE_ERROR) &&
      ((*Result == TEEC_SUCCESS) || (*Result == TEEC_ERROR_SHORT_BUFFER)))
  {
    *Result = TEEC_ERROR_BAD_FORMAT;
  }

  ScrubBuffer (mResponseBuffer, sizeof (mResponseBuffer));
  return Status;
}

STATIC
VOID
RevokeForBoot (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  );

/**
  Validate the command and submit it through ExchangeCommand.

  @param[in]     This        Protocol instance.
  @param[in]     InputSize   Command bytes, including the ten-byte header.
  @param[in]     Input       TPM command in wire byte order.
  @param[in,out] OutputSize  Capacity on entry; validated or required size on exit.
  @param[out]    Output      Receives bytes only after a validated success.

  @retval EFI_SUCCESS            A complete, bounded TPM response was returned.
  @retval EFI_BUFFER_TOO_SMALL   A genuine short-buffer reply supplied its size.
  @retval EFI_INVALID_PARAMETER  The command or pointer contract is invalid.
  @retval EFI_NOT_READY          The firmware session is not usable.
  @retval EFI_DEVICE_ERROR       The TA failed or returned malformed framing.
**/
STATIC
EFI_STATUS
EFIAPI
FtpmSubmitCommand (
  IN     FTPM_INIT_PROTOCOL  *This,
  IN     UINT32              InputSize,
  IN     UINT8               *Input,
  IN OUT UINT32              *OutputSize,
  OUT    UINT8               *Output
  )
{
  TEEC_Result  Result;
  UINT32       Origin;
  EFI_STATUS   Status;

  if ((Input == NULL) || (OutputSize == NULL) ||
      ((Output == NULL) && (*OutputSize != 0)) ||
      (InputSize < sizeof (TPM2_COMMAND_HEADER)) ||
      (InputSize > FTPM_TA_MAX_COMMAND) ||
      (SwapBytes32 (ReadUnaligned32 ((CONST UINT32 *)(Input + 2))) != InputSize))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (!FtpmGetStatus (This) || mCommandBusy) {
    return EFI_NOT_READY;
  }

  mCommandBusy = TRUE;
  mCommands++;
  Status = ExchangeCommand (InputSize, Input, OutputSize, Output, &Result, &Origin);
  if (Status == EFI_DEVICE_ERROR) {
    // Diagnostics only: variable services may themselves use OP-TEE at EBS.
    if (mFailures++ == 0) {
      mLastFailure       = Result;
      mLastFailureOrigin = Origin;
    }

    UpdateAcpiStatus (NULL);
  }

  mCommandBusy = FALSE;
  if (!mSessionUsable) {
    // The exchange lost the session: a fatal transport failure.
    RevokeForBoot ("TPM transport failed", Status);
  }

  return Status;
}

/**
  Revoke the TPM for the rest of this boot; see EDKII_TPM2_REVOKE_PROTOCOL.
  One-way: the first reason is kept. Tcg2Dxe learns of it through the event
  retained at entry, before the TA call and any publication, so that neither
  a slow TA nor exhausted pool can leave it reporting the TPM present.
  Safe in ExitBootServices notifications: the TA call uses the client's
  static resources, and from BeforeExitBootServices on only serial and OEMF
  diagnostics are written and Tcg2Dxe, the only revoker left, reports its
  own revocation.

  An instance that already died (TEE_ERROR_TARGET_DEAD) cannot be told to
  refuse: OP-TEE destroyed it, and an OS that runs tee-supplicant with the
  TA binary can load a fresh instance with reset PCRs. Firmware cannot
  prevent that; OEMF records it as ta=dead.

  @param[in] Reason  Why PCR protection is unproven.
  @param[in] Status  The failure that left it unproven.
**/
STATIC
VOID
RevokeForBoot (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  )
{
  TEEC_Operation  Operation;
  CHAR8           Decision[160];
  EFI_STATUS      SignalStatus;

  if (mRevoked) {
    return;
  }

  // The transport refuses from now on; OnExitBootServices holds the session.
  mRevoked       = TRUE;
  mSessionUsable = FALSE;
  AsciiSPrint (mRevokeReason, sizeof (mRevokeReason), "%a", Reason);
  SignalStatus = mBootServicesExiting ? EFI_SUCCESS : gBS->SignalEvent (mRevokedEvent);
  if (mSessionOpen) {
    mTaRevokeSent   = TRUE;
    mTaRevokeOrigin = TEEC_ORIGIN_API;
    if (mCommandBusy) {
      // Never re-enter the client from a notification that interrupted a command.
      mTaRevokeResult = TEEC_ERROR_BUSY;
    } else {
      ZeroMem (&Operation, sizeof (Operation));
      Operation.paramTypes = TEEC_PARAM_TYPES (TEEC_NONE, TEEC_NONE, TEEC_NONE, TEEC_NONE);
      mTaRevokeResult      = TEEC_InvokeCommand (&mSession, FTPM_TA_REVOKE, &Operation, &mTaRevokeOrigin);
    }

    AsciiSPrint (
                 Decision,
                 sizeof (Decision),
                 "TPM revoked for this boot (%a), TA revoke 0x%x/%u, session held",
                 mRevokeReason,
                 mTaRevokeResult,
                 mTaRevokeOrigin
                 );
  } else {
    AsciiSPrint (Decision, sizeof (Decision), "TPM revoked for this boot (%a), no TA session", mRevokeReason);
  }

  ReportDecision (Decision, Status, FALSE, mBootServicesExiting);
  if (EFI_ERROR (SignalStatus)) {
    ReportDecision ("revocation not signaled to Tcg2Dxe", SignalStatus, FALSE, FALSE);
  }

  if (!mBootServicesExiting) {
    PublishStatus ();
  }

  UpdateAcpiStatus (NULL);
}

STATIC
EFI_STATUS
EFIAPI
FtpmRevoke (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  )
{
  RevokeForBoot (Reason, Status);
  return EFI_SUCCESS;
}

STATIC FTPM_INIT_PROTOCOL  mFtpmProtocol = {
  FtpmGetSession,
  FtpmOpenSession,
  FtpmGetStatus,
  FtpmSubmitCommand,
  FtpmReportStartFailure
};

STATIC EDKII_TPM2_REVOKE_PROTOCOL  mRevokeProtocol = {
  FtpmRevoke
};

/**
  Runs before DXE Core accepts the OS memory-map key, so before Tcg2Dxe's
  TPL_NOTIFY final measurements submit through this transport. Console
  output allocates pool; keep client diagnostics on the serial port only.
**/
STATIC
VOID
EFIAPI
OnBeforeExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mBootServicesExiting = TRUE;
  OpteeClientApiExitBootServices ();
  UpdateAcpiStatus ("before-ebs");
}

/**
  Runs at TPL_CALLBACK, after Tcg2Dxe's TPL_NOTIFY final measurements.
  Preserve failed-close ownership but allow OS handoff: the OS may boot
  without a TPM if it cannot open the single-session TA. A revoked session
  is held on purpose. No variable calls.
**/
STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  TEEC_Result  Result;

  // Records the final measurements even if the close below never returns.
  UpdateAcpiStatus ("ebs");
  mSessionUsable = FALSE;
  if (mRevoked) {
    // The OS must not open a TPM whose PCRs are unproven; see RevokeForBoot.
    UpdateAcpiStatus ("ebs-held");
    return;
  }

  if (mSessionOpen) {
    // The client uses static SHM and allocation records reserved at init.
    Result       = OpteeClientCloseSession (&mSession);
    mCloseResult = Result;
    mCloses++;
    if (Result != TEEC_SUCCESS) {
      UpdateAcpiStatus ("ebs-close");
      ReportDecision ("EBS close failed, continuing OS handoff", Result, TRUE, TRUE);
      return;
    }

    mSessionOpen = FALSE;
  }

  UpdateAcpiStatus ("ebs-close");
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  PublishStatus ();
  if (!mAcpiStatusAttempted) {
    mAcpiStatusAttempted = TRUE;
    InstallAcpiStatus ();
  }

  UpdateAcpiStatus ("rtb");
}

/**
  Open the fTPM TA session.

  TEE_ERROR_TARGET_DEAD from the TEE means the TA panicked while it was being
  created and the core destroyed the instance; the next open loads it again
  from FV. Only that failure is retried, a bounded number of times. This
  runs before FTPM_INIT_PROTOCOL is published, so no TPM command, and in particular no
  measurement, has reached any instance of the TA.
**/
STATIC
VOID
OpenFtpmSession (
  VOID
  )
{
  CHAR8  Decision[96];

  for ( ; ;) {
    mOpenOrigin = TEEC_ORIGIN_API;
    mOpenResult = TEEC_OpenSession (
                                    &mContext,
                                    &mSession,
                                    (CONST TEEC_UUID *)&gOpteeFtpmTaGuid,
                                    TEEC_LOGIN_PUBLIC,
                                    NULL,
                                    NULL,
                                    &mOpenOrigin
                                    );
    mOpenResults[mOpenAttempts] = mOpenResult;
    mOpenOrigins[mOpenAttempts] = mOpenOrigin;
    mOpenAttempts++;
    if (mOpenResult == TEEC_SUCCESS) {
      mSessionOpen   = TRUE;
      mSessionUsable = TRUE;
      return;
    }

    if ((mOpenResult != TEEC_ERROR_TARGET_DEAD) || (mOpenOrigin != TEEC_ORIGIN_TEE) ||
        (mOpenAttempts == FTPM_OPEN_ATTEMPTS_MAX))
    {
      AsciiSPrint (
                   Decision,
                   sizeof (Decision),
                   "session open failed, origin %u, attempt %u/%u, TPM skipped",
                   mOpenOrigin,
                   mOpenAttempts,
                   FTPM_OPEN_ATTEMPTS_MAX
                   );
      ReportDecision (Decision, mOpenResult, TRUE, FALSE);
      return;
    }

    AsciiSPrint (
                 Decision,
                 sizeof (Decision),
                 "TA died while opening, attempt %u/%u, reloading",
                 mOpenAttempts,
                 FTPM_OPEN_ATTEMPTS_MAX
                 );
    ReportDecision (Decision, mOpenResult, TRUE, FALSE);
    gBS->Stall (FTPM_OPEN_RETRY_DELAY_US);
  }
}

/**
  Ask the opened TA for its self-test result before anything relies on it.

  Every later command takes the same path. A TA whose replies fail the frame
  checks (upstream optee_ftpm leaves the response size at capacity), or whose
  TPM is in failure mode, fails them all: Tcg2Dxe could not measure.
  Such a session is revoked instead (RevokeForBoot), so the
  TPM reads as failed and the boot manager warns and continues; the OS
  cannot use a TPM that measured nothing.
**/
STATIC
VOID
ProbeFtpm (
  VOID
  )
{
  TPM2_COMMAND_HEADER  Command;
  UINT8                Response[FTPM_TA_MAX_RESPONSE];
  UINT32               Size;
  UINT32               DataSize;
  BOOLEAN              Healthy;
  EFI_STATUS           Status;
  CHAR8                Decision[96];

  Command.tag         = SwapBytes16 (TPM_ST_NO_SESSIONS);
  Command.paramSize   = SwapBytes32 (sizeof (Command));
  Command.commandCode = SwapBytes32 (TPM_CC_GetTestResult);
  // Full capacity: the TA must never truncate, even in failure mode.
  Size    = sizeof (Response);
  Status  = ExchangeCommand (sizeof (Command), (UINT8 *)&Command, &Size, Response, &mProbeResult, &mProbeOrigin);
  mProbed = TRUE;
  Healthy = FALSE;
  if (Status == EFI_SUCCESS) {
    mProbeCode = SwapBytes32 (ReadUnaligned32 ((CONST UINT32 *)(Response + OFFSET_OF (TPM2_RESPONSE_HEADER, responseCode))));
    if (mProbeCode == TPM_RC_SUCCESS) {
      // outData (TPM2B_MAX_BUFFER), then testResult.
      DataSize = 0;
      if (Size >= sizeof (TPM2_RESPONSE_HEADER) + sizeof (UINT16)) {
        DataSize = SwapBytes16 (ReadUnaligned16 ((CONST UINT16 *)(Response + sizeof (TPM2_RESPONSE_HEADER))));
      }

      if (Size == sizeof (TPM2_RESPONSE_HEADER) + sizeof (UINT16) + DataSize + sizeof (UINT32)) {
        mProbeDataSize = MIN (DataSize, sizeof (mProbeData));
        CopyMem (mProbeData, Response + sizeof (TPM2_RESPONSE_HEADER) + sizeof (UINT16), mProbeDataSize);
        mProbeCode = SwapBytes32 (ReadUnaligned32 ((CONST UINT32 *)(Response + Size - sizeof (UINT32))));
        Healthy    = (mProbeCode == TPM_RC_SUCCESS) || (mProbeCode == TPM_RC_TESTING) ||
                     (mProbeCode == TPM_RC_NEEDS_TEST);
      } else {
        mProbeResult = TEEC_ERROR_BAD_FORMAT;
      }
    }
  }

  if (Healthy) {
    return;
  }

  mSessionUsable = FALSE;
  mProbeFailed   = TRUE;
  AsciiSPrint (
               Decision,
               sizeof (Decision),
               "self-test query failed, origin %u, TPM code 0x%x, TPM skipped, session held",
               mProbeOrigin,
               mProbeCode
               );
  ReportDecision (Decision, mProbeResult, TRUE, FALSE);
  RevokeForBoot ("self-test query failed", EFI_DEVICE_ERROR);
}

/**
  Fails only before any callback or OP-TEE resource exists. Afterwards it
  returns success even if publication fails: DXE Core unloads a driver only
  on an entry-point error, and the EBS callbacks and session must remain.
**/
EFI_STATUS
EFIAPI
FtpmDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS   Status;
  EFI_HANDLE   Handle;
  EFI_EVENT    Event;

  // Never open the single-session TA without installed handoff handlers.
  Status = gBS->CreateEventEx (
                               EVT_NOTIFY_SIGNAL,
                               TPL_CALLBACK,
                               OnBeforeExitBootServices,
                               NULL,
                               &gEfiEventBeforeExitBootServicesGuid,
                               &mBeforeExitBootServicesEvent
                               );
  if (EFI_ERROR (Status)) {
    ReportDecision ("EBS callback unavailable, TPM skipped", Status, FALSE, FALSE);
    return Status;
  }

  Status = gBS->CreateEventEx (
                               EVT_NOTIFY_SIGNAL,
                               TPL_CALLBACK,
                               OnExitBootServices,
                               NULL,
                               &gEfiEventExitBootServicesGuid,
                               &mExitBootServicesEvent
                               );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mBeforeExitBootServicesEvent);
    ReportDecision ("EBS callback unavailable, TPM skipped", Status, FALSE, FALSE);
    return Status;
  }

  // Signaled by RevokeForBoot, which must not allocate an event of its own.
  Status = gBS->CreateEventEx (
                               EVT_NOTIFY_SIGNAL,
                               TPL_CALLBACK,
                               EfiEventEmptyFunction,
                               NULL,
                               &gEdkiiTpm2RevokedEventGroupGuid,
                               &mRevokedEvent
                               );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mExitBootServicesEvent);
    gBS->CloseEvent (mBeforeExitBootServicesEvent);
    ReportDecision ("revocation event unavailable, TPM skipped", Status, FALSE, FALSE);
    return Status;
  }

  mClientStatus = OpteeClientApiInitialize (ImageHandle);
  if (!EFI_ERROR (mClientStatus)) {
    // Cannot fail once the client is initialized.
    TEEC_InitializeContext (NULL, &mContext);
    OpenFtpmSession ();
    if (mSessionUsable) {
      ProbeFtpm ();
    }
  } else {
    ReportDecision ("client unavailable, TPM skipped", mClientStatus, FALSE, FALSE);
  }

  PublishStatus ();

  // Diagnostics may be refreshed at ReadyToBoot, never at EBS.
  Status = EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &Event);
  if (EFI_ERROR (Status)) {
    ReportDecision ("ReadyToBoot diagnostics skipped", Status, FALSE, FALSE);
  }

  // Publish unavailable status for consumers whose DXE depex uses
  // FTpmDeviceLib. BDS uses OptionalFtpmDeviceLib and must not wait for this
  // protocol: publication itself can fail after a live TPM was detected.
  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                                                   &Handle,
                                                   &gCixFtpmInitProtocolGuid,
                                                   &mFtpmProtocol,
                                                   &gEdkiiTpm2RevokeProtocolGuid,
                                                   &mRevokeProtocol,
                                                   NULL
                                                   );
  if (EFI_ERROR (Status)) {
    mPublishStatus = Status;
    ReportDecision ("protocol installation failed, TPM unavailable", Status, FALSE, FALSE);
    // Keep the live session, client records and EBS code resident. Do not
    // finalize: an unconfirmed close/cache drain cannot release SHM.
    if (mSessionUsable) {
      RevokeForBoot ("protocol installation failed", Status);
    }
  }

  return EFI_SUCCESS;
}
