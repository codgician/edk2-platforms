/** @file
  Compile production code unchanged; mock only its external services.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "DriverHarness.h"
#include <Library/PrintLib.h>
#include <Library/UefiLib.h>
#include <Library/SerialPortLib.h>

#include "../FTPMDxe.c"

EFI_GUID  gOpteeFtpmTaGuid;
EFI_GUID  gCixFtpmInitProtocolGuid             = CIX_FTPM_INIT_PROTOCOL_GUID;
EFI_GUID  gEdkiiTpm2RevokeProtocolGuid         = EDKII_TPM2_REVOKE_PROTOCOL_GUID;
EFI_GUID  gEdkiiTpm2RevokedEventGroupGuid      = EDKII_TPM2_REVOKED_EVENT_GROUP_GUID;
EFI_GUID  gEfiEventBeforeExitBootServicesGuid;
EFI_GUID  gEfiEventExitBootServicesGuid;
EFI_GUID  gEfiAcpiTableProtocolGuid            = EFI_ACPI_TABLE_PROTOCOL_GUID;
EFI_GUID  gEfiAcpiSdtProtocolGuid              = EFI_ACPI_SDT_PROTOCOL_GUID;

TEST_MOCK                    Mock;
STATIC EFI_EVENT_NOTIFY      mReadyCallback;
STATIC EFI_EVENT_NOTIFY      mEbsCallback;
STATIC EFI_EVENT_NOTIFY      mBeforeEbsCallback;
STATIC BOOLEAN               mBeforeEbsSignaled;

#define REVOKED_EVENT  ((EFI_EVENT)(UINTN)4)

/** From BeforeExitBootServices on, variable and protocol services are off limits. **/
STATIC
BOOLEAN
InEbsPath (
  VOID
  )
{
  return Mock.AtEbs || mBeforeEbsSignaled;
}

VOID
TestRequire (
  BOOLEAN  Condition
  )
{
  if (!Condition) {
    abort ();
  }
}

VOID
TestHeader (
  UINT8   *Buffer,
  UINT16  Tag,
  UINT32  Size
  )
{
  Buffer[0] = (UINT8)(Tag >> 8);
  Buffer[1] = (UINT8)Tag;
  Buffer[2] = (UINT8)(Size >> 24);
  Buffer[3] = (UINT8)(Size >> 16);
  Buffer[4] = (UINT8)(Size >> 8);
  Buffer[5] = (UINT8)Size;
  memset (Buffer + 6, 0, 4);
}

