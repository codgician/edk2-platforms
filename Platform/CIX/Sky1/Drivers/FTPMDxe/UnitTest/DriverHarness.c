/** @file
  Compile production code unchanged; mock only its external services.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include "DriverHarness.h"
#include <setjmp.h>
#include <Library/Tpm2CommandLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiLib.h>
#include <Library/SerialPortLib.h>

#include "../FTPMDxe.c"

EFI_GUID                     gOpteeFtpmTaGuid;
EFI_GUID                     gCixFtpmInitProtocolGuid = CIX_FTPM_INIT_PROTOCOL_GUID;
EFI_GUID                     gEfiEventBeforeExitBootServicesGuid;
EFI_GUID                     gEfiEventExitBootServicesGuid;
EFI_GUID                     gEfiAcpiTableProtocolGuid = EFI_ACPI_TABLE_PROTOCOL_GUID;
EFI_GUID                     gEfiAcpiSdtProtocolGuid   = EFI_ACPI_SDT_PROTOCOL_GUID;
OPTEE_CLIENT_DIAGNOSTICS     TestClientDiagnostics;
EFI_STATUS                   TestAcpiLocateResult;
EFI_STATUS                   TestAcpiInstallResult;
BOOLEAN                      TestAcpiCopyHidden;
UINTN                        TestAcpiUninstalls;
CHAR8                        TestStatusVariable[512];
BOOLEAN                      TestSizeAtCapacity;
TEEC_Result                  TestProbeInvokeResult;
UINT32                       TestProbeResponseCode;
UINT32                       TestProbeTestResult;
UINT8                        TestProbeData[16];
UINT16                       TestProbeDataSize;
UINT16                       TestProbeDataSizeSkew;
UINTN                        TestProbes;
TEEC_Result                  TestTaRevokeResult;
UINT32                       TestTaRevokeOrigin;
UINTN                        TestTaRevokes;
BOOLEAN                      TestRevokeDuringCommand;
STATIC EFI_SYSTEM_TABLE      mSystemTable;
EFI_SYSTEM_TABLE             *gST = &mSystemTable;
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL mConOut;
STATIC EFI_EVENT_NOTIFY      mReadyCallback;
CHAR8                        TestSerial[4096];
UINTN                        TestConsoleWrites;
EFI_STATUS                   TestClientResult;
EFI_STATUS                   TestReadyEventResult;
UINTN                        TestClosedEvents;
UINTN                        TestCapExtends;
EFI_STATUS                   TestCapResult;
TEEC_Result                  TestCapDiscoveryResult;
BOOLEAN                      TestCapMalformedFrame;
UINTN                        TestCapFailPcr;
STATIC EFI_BOOT_SERVICES     mBootServices;
STATIC EFI_RUNTIME_SERVICES  mRuntimeServices;
EFI_BOOT_SERVICES            *gBS = &mBootServices;
EFI_RUNTIME_SERVICES         *gRT = &mRuntimeServices;

FTPM_INIT_PROTOCOL       *TestProtocol;
UINT8                    TestResponse[TEST_TPM_MAX];
UINTN                    TestResponseBytes;
UINTN                    TestReturnedSize;
TEEC_Result              TestInvokeResult;
TEEC_Result              TestCloseResult;
TEEC_Result              TestOpenResult;
BOOLEAN                  TestCloseSawReadinessRevoked;
UINT32                   TestLastDiagnosticCommands;
UINT32                   TestLastDiagnosticFailures;
EFI_STATUS               TestEventResult;
UINTN                    TestEventFailCall;
UINTN                    TestEventCalls;
TEEC_Result              TestOpenScript[TEST_OPEN_SCRIPT_MAX];
UINT32                   TestOpenScriptOrigin[TEST_OPEN_SCRIPT_MAX];
UINTN                    TestOpenScriptLength;
UINTN                    TestOpenCalls;
UINTN                    TestStallCalls;
UINTN                    TestStalledMicroseconds;
BOOLEAN                  TestSerialOnly;
UINTN                    TestInvocations;
EFI_STATUS               TestInstallResult;
UINTN                    TestCheckedCloses;
UINTN                    TestVariableWrites;
BOOLEAN                  TestAtEbs;
BOOLEAN                  TestHalted;
BOOLEAN                  TestCheckZeroResponse;
UINT8                    *TestCallerOutput;
UINT8                    *TestSavedCommand;
UINT8                    *TestSavedResponse;
UINTN                    TestSavedCommandSize;
UINTN                    TestSavedResponseSize;
STATIC EFI_EVENT_NOTIFY  mEbsCallback;
STATIC EFI_EVENT_NOTIFY  mBeforeEbsCallback;
STATIC BOOLEAN           mBeforeEbsSignaled;

/** From BeforeExitBootServices on, variable and protocol services are off limits. **/
STATIC
BOOLEAN
InEbsPath (
  VOID
  )
{
  return TestAtEbs || mBeforeEbsSignaled;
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
  TestRequire (Size != 0 && Size < sizeof (TestStatusVariable));
  TestRequire (memcmp (Name, FTPM_STATUS_VARIABLE, sizeof (FTPM_STATUS_VARIABLE)) == 0);
  TestRequire (Guid == &gCixFtpmInitProtocolGuid);
  TestLastDiagnosticCommands = mCommands;
  TestLastDiagnosticFailures = mFailures;
  TestVariableWrites++;
  memcpy (TestStatusVariable, Data, Size);
  TestStatusVariable[Size] = 0;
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

  TestRequire (!TestAtEbs && Tpl == TPL_CALLBACK && Type == EVT_NOTIFY_SIGNAL);
  TestRequire (Group == &gEfiEventBeforeExitBootServicesGuid || Group == &gEfiEventExitBootServicesGuid);
  TestEventCalls++;
  Status = ((TestEventFailCall == 0) || (TestEventFailCall == TestEventCalls)) ? TestEventResult : EFI_SUCCESS;
  if (Group == &gEfiEventBeforeExitBootServicesGuid) {
    if (!EFI_ERROR (Status)) {
      mBeforeEbsCallback = Notify;
      *Event             = (EFI_EVENT)(UINTN)3;
    }

    return Status;
  }

  if (!EFI_ERROR (Status)) {
    mEbsCallback = Notify;
    *Event       = (EFI_EVENT)(UINTN)1;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI
MockCloseEvent (
  EFI_EVENT  Event
  )
{
  TestRequire (!TestAtEbs && (UINTN)Event == 3);
  TestClosedEvents++;
  mBeforeEbsCallback = NULL;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockInstall (
  EFI_HANDLE  *Handle,
  ...
  )
{
  va_list  Args;

  TestRequire (!TestAtEbs);
  va_start (Args, Handle);
  TestRequire (va_arg (Args, EFI_GUID *) == &gCixFtpmInitProtocolGuid);
  TestProtocol = va_arg (Args, FTPM_INIT_PROTOCOL *);
  TestRequire (va_arg (Args, VOID *) == NULL);
  va_end (Args);
  if (EFI_ERROR (TestInstallResult)) {
    TestProtocol = NULL;
  }

  return TestInstallResult;
}

EFI_STATUS EFIAPI
EfiCreateEventReadyToBootEx (
  EFI_TPL           Tpl,
  EFI_EVENT_NOTIFY  Notify,
  VOID              *Context,
  EFI_EVENT         *Event
  )
{
  TestRequire (!TestAtEbs && Tpl == TPL_CALLBACK);
  if (!EFI_ERROR (TestReadyEventResult)) {
    mReadyCallback = Notify;
    *Event = (EFI_EVENT)(UINTN)2;
  }
  return TestReadyEventResult;
}

EFI_STATUS
OpteeClientApiInitialize (
  EFI_HANDLE  ImageHandle
  )
{
  TestRequire (!TestAtEbs);
  return TestClientResult;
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
  if (EFI_ERROR (TestAcpiInstallResult)) {
    return TestAcpiInstallResult;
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
  TestAcpiUninstalls++;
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

  if ((Index == 1) && mAcpiInstalled && !TestAcpiCopyHidden) {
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
  if (EFI_ERROR (TestAcpiLocateResult)) {
    return TestAcpiLocateResult;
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

VOID
OpteeClientGetDiagnostics (
  OPTEE_CLIENT_DIAGNOSTICS  *Diagnostics
  )
{
  *Diagnostics = TestClientDiagnostics;
}

TEEC_Result
TEEC_InitializeContext (
  const char    *Name,
  TEEC_Context  *Context
  )
{
  TestRequire (!TestAtEbs);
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

  TestRequire (!TestAtEbs);
  // Every attempt, retries included, precedes publication and any command.
  TestRequire (TestProtocol == NULL && TestInvocations == 0 && mCommands == 0);
  TestRequire (Destination == (CONST TEEC_UUID *)&gOpteeFtpmTaGuid && Operation == NULL);
  TestRequire (Session->session_id == 0);
  if (TestOpenScriptLength != 0) {
    TestRequire (TestOpenCalls < TestOpenScriptLength);
    Result  = TestOpenScript[TestOpenCalls];
    *Origin = TestOpenScriptOrigin[TestOpenCalls];
  } else {
    Result  = TestOpenResult;
    *Origin = TEEC_ORIGIN_TRUSTED_APP;
  }

  TestOpenCalls++;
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
  TestStallCalls++;
  TestStalledMicroseconds += Microseconds;
  return EFI_SUCCESS;
}

TEEC_Result
OpteeClientCloseSession (
  TEEC_Session  *Session
  )
{
  TestCheckedCloses++;
  TestRequire (Session->session_id == 7);
  TestCloseSawReadinessRevoked = !mFtpmProtocol.GetFTPMStatus (&mFtpmProtocol);
  if (TestCloseResult == TEEC_SUCCESS) {
    memset (Session, 0, sizeof (*Session));
  }

  return TestCloseResult;
}

/**
  Answer TPM2_GetTestResult: outData, then testResult. An upstream optee_ftpm
  TA (TestSizeAtCapacity) writes the reply but leaves the memref size alone.
**/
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
  TestRequire (!TestAtEbs && TestProtocol == NULL && mCommands == 0);
  TestRequire (Operation->params[0].tmpref.size == 10 && Operation->params[1].tmpref.size == TEST_TPM_MAX);
  TestRequire (Reply == mResponseBuffer && IsZeroBuffer (Reply, TEST_TPM_MAX));
  TestRequire (TestProbeDataSize <= sizeof (TestProbeData));
  TestProbes++;
  Size = (TestProbeResponseCode == TPM_RC_SUCCESS) ? 16 + TestProbeDataSize : 10;
  TestHeader (Reply, TPM_ST_NO_SESSIONS, Size);
  WriteUnaligned32 ((UINT32 *)(Reply + 6), SwapBytes32 (TestProbeResponseCode));
  if (TestProbeResponseCode == TPM_RC_SUCCESS) {
    WriteUnaligned16 ((UINT16 *)(Reply + 10), SwapBytes16 ((UINT16)(TestProbeDataSize + TestProbeDataSizeSkew)));
    memcpy (Reply + 12, TestProbeData, TestProbeDataSize);
    WriteUnaligned32 ((UINT32 *)(Reply + 12 + TestProbeDataSize), SwapBytes32 (TestProbeTestResult));
  }

  if (!TestSizeAtCapacity) {
    Operation->params[1].tmpref.size = Size;
  }

  *Origin = TEEC_ORIGIN_TRUSTED_APP;
  return TestProbeInvokeResult;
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
    TestTaRevokes++;
    *Origin = TestTaRevokeOrigin;
    return TestTaRevokeResult;
  }

  TestRequire (Session->session_id == 7 && Command == 0);
  TestRequire (
               Operation->paramTypes == TEEC_PARAM_TYPES (
                                                          TEEC_MEMREF_TEMP_INPUT,
                                                          TEEC_MEMREF_TEMP_INOUT,
                                                          TEEC_NONE,
                                                          TEEC_NONE
                                                          )
               );
  if (SwapBytes32 (ReadUnaligned32 ((UINT32 *)((UINT8 *)Operation->params[0].tmpref.buffer + 6))) == TPM_CC_GetTestResult) {
    return ProbeReply (Operation, Origin);
  }

  TestInvocations++;
  TestSavedCommand      = Operation->params[0].tmpref.buffer;
  TestSavedResponse     = Operation->params[1].tmpref.buffer;
  TestSavedCommandSize  = Operation->params[0].tmpref.size;
  TestSavedResponseSize = Operation->params[1].tmpref.size;
  if (TestCheckZeroResponse) {
    TestRequire (TestSavedResponse != TestCallerOutput);
    TestRequire (IsZeroBuffer (TestSavedResponse, TestSavedResponseSize));
  }

  // Script only the TA boundary: command serialization, the private bridge,
  // checked TA framing and both command parsers are production code.
  if (EFI_ERROR (TestInstallResult)) {
    STATIC CONST UINT8 PcrResponse[] = {
      0x80, 0x01, 0, 0, 0, 25, 0, 0, 0, 0,
      0, 0, 0, 0, 5, 0, 0, 0, 1, 0, 0x0b, 3, 0xff, 0xff, 0xff
    };
    STATIC CONST UINT8 ExtendResponse[] = {
      0x80, 0x02, 0, 0, 0, 19, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    STATIC CONST UINT8 ExpectedDigest[32] = {
      0x67, 0xab, 0xdd, 0x72, 0x10, 0x24, 0xf0, 0xff,
      0x4e, 0x0b, 0x3f, 0x4c, 0x2f, 0xc1, 0x3b, 0xc5,
      0xba, 0xd4, 0x2d, 0x0b, 0x78, 0x51, 0xd4, 0x56,
      0xd8, 0x8d, 0x20, 0x3d, 0x15, 0xaa, 0xa4, 0x50
    };
    UINT32 Code = SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 6)));
    TestRequire (!TestAtEbs && TestProtocol == NULL);
    TestRequire (FtpmGetStatus (&mFtpmProtocol));
    TestRequire (TestSavedResponse == mResponseBuffer);
    TestRequire (IsZeroBuffer (TestSavedResponse, TestSavedResponseSize));
    if (Code == TPM_CC_GetCapability) {
      TestRequire (TestSavedCommandSize == 22);
      TestRequire (SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 10))) == TPM_CAP_PCRS);
      memcpy (TestSavedResponse, PcrResponse, sizeof (PcrResponse));
      Operation->params[1].tmpref.size = sizeof (PcrResponse);
      if (TestCapMalformedFrame) {
        TestSavedResponse[5]--;
      }
      *Origin = TEEC_ORIGIN_TRUSTED_APP;
      return TestCapDiscoveryResult;
    }
    TestRequire (Code == TPM_CC_PCR_Extend && TestSavedCommandSize == 65);
    TestRequire (SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 10))) == TestCapExtends);
    TestRequire (SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 14))) == 9);
    TestRequire (SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 18))) == TPM_RS_PW);
    TestRequire (IsZeroBuffer (TestSavedCommand + 22, 5));
    TestRequire (SwapBytes32 (ReadUnaligned32 ((UINT32 *)(TestSavedCommand + 27))) == 1);
    TestRequire (SwapBytes16 (ReadUnaligned16 ((UINT16 *)(TestSavedCommand + 31))) == TPM_ALG_SHA256);
    TestRequire (memcmp (TestSavedCommand + 33, ExpectedDigest, sizeof (ExpectedDigest)) == 0);
    memcpy (TestSavedResponse, ExtendResponse, sizeof (ExtendResponse));
    Operation->params[1].tmpref.size = sizeof (ExtendResponse);
    if ((TestCapExtends == TestCapFailPcr) && EFI_ERROR (TestCapResult)) {
      TestSavedResponse[9] = 1;
    }
    TestCapExtends++;
    *Origin = TEEC_ORIGIN_TRUSTED_APP;
    return TEEC_SUCCESS;
  }

  if (TestRevokeDuringCommand) {
    // A higher-TPL notification revokes while this command runs.
    TestRequire (mFtpmProtocol.Revoke (&mFtpmProtocol, "nested revocation", EFI_DEVICE_ERROR) == EFI_SUCCESS);
  }

  memcpy (
          TestSavedResponse,
          TestResponse,
          TestResponseBytes < TestSavedResponseSize ?
          TestResponseBytes : TestSavedResponseSize
          );
  if (!TestSizeAtCapacity) {
    Operation->params[1].tmpref.size = TestReturnedSize;
  }

  *Origin = TEEC_ORIGIN_TRUSTED_APP;
  return TestInvokeResult;
}