STATIC EFI_STATUS EFIAPI
MockSetVariable (
  CHAR16    *Name,
  EFI_GUID  *Guid,
  UINT32    Attributes,
  UINTN     Size,
  VOID      *Data
  )
{
  TestRequire (!InEbsPath ());
  TestRequire (Attributes == (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS));
  TestRequire (Size != 0 && Size < sizeof (Mock.StatusVariable));
  TestRequire (memcmp (Name, FTPM_STATUS_VARIABLE, sizeof (FTPM_STATUS_VARIABLE)) == 0);
  TestRequire (Guid == &gCixFtpmInitProtocolGuid);
  Mock.VariableWrites++;
  memcpy (Mock.StatusVariable, Data, Size);
  Mock.StatusVariable[Size] = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockCreateEventEx (
  UINT32            Type,
  EFI_TPL           Tpl,
  EFI_EVENT_NOTIFY  Notify,
  CONST VOID        *Context,
  CONST EFI_GUID    *Group,
  EFI_EVENT         *Event
  )
{
  EFI_STATUS  Status;
  BOOLEAN     Before;

  TestRequire (!Mock.AtEbs && Tpl == TPL_CALLBACK && Type == EVT_NOTIFY_SIGNAL);
  Mock.EventCalls++;
  Status = ((Mock.EventFailCall == 0) || (Mock.EventFailCall == Mock.EventCalls)) ? Mock.EventResult : EFI_SUCCESS;
  if (Mock.NoPool) {
    // DXE Core allocates every event from pool.
    Status = EFI_OUT_OF_RESOURCES;
  }

  if (Group == &gEdkiiTpm2RevokedEventGroupGuid) {
    // A member of Tcg2Dxe's revocation group, notifying nothing itself.
    TestRequire (Notify == EfiEventEmptyFunction && Context == NULL);
    if (!EFI_ERROR (Status)) {
      *Event = REVOKED_EVENT;
    }

    return Status;
  }

  Before = (Group == &gEfiEventBeforeExitBootServicesGuid);
  TestRequire (Before || Group == &gEfiEventExitBootServicesGuid);
  if (!EFI_ERROR (Status)) {
    *(Before ? &mBeforeEbsCallback : &mEbsCallback) = Notify;
    *Event = (EFI_EVENT)(UINTN)(Before ? 3 : 1);
  }

  return Status;
}

VOID EFIAPI
EfiEventEmptyFunction (
  EFI_EVENT  Event,
  VOID       *Context
  )
{
}

UINTN
TestPublished (
  VOID
  )
{
  return Mock.ConsoleWrites + Mock.VariableWrites + Mock.TaRevokes + strlen (Mock.Serial);
}

/**
  Tcg2Dxe's listener runs synchronously at TPL_NOTIFY; it must find the
  transport already refusing. Signaling allocates nothing.
**/
STATIC EFI_STATUS EFIAPI
MockSignalEvent (
  EFI_EVENT  Event
  )
{
  TestRequire (Event == REVOKED_EVENT && !InEbsPath () && !TestUsable ());
  Mock.SignalSawPublished = TestPublished ();
  if (!EFI_ERROR (Mock.SignalResult)) {
    Mock.RevokedSignals++;
  }

  return Mock.SignalResult;
}

STATIC EFI_STATUS EFIAPI
MockCloseEvent (
  EFI_EVENT  Event
  )
{
  TestRequire (!Mock.AtEbs && ((UINTN)Event == 3 || (UINTN)Event == 1));
  Mock.ClosedEvents++;
  *(((UINTN)Event == 3) ? &mBeforeEbsCallback : &mEbsCallback) = NULL;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockInstall (
  EFI_HANDLE  *Handle,
  ...
  )
{
  va_list  Args;

  TestRequire (!Mock.AtEbs);
  va_start (Args, Handle);
  TestRequire (va_arg (Args, EFI_GUID *) == &gCixFtpmInitProtocolGuid);
  Mock.Protocol = va_arg (Args, FTPM_INIT_PROTOCOL *);
  TestRequire (va_arg (Args, EFI_GUID *) == &gEdkiiTpm2RevokeProtocolGuid);
  Mock.Revoke = va_arg (Args, EDKII_TPM2_REVOKE_PROTOCOL *);
  TestRequire (va_arg (Args, VOID *) == NULL);
  va_end (Args);
  if (EFI_ERROR (Mock.InstallResult)) {
    Mock.Protocol = NULL;
    Mock.Revoke   = NULL;
  }

  return Mock.InstallResult;
}

EFI_STATUS EFIAPI
EfiCreateEventReadyToBootEx (
  EFI_TPL           Tpl,
  EFI_EVENT_NOTIFY  Notify,
  VOID              *Context,
  EFI_EVENT         *Event
  )
{
  TestRequire (!Mock.AtEbs && Tpl == TPL_CALLBACK);
  if (!EFI_ERROR (Mock.ReadyEventResult)) {
    mReadyCallback = Notify;
    *Event         = (EFI_EVENT)(UINTN)2;
  }

  return Mock.ReadyEventResult;
}

EFI_STATUS
OpteeClientApiInitialize (
  EFI_HANDLE  ImageHandle
  )
{
  TestRequire (!Mock.AtEbs);
  return Mock.ClientResult;
}

//
// AcpiTableDxe stand-in: one unrelated table, then the private copy of the
// installed one, which is what the OS reads.
//
STATIC union {
  UINT64    Align;
  UINT8     Bytes[1024];
} mAcpiCopy;
STATIC BOOLEAN                      mAcpiInstalled;
STATIC EFI_ACPI_DESCRIPTION_HEADER  mOtherTable;

STATIC EFI_STATUS EFIAPI
MockInstallAcpiTable (
  EFI_ACPI_TABLE_PROTOCOL  *This,
  VOID                     *Buffer,
  UINTN                    Size,
  UINTN                    *Key
  )
{
  TestRequire (!InEbsPath () && !mAcpiInstalled && Size <= sizeof (mAcpiCopy.Bytes));
  TestRequire (Size == ((EFI_ACPI_DESCRIPTION_HEADER *)Buffer)->Length);
  if (EFI_ERROR (Mock.AcpiInstallResult)) {
    return Mock.AcpiInstallResult;
  }

  memset (mAcpiCopy.Bytes, 0xEE, sizeof (mAcpiCopy.Bytes));
  memcpy (mAcpiCopy.Bytes, Buffer, Size);
  mAcpiInstalled = TRUE;
  *Key           = 0x55;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockUninstallAcpiTable (
  EFI_ACPI_TABLE_PROTOCOL  *This,
  UINTN                    Key
  )
{
  TestRequire (!InEbsPath () && mAcpiInstalled && Key == 0x55);
  mAcpiInstalled = FALSE;
  Mock.AcpiUninstalls++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockGetAcpiTable (
  UINTN                   Index,
  EFI_ACPI_SDT_HEADER     **Table,
  EFI_ACPI_TABLE_VERSION  *Version,
  UINTN                   *Key
  )
{
  TestRequire (!InEbsPath ());
  *Version = EFI_ACPI_TABLE_VERSION_2_0;
  if (Index == 0) {
    *Table = (EFI_ACPI_SDT_HEADER *)&mOtherTable;
    *Key   = 1;
    return EFI_SUCCESS;
  }

  if ((Index == 1) && mAcpiInstalled && !Mock.AcpiCopyHidden) {
    *Table = (EFI_ACPI_SDT_HEADER *)mAcpiCopy.Bytes;
    *Key   = 0x55;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC EFI_ACPI_TABLE_PROTOCOL  mAcpiTable = { MockInstallAcpiTable, MockUninstallAcpiTable };
STATIC EFI_ACPI_SDT_PROTOCOL    mAcpiSdt   = { EFI_ACPI_TABLE_VERSION_2_0, MockGetAcpiTable };

STATIC EFI_STATUS EFIAPI
MockLocateProtocol (
  EFI_GUID  *Guid,
  VOID      *Registration,
  VOID      **Interface
  )
{
  TestRequire (!InEbsPath ());
  if (EFI_ERROR (Mock.AcpiLocateResult)) {
    return Mock.AcpiLocateResult;
  }

  TestRequire (Guid == &gEfiAcpiTableProtocolGuid || Guid == &gEfiAcpiSdtProtocolGuid);
  *Interface = (Guid == &gEfiAcpiTableProtocolGuid) ? (VOID *)&mAcpiTable : (VOID *)&mAcpiSdt;
  return EFI_SUCCESS;
}

CONST CHAR8 *
TestAcpiStatusText (
  VOID
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *Header = (EFI_ACPI_DESCRIPTION_HEADER *)mAcpiCopy.Bytes;
  CHAR8                        *Text;
  UINTN                        Size;
  UINTN                        Length;

  if (!mAcpiInstalled) {
    return NULL;
  }

  // What the OS validates: signature, length, checksum, NUL padding.
  TestRequire (Header->Signature == SIGNATURE_32 ('O', 'E', 'M', 'F'));
  TestRequire (Header->Length > sizeof (*Header) && Header->Length <= sizeof (mAcpiCopy.Bytes));
  TestRequire (CalculateSum8 (mAcpiCopy.Bytes, Header->Length) == 0);
  Text   = (CHAR8 *)(Header + 1);
  Size   = Header->Length - sizeof (*Header);
  Length = strnlen (Text, Size);
  TestRequire (Length < Size && IsZeroBuffer (Text + Length, Size - Length));
  return Text;
}

UINT8
TestAcpiStatusRevision (
  VOID
  )
{
  TestRequire (TestAcpiStatusText () != NULL);
  return ((EFI_ACPI_DESCRIPTION_HEADER *)mAcpiCopy.Bytes)->Revision;
}

VOID
OpteeClientGetDiagnostics (
  OPTEE_CLIENT_DIAGNOSTICS  *Diagnostics
  )
{
  *Diagnostics = Mock.ClientDiagnostics;
}

TEEC_Result
TEEC_InitializeContext (
  const char    *Name,
  TEEC_Context  *Context
  )
{
  TestRequire (!Mock.AtEbs);
  Context->fd = 1;
  return TEEC_SUCCESS;
}

TEEC_Result
TEEC_OpenSession (
  TEEC_Context     *Context,
  TEEC_Session     *Session,
  const TEEC_UUID  *Destination,
  uint32_t         Method,
  const void       *Data,
  TEEC_Operation   *Operation,
  uint32_t         *Origin
  )
{
  TEEC_Result  Result;

  TestRequire (!Mock.AtEbs);
  // Every attempt, retries included, precedes publication and any command.
  TestRequire (Mock.Protocol == NULL && Mock.Invocations == 0 && mCommands == 0);
  TestRequire (Destination == (CONST TEEC_UUID *)&gOpteeFtpmTaGuid && Operation == NULL);
  TestRequire (Session->session_id == 0);
  if (Mock.OpenScriptLength != 0) {
    TestRequire (Mock.OpenCalls < Mock.OpenScriptLength);
    Result  = Mock.OpenScript[Mock.OpenCalls];
    *Origin = Mock.OpenOrigins[Mock.OpenCalls];
  } else {
    Result  = Mock.OpenResult;
    *Origin = TEEC_ORIGIN_TRUSTED_APP;
  }

  Mock.OpenCalls++;
  if (Result == TEEC_SUCCESS) {
    Session->session_id = 7;
    Session->ctx        = Context;
  }

  return Result;
}

STATIC EFI_STATUS EFIAPI
MockStall (
  UINTN  Microseconds
  )
{
  TestRequire (!InEbsPath ());
  Mock.StallCalls++;
  Mock.StalledMicroseconds += Microseconds;
  return EFI_SUCCESS;
}

TEEC_Result
OpteeClientCloseSession (
  TEEC_Session  *Session
  )
{
  Mock.CheckedCloses++;
  TestRequire (Session->session_id == 7);
  Mock.CloseSawRevokedReadiness = !mFtpmProtocol.GetFTPMStatus (&mFtpmProtocol);
  if (Mock.CloseResult == TEEC_SUCCESS) {
    memset (Session, 0, sizeof (*Session));
  }

  return Mock.CloseResult;
}

/** Answer TPM2_GetTestResult: outData, then testResult. **/
STATIC
TEEC_Result
ProbeReply (
  TEEC_Operation  *Operation,
  uint32_t        *Origin
  )
{
  UINT8   *Reply = Operation->params[1].tmpref.buffer;
  UINT32  Size;

  // Before publication, at full capacity, through the fixed response buffer.
  TestRequire (!Mock.AtEbs && Mock.Protocol == NULL && mCommands == 0);
  TestRequire (Operation->params[0].tmpref.size == 10 && Operation->params[1].tmpref.size == TEST_TPM_MAX);
  TestRequire (Reply == mResponseBuffer && IsZeroBuffer (Reply, TEST_TPM_MAX));
  TestRequire (Mock.ProbeDataSize <= sizeof (Mock.ProbeData));
  Mock.Probes++;
  Size = (Mock.ProbeResponseCode == TPM_RC_SUCCESS) ? 16 + Mock.ProbeDataSize : 10;
  TestHeader (Reply, TPM_ST_NO_SESSIONS, Size);
  WriteUnaligned32 ((UINT32 *)(Reply + 6), SwapBytes32 (Mock.ProbeResponseCode));
  if (Mock.ProbeResponseCode == TPM_RC_SUCCESS) {
    WriteUnaligned16 ((UINT16 *)(Reply + 10), SwapBytes16 ((UINT16)(Mock.ProbeDataSize + Mock.ProbeDataSizeSkew)));
    memcpy (Reply + 12, Mock.ProbeData, Mock.ProbeDataSize);
    WriteUnaligned32 ((UINT32 *)(Reply + 12 + Mock.ProbeDataSize), SwapBytes32 (Mock.ProbeTestResult));
  }

  if (!Mock.SizeAtCapacity) {
    Operation->params[1].tmpref.size = Size;
  }

  *Origin = TEEC_ORIGIN_TRUSTED_APP;
  return Mock.ProbeInvokeResult;
}

TEEC_Result
TEEC_InvokeCommand (
  TEEC_Session    *Session,
  uint32_t        Command,
  TEEC_Operation  *Operation,
  uint32_t        *Origin
  )
{
  if (Command == FTPM_TA_REVOKE) {
    // Never nested in a command; no parameters, no shared memory.
    TestRequire (Session->session_id == 7 && !mCommandBusy);
    TestRequire (Operation->paramTypes == TEEC_PARAM_TYPES (TEEC_NONE, TEEC_NONE, TEEC_NONE, TEEC_NONE));
    if (Mock.ClientDiagnostics.Broken) {
      // The real client refuses at its entry check: no SMC, no TA.
      *Origin = TEEC_ORIGIN_API;
      return TEEC_ERROR_BAD_PARAMETERS;
    }

    Mock.TaRevokes++;
    *Origin = Mock.TaRevokeOrigin;
    return Mock.TaRevokeResult;
  }

  TestRequire (Session->session_id == 7 && Command == 0);
  TestRequire (
    Operation->paramTypes ==
    TEEC_PARAM_TYPES (TEEC_MEMREF_TEMP_INPUT, TEEC_MEMREF_TEMP_INOUT, TEEC_NONE, TEEC_NONE)
    );
  if (SwapBytes32 (ReadUnaligned32 ((UINT32 *)((UINT8 *)Operation->params[0].tmpref.buffer + 6))) == TPM_CC_GetTestResult) {
    return ProbeReply (Operation, Origin);
  }

  // Each command starts from a zeroed buffer of the driver's, never the caller's.
  Mock.Invocations++;
  Mock.SavedResponse = Operation->params[1].tmpref.buffer;
  TestRequire (Mock.SavedResponse != Mock.CallerOutput);
  TestRequire (IsZeroBuffer (Mock.SavedResponse, Operation->params[1].tmpref.size));
  if (Mock.RevokeDuringCommand) {
    // A higher-TPL notification revokes while this command runs.
    TestRequire (mRevokeProtocol.RevokeForBoot ("nested revocation", EFI_DEVICE_ERROR) == EFI_SUCCESS);
  }

  memcpy (Mock.SavedResponse, Mock.Response, MIN (Mock.ResponseBytes, Operation->params[1].tmpref.size));
  if (!Mock.SizeAtCapacity) {
    Operation->params[1].tmpref.size = Mock.ReturnedSize;
  }

  *Origin = TEEC_ORIGIN_TRUSTED_APP;
  return Mock.InvokeResult;
}

VOID EFIAPI
CpuDeadLoop (
  VOID
  )
{
  abort ();
}

BOOLEAN
TestUsable (
  VOID
  )
{
  return FtpmGetStatus (&mFtpmProtocol);
}

/** ConOut repeats what the driver just wrote to serial. **/
STATIC EFI_STATUS EFIAPI
MockOutputString (
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  CHAR16                           *Text
  )
{
  UINTN  Index;
  UINTN  Length = StrLen (Text);
  UINTN  Start  = strlen (Mock.Serial);

  TestRequire (!Mock.AtEbs && Start >= Length);
  for (Index = 0; Index < Length; Index++) {
    TestRequire (Text[Index] == (UINT8)Mock.Serial[Start - Length + Index]);
  }

  Mock.ConsoleWrites++;
  return EFI_SUCCESS;
}

UINTN EFIAPI
SerialPortWrite (
  UINT8  *Buffer,
  UINTN  Size
  )
{
  UINTN  Used = strlen (Mock.Serial);

  TestRequire (Used + Size < sizeof (Mock.Serial));
  memcpy (Mock.Serial + Used, Buffer, Size);
  Mock.Serial[Used + Size] = 0;
  return Size;
}

VOID
OpteeClientApiExitBootServices (
  VOID
  )
{
  // DXE Core signals BeforeExitBootServices before it accepts the map key.
  TestRequire (!Mock.AtEbs);
  Mock.SerialOnly = TRUE;
}

/** UefiLib's helper creates a temporary group event from pool first. **/
EFI_STATUS EFIAPI
EfiEventGroupSignal (
  CONST EFI_GUID  *Group
  )
{
  TestRequire (Group == &gEdkiiTpm2RevokedEventGroupGuid);
  return Mock.NoPool ? EFI_OUT_OF_RESOURCES : MockSignalEvent (REVOKED_EVENT);
}

/** Tpm2CommandLib consumers reach the driver as FTpmDeviceLib does. **/
EFI_STATUS EFIAPI
Tpm2SubmitCommand (
  UINT32  InputSize,
  UINT8   *Input,
  UINT32  *OutputSize,
  UINT8   *Output
  )
{
  return mFtpmProtocol.SubmitCommand (&mFtpmProtocol, InputSize, Input, OutputSize, Output);
}

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mConOut          = { .OutputString = MockOutputString };
STATIC EFI_SYSTEM_TABLE                 mSystemTable     = { .ConOut = &mConOut };
STATIC EFI_RUNTIME_SERVICES             mRuntimeServices = { .SetVariable = MockSetVariable };
STATIC EFI_BOOT_SERVICES                mBootServices    = {
  .CreateEventEx                     = MockCreateEventEx,
  .CloseEvent                        = MockCloseEvent,
  .SignalEvent                       = MockSignalEvent,
  .InstallMultipleProtocolInterfaces = MockInstall,
  .LocateProtocol                    = MockLocateProtocol,
  .Stall                             = MockStall
};
EFI_SYSTEM_TABLE                        *gST = &mSystemTable;
EFI_BOOT_SERVICES                       *gBS = &mBootServices;
EFI_RUNTIME_SERVICES                    *gRT = &mRuntimeServices;

VOID
TestReset (
  VOID
  )
{
  ZeroMem (&Mock, sizeof (Mock));
  TestHeader (Mock.Response, TPM_ST_NO_SESSIONS, 10);
  Mock.ResponseBytes  = 10;
  Mock.ReturnedSize   = 10;
  Mock.TaRevokeOrigin = TEEC_ORIGIN_TRUSTED_APP;
  mReadyCallback      = mEbsCallback = mBeforeEbsCallback = NULL;
  mBeforeEbsSignaled  = mAcpiInstalled = FALSE;

  // Driver globals, as their initializers in FTPMDxe.c leave them.
  ZeroMem (&mContext, sizeof (mContext));
  ZeroMem (&mSession, sizeof (mSession));
  ZeroMem (mResponseBuffer, sizeof (mResponseBuffer));
  mSessionOpen = mSessionUsable = mCommandBusy = mStartFailureWarned = FALSE;
  mProbed      = mProbeFailed = mRevoked = mTaRevokeSent = mBootServicesExiting = FALSE;
  mClientStatus  = EFI_NOT_STARTED;
  mPublishStatus = EFI_SUCCESS;
  mOpenResult    = mLastFailure = mCloseResult = mProbeResult = mTaRevokeResult = 0;
  mOpenOrigin    = mLastFailureOrigin = mProbeOrigin = mProbeCode = mTaRevokeOrigin = 0;
  mCommands      = mFailures = mCloses = mOpenAttempts = 0;
  mProbeDataSize = 0;
  ZeroMem (mOpenResults, sizeof (mOpenResults));
  ZeroMem (mOpenOrigins, sizeof (mOpenOrigins));
  ZeroMem (mProbeData, sizeof (mProbeData));
  ZeroMem (mRevokeReason, sizeof (mRevokeReason));
  mAcpiStatus          = NULL;
  mAcpiStatusAttempted = mAcpiStatusBusy = mAcpiStatusDirty = FALSE;
  mStage               = "rtb";
}

EFI_STATUS
TestStart (
  VOID
  )
{
  return FtpmDxeEntryPoint ((EFI_HANDLE)(UINTN)10, &mSystemTable);
}

VOID
TestBeforeExitBootServices (
  VOID
  )
{
  TestRequire (!Mock.AtEbs && mBeforeEbsCallback != NULL);
  if (!mBeforeEbsSignaled) {
    mBeforeEbsSignaled = TRUE;
    mBeforeEbsCallback ((EFI_EVENT)(UINTN)3, NULL);
  }
}

VOID
TestExitBootServices (
  VOID
  )
{
  if (!Mock.AtEbs) {
    TestBeforeExitBootServices ();
  }

  Mock.AtEbs = TRUE;
  TestRequire (mEbsCallback != NULL);
  mEbsCallback ((EFI_EVENT)(UINTN)1, NULL);
}

VOID
TestReadyToBoot (
  VOID
  )
{
  TestRequire (mReadyCallback != NULL);
  mReadyCallback (NULL, NULL);
}

BOOLEAN
TestSessionStillOpen (
  VOID
  )
{
  return mSessionOpen;
}