VOID EFIAPI
CpuDeadLoop (
  VOID
  )
{
  TestHalted = TRUE;
  abort ();
}

BOOLEAN
TestPrivateReady (VOID)
{
  return FtpmGetStatus (&mFtpmProtocol);
}


STATIC EFI_STATUS EFIAPI
MockOutputString (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *Text)
{
  UINTN Index;
  UINTN Start = strlen (TestSerial);
  UINTN Length = 0;
  TestRequire (!TestAtEbs);
  while (Text[Length] != 0) {
    Length++;
  }
  TestRequire (Start >= Length);
  for (Index = 0; Index < Length; Index++) {
    TestRequire (Text[Index] == (UINT8)TestSerial[Start - Length + Index]);
  }
  TestConsoleWrites++;
  return EFI_SUCCESS;
}

UINTN EFIAPI
SerialPortWrite (UINT8 *Buffer, UINTN Size)
{
  UINTN Used = strlen (TestSerial);
  TestRequire (Used + Size < sizeof (TestSerial));
  memcpy (TestSerial + Used, Buffer, Size);
  TestSerial[Used + Size] = 0;
  return Size;
}

VOID
OpteeClientApiExitBootServices (VOID)
{
  // DXE Core signals BeforeExitBootServices before it accepts the map key.
  TestRequire (!TestAtEbs);
  TestSerialOnly = TRUE;
}

VOID
TestReset (
  VOID
  )
{
  memset (&mContext, 0, sizeof (mContext));
  memset (&mSession, 0, sizeof (mSession));
  mSessionOpen    = FALSE;
  mSessionUsable  = FALSE;
  mCommandBusy    = FALSE;
  memset (mResponseBuffer, 0, sizeof (mResponseBuffer));
  mClientStatus                = EFI_NOT_STARTED;
  mOpenResult                  = 0;
  mOpenOrigin                  = 0;
  mCommands                    = 0;
  mFailures                    = 0;
  mLastFailure                 = 0;
  mLastFailureOrigin           = 0;
  TestProtocol                 = NULL;
  mEbsCallback                 = NULL;
  mBeforeEbsCallback           = NULL;
  mBeforeEbsSignaled           = FALSE;
  TestAtEbs                    = FALSE;
  TestHalted                   = FALSE;
  TestInvokeResult             = TEEC_SUCCESS;
  TestCloseResult              = TEEC_SUCCESS;
  TestOpenResult               = TEEC_SUCCESS;
  TestEventResult              = EFI_SUCCESS;
  TestEventFailCall            = 0;
  TestEventCalls               = 0;
  TestSerialOnly               = FALSE;
  TestInstallResult            = EFI_SUCCESS;
  TestCloseSawReadinessRevoked = FALSE;
  TestLastDiagnosticCommands   = 0;
  TestLastDiagnosticFailures   = 0;
  TestInvocations              = 0;
  TestCheckedCloses            = 0;
  TestVariableWrites           = 0;
  TestCheckZeroResponse        = FALSE;
  TestSavedCommand             = NULL;
  TestSavedResponse            = NULL;
  TestCallerOutput             = NULL;
  memset (TestResponse, 0, sizeof (TestResponse));
  TestHeader (TestResponse, TPM_ST_NO_SESSIONS, 10);
  TestResponseBytes                               = 10;
  TestReturnedSize                                = 10;
  mBootServices.CreateEventEx                     = MockCreateEventEx;
  mBootServices.CloseEvent                        = MockCloseEvent;
  mBootServices.InstallMultipleProtocolInterfaces = MockInstall;
  mRuntimeServices.SetVariable                    = MockSetVariable;
  mBootServices.LocateProtocol                    = MockLocateProtocol;
  mBootServices.Stall                             = MockStall;
  mOpenAttempts                = 0;
  memset (mOpenResults, 0, sizeof (mOpenResults));
  memset (mOpenOrigins, 0, sizeof (mOpenOrigins));
  mPublishStatus               = EFI_SUCCESS;
  mStartFailureWarned          = FALSE;
  mProbed                      = FALSE;
  mProbeFailed                 = FALSE;
  mProbeResult                 = 0;
  mProbeOrigin                 = 0;
  mProbeCode                   = 0;
  mProbeDataSize               = 0;
  memset (mProbeData, 0, sizeof (mProbeData));
  TestSizeAtCapacity           = FALSE;
  TestProbeInvokeResult        = TEEC_SUCCESS;
  TestProbeResponseCode        = TPM_RC_SUCCESS;
  TestProbeTestResult          = TPM_RC_SUCCESS;
  TestProbeDataSize            = 0;
  TestProbeDataSizeSkew        = 0;
  TestProbes                   = 0;
  memset (TestProbeData, 0, sizeof (TestProbeData));
  mRevoked                     = FALSE;
  memset (mRevokeReason, 0, sizeof (mRevokeReason));
  mTaRevokeSent                = FALSE;
  mTaRevokeResult              = 0;
  mTaRevokeOrigin              = 0;
  mBootServicesExiting         = FALSE;
  TestTaRevokeResult           = TEEC_SUCCESS;
  TestTaRevokeOrigin           = TEEC_ORIGIN_TRUSTED_APP;
  TestTaRevokes                = 0;
  TestRevokeDuringCommand      = FALSE;
  TestOpenScriptLength         = 0;
  TestOpenCalls                = 0;
  TestStallCalls               = 0;
  TestStalledMicroseconds      = 0;
  mAcpiStatus                  = NULL;
  mAcpiStatusAttempted         = FALSE;
  mAcpiStatusBusy              = FALSE;
  mAcpiStatusDirty             = FALSE;
  mStage                       = "rtb";
  mCloses                      = 0;
  mCloseResult                 = 0;
  mAcpiInstalled               = FALSE;
  memset (&TestClientDiagnostics, 0, sizeof (TestClientDiagnostics));
  TestAcpiLocateResult         = EFI_SUCCESS;
  TestAcpiInstallResult        = EFI_SUCCESS;
  TestAcpiCopyHidden           = FALSE;
  TestAcpiUninstalls           = 0;
  mReadyCallback = NULL;
  TestSerial[0] = 0;
  TestConsoleWrites = 0;
  TestClientResult = EFI_SUCCESS;
  TestReadyEventResult = EFI_SUCCESS;
  TestClosedEvents = 0;
  TestCapExtends = 0;
  TestCapResult = EFI_SUCCESS;
  TestCapDiscoveryResult = TEEC_SUCCESS;
  TestCapMalformedFrame = FALSE;
  TestCapFailPcr = 0;
  mConOut.OutputString = MockOutputString;
  mSystemTable.ConOut = &mConOut;
}

EFI_STATUS
TestStart (
  VOID
  )
{
  return FtpmDxeEntryPoint ((EFI_HANDLE)(UINTN)10, &mSystemTable);
}


/** DXE Core signals this group once, on the first ExitBootServices call. **/
VOID
TestBeforeExitBootServices (
  VOID
  )
{
  TestRequire (!TestAtEbs && mBeforeEbsCallback != NULL);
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
  if (!TestAtEbs) {
    TestBeforeExitBootServices ();
  }

  TestAtEbs = TRUE;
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
