/** @file Boot gate functional trace against the real platform BDS hook.
   SPDX-License-Identifier: BSD-2-Clause-Patent
 **/
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <cmocka.h>
#include <PiDxe.h>
extern EFI_GUID gPlatformSetupVariableGuid;
extern EFI_GUID gCixFastBootAppGuid;
extern EFI_GUID gBootDiscoveryPolicyMgrFormsetGuid;
extern EFI_GUID gCixFarmEnableFlagGuid;
extern EFI_GUID gCixExitConsoleCallBackGuid;
extern EFI_GUID gCixAndroidLoaderGuid;
extern EFI_GUID gCixLinuxBootSelectGuid;
extern EFI_GUID gUefiShellFileGuid;
extern EFI_GUID gCixAbselectGuid;
// Platform policy read by the gate: FixedPcdGetBool (PcdFTPMSupport) and
// PcdGetPtr (PcdTpmInstanceGuid); see BootGatePcd.h. O6 builds the fTPM in.
BOOLEAN  TestFtpmSupport = TRUE;
EFI_GUID TestTpmInstance;
#include <Protocol/Tcg2Protocol.h>
#include <Protocol/SerialIo.h>
#include <Library/TpmPlatformHierarchyLib.h>
#include "../PlatformBm.c"
#include <string.h>
#include <Library/SerialPortLib.h>

STATIC EFI_STATUS  mLocateStatus;
STATIC EFI_STATUS  mCapabilityStatus;
STATIC BOOLEAN  mEarlyRevoke;
STATIC CHAR8  mSerialText[4096];
STATIC UINTN  mSerialLength;
STATIC CHAR8  mConsoleText[4096];
STATIC UINTN  mConsoleLength;

EFI_BOOT_SERVICES *   gBS;
EFI_RUNTIME_SERVICES *gRT;
EFI_SYSTEM_TABLE *    gST;
#define GUID(Name, Id) EFI_GUID Name = { Id, 0, 0, { 0 } }
GUID (gEfiEndOfDxeEventGroupGuid, 1);
GUID (gEfiPciRootBridgeIoProtocolGuid, 2);
GUID (gEfiPciIoProtocolGuid, 3);
GUID (gEfiGraphicsOutputProtocolGuid, 4);
GUID (gEdkiiNonDiscoverableDeviceProtocolGuid, 5);
GUID (gEdkiiNonDiscoverableUhciDeviceGuid, 6);
GUID (gEdkiiNonDiscoverableEhciDeviceGuid, 7);
GUID (gEdkiiNonDiscoverableXhciDeviceGuid, 8);
GUID (gEfiTtyTermGuid, 9);
GUID (gEfiSimpleTextInProtocolGuid, 10);
GUID (gEfiSimpleTextOutProtocolGuid, 11);
GUID (gEfiDevicePathProtocolGuid, 12);
GUID (gPlatformBootManagerProtocolGuid, 13);
GUID (gEfiTcg2ProtocolGuid, 14);
GUID (gEfiSerialIoProtocolGuid, 15);
GUID (gEfiTpmDeviceInstanceNoneGuid, 16);
GUID (gEfiTpmDeviceInstanceTpm12Guid, 17);
GUID (gEfiTpmDeviceInstanceTpm20DtpmGuid, 18);
GUID (gCixFtpmInitProtocolGuid, 19);
GUID (gEdkiiTpm2RevokeProtocolGuid, 20);

STATIC jmp_buf                         mStop;
STATIC EFI_STATUS                      mHierarchyStatus;
STATIC EFI_STATUS                      mConsoleStatus;
STATIC BOOLEAN                         mTpmAbsent;
STATIC BOOLEAN                         mTpmNotPresent;
STATIC EFI_STATUS                      mUseTpmStatus;
STATIC EFI_STATUS                      mFtpmLocateStatus;
STATIC EFI_STATUS                      mStartFailureStatus;
STATIC FTPM_START_FAILURE              mStartFailure;
STATIC UINTN                           mReportCalls;
STATIC UINTN                           mStallMicroseconds;
STATIC UINTN                           mAttributes[4];
STATIC UINTN                           mAttributeCount;
STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE     mMode;
STATIC BOOLEAN                         mNeedConfirm;
STATIC BOOLEAN                         mWrongConsolePath;
STATIC UINTN                           mPpCount;
STATIC UINTN                           mProtectCount;
STATIC BOOLEAN                         mStopped;
STATIC EFI_STATUS                      mRevokeStatus;
STATIC EFI_STATUS                      mRevokeLocateStatus;
STATIC UINTN                           mRevokeCalls;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL  mInput;
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL mOutput;
STATIC EFI_BOOT_SERVICES               mBootServices;
STATIC EFI_SYSTEM_TABLE                mSystemTable;
STATIC CHAR8                           mTrace[128];
STATIC UINTN                           mTraceSize;

#define SERIAL_HANDLE  ((EFI_HANDLE)(UINTN)1)
#define GOP_HANDLE     ((EFI_HANDLE)(UINTN)3)
#define USB_HANDLE     ((EFI_HANDLE)(UINTN)4)
STATIC NON_DISCOVERABLE_DEVICE   mUsbHost = { .Type = &gEdkiiNonDiscoverableXhciDeviceGuid };
STATIC UINTN                     mEndOfDxeCount;
STATIC EFI_DEVICE_PATH_PROTOCOL  mGopPath = {
  END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
};
STATIC CONSOLE_TYPE              mVarType[16];
STATIC VOID                      *mVarPath[16];
STATIC UINTN                     mVarCount;

STATIC VOID
Trace (
  CHAR8 Ch
  )
{
  mTrace[mTraceSize++] = Ch;
  mTrace[mTraceSize]   = 0;
}
VOID EFIAPI
CpuDeadLoop (
  VOID
  )
{
  mStopped = TRUE;
  Trace ('!');
  longjmp (mStop, 1);
}
EFI_STATUS EFIAPI
EfiEventGroupSignal (
  CONST EFI_GUID *Guid
  )
{
  assert_ptr_equal (Guid, &gEfiEndOfDxeEventGroupGuid);
  Trace ('E');
  mEndOfDxeCount++;
  // A prompt needs the USB controllers that register at EndOfDxe, so it
  // signals EndOfDxe before PP and the lock; other boots lock first.
  assert_int_equal (mPpCount, (mTpmAbsent || mTpmNotPresent || mEarlyRevoke || mNeedConfirm) ? 0 : 1);
  assert_int_equal (mProtectCount, (mTpmAbsent || mTpmNotPresent || mEarlyRevoke || mNeedConfirm) ? 0 : 1);
  // A failed TPM is revoked before any console joins or any option runs.
  assert_int_equal (mRevokeCalls, (mEarlyRevoke || (EFI_ERROR (mHierarchyStatus) && !mNeedConfirm)) ? 1 : 0);
  return EFI_SUCCESS;
}
/** FTPMDxe's EDKII_TPM2_REVOKE_PROTOCOL: revokes and reports the first reason. **/
STATIC EFI_STATUS EFIAPI
RevokeForBoot (
  CONST CHAR8 *Reason,
  EFI_STATUS Status
  )
{
  assert_true (EFI_ERROR (Status));
  mRevokeCalls++;
  Trace ('X');
  if (!EFI_ERROR (mRevokeStatus) && (mStartFailure.RevokeReason == NULL)) {
    mStartFailure.RevokeReason = Reason;
    mStartFailureStatus        = EFI_SUCCESS;
  }
  return mRevokeStatus;
}
VOID EFIAPI
Tcg2PhysicalPresenceLibProcessRequest (
  TPM2B_AUTH *Auth
  )
{
  assert_null (Auth);
  assert_ptr_equal (gST->ConIn, &mInput);
  assert_ptr_equal (gST->ConOut, &mOutput);
  mPpCount++;
  Trace ('P');
}
EFI_STATUS EFIAPI
ConfigureTpmPlatformHierarchy (
  VOID
  )
{
  assert_int_equal (mPpCount, 1);
  mProtectCount++;
  Trace ('H');
  return mHierarchyStatus;
}
STATIC EDKII_TPM2_REVOKE_PROTOCOL mRevoke = { RevokeForBoot };
STATIC EFI_STATUS EFIAPI
Capability (
  EFI_TCG2_PROTOCOL *This,
  EFI_TCG2_BOOT_SERVICE_CAPABILITY *Cap
  )
{
  Cap->TPMPresentFlag = !mTpmNotPresent;
  return mCapabilityStatus;
}
STATIC EFI_TCG2_PROTOCOL mTcg2 = {
  .GetCapability = Capability
};
// FTPMDxe's start-up record, as the boot manager sees it.
STATIC EFI_STATUS EFIAPI
ReportStartFailure (
  FTPM_INIT_PROTOCOL *This,
  FTPM_START_FAILURE *Failure
  )
{
  mReportCalls++;
  Trace ('R');
  if (!EFI_ERROR (mStartFailureStatus)) {
    *Failure = mStartFailure;
  }
  return mStartFailureStatus;
}
STATIC FTPM_INIT_PROTOCOL mFtpm = { .ReportStartFailure = ReportStartFailure };
EFI_STATUS EFIAPI
Tpm2RequestUseTpm (
  VOID
  )
{
  return mUseTpmStatus;
}
STATIC EFI_STATUS EFIAPI
Stall (
  UINTN Microseconds
  )
{
  Trace ('W');
  mStallMicroseconds += Microseconds;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
SetAttribute (
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This,
  UINTN Attribute
  )
{
  assert_true (mAttributeCount < ARRAY_SIZE (mAttributes));
  mAttributes[mAttributeCount++] = Attribute;
  mMode.Attribute                = (INT32)Attribute;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
LocateProtocol (
  EFI_GUID *Guid,
  VOID *Registration,
  VOID **Interface
  )
{
  assert_null (Registration);
  if (Guid == &gEfiTcg2ProtocolGuid) {
    *Interface = &mTcg2;
    return mTpmAbsent ? EFI_NOT_FOUND : mLocateStatus;
  }
  if (Guid == &gCixFtpmInitProtocolGuid) {
    *Interface = &mFtpm;
    return mFtpmLocateStatus;
  }
  if (Guid == &gEdkiiTpm2RevokeProtocolGuid) {
    *Interface = &mRevoke;
    return mRevokeLocateStatus;
  }
  assert_ptr_equal (Guid, &gPlatformBootManagerProtocolGuid);
  return EFI_NOT_FOUND;
}
STATIC EFI_STATUS EFIAPI
LocateDevicePath (
  EFI_GUID *Guid,
  EFI_DEVICE_PATH_PROTOCOL **Path,
  EFI_HANDLE *Handle
  )
{
  assert_ptr_equal (Guid, &gEfiSerialIoProtocolGuid);
  assert_ptr_equal (*Path, &mSerialConsole);
  assert_memory_equal (&mSerialConsole.TermType.Guid, &gEfiTtyTermGuid, sizeof (EFI_GUID));
  if (EFI_ERROR (mConsoleStatus)) {
    return mConsoleStatus;
  }
  *Path   = mWrongConsolePath ? &mSerialConsole.Uart.Header : &mSerialConsole.TermType.Header;
  *Handle = SERIAL_HANDLE;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
HandleProtocol (
  EFI_HANDLE Handle,
  EFI_GUID *Guid,
  VOID **Interface
  )
{
  assert_ptr_equal (Handle, USB_HANDLE);
  assert_ptr_equal (Guid, &gEdkiiNonDiscoverableDeviceProtocolGuid);
  *Interface = &mUsbHost;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
ConnectController (
  EFI_HANDLE Handle,
  EFI_HANDLE *Drivers,
  EFI_DEVICE_PATH_PROTOCOL *Path,
  BOOLEAN Recursive
  )
{
  assert_null (Drivers);
  if (Handle == SERIAL_HANDLE) {
    // Recursion lets ConPlatform and ConSplitter adopt the terminal child.
    assert_ptr_equal (Path, &mSerialConsole.TermType.Header);
    assert_true (Recursive);
    Trace ('S');
    return EFI_SUCCESS;
  }
  assert_null (Path);
  assert_false (Recursive);
  if (Handle == GOP_HANDLE) {
    Trace ('G');
  } else {
    assert_ptr_equal (Handle, USB_HANDLE);
    Trace ('K');
  }
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
LocateHandleBuffer (
  EFI_LOCATE_SEARCH_TYPE Type,
  EFI_GUID *Guid,
  VOID *Key,
  UINTN *Count,
  EFI_HANDLE **Buffer
  )
{
  assert_int_equal (Type, ByProtocol);
  assert_null (Key);
  *Buffer = malloc (sizeof (EFI_HANDLE));
  assert_non_null (*Buffer);
  if (Guid == &gEfiGraphicsOutputProtocolGuid) {
    **Buffer = GOP_HANDLE;
  } else {
    // The PCI root bridges are not connected yet: only SoC USB hosts exist,
    // and their drivers register them from EndOfDxe notifications.
    assert_ptr_equal (Guid, &gEdkiiNonDiscoverableDeviceProtocolGuid);
    assert_int_equal (mEndOfDxeCount, 1);
    **Buffer = USB_HANDLE;
  }
  *Count = 1;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI
FreeBuffer (
  VOID *Buffer
  )
{
  free (Buffer);
  return EFI_SUCCESS;
}
BOOLEAN EFIAPI
Tcg2PhysicalPresenceLibNeedUserConfirm (
  VOID
  )
{
  return mNeedConfirm;
}
UINTN EFIAPI
SerialPortWrite (
  UINT8 *Buffer,
  UINTN Size
  )
{
  assert_true (mSerialLength + Size < sizeof (mSerialText));
  CopyMem (mSerialText + mSerialLength, Buffer, Size);
  mSerialLength += Size;
  mSerialText[mSerialLength] = 0;
  return Size;
}

STATIC EFI_STATUS EFIAPI
OutputString (
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This,
  CHAR16 *Text
  )
{
  while (*Text != 0) {
    assert_true (mConsoleLength + 1 < sizeof (mConsoleText));
    mConsoleText[mConsoleLength++] = (CHAR8)*Text++;
  }
  mConsoleText[mConsoleLength] = 0;
  return EFI_SUCCESS;
}

UINTN EFIAPI
Print (
  CONST CHAR16 *Format,
  ...
  )
{
  abort ();
}

/* Stop at the actual first outside-trust-set dispatch, not at a mock gate. */
EFI_STATUS EFIAPI
EfiBootManagerDispatchDeferredImages (
  VOID
  )
{
  Trace ('U');
  assert_int_equal (mPpCount, (mTpmAbsent || mTpmNotPresent || mEarlyRevoke) ? 0 : 1);
  assert_int_equal (mProtectCount, (mTpmAbsent || mTpmNotPresent || mEarlyRevoke) ? 0 : 1);
  assert_int_equal (mEndOfDxeCount, 1);
  longjmp (mStop, 1);
}
EFI_STATUS EFIAPI
EfiBootManagerUpdateConsoleVariable (
  CONSOLE_TYPE Type,
  EFI_DEVICE_PATH_PROTOCOL *Add,
  EFI_DEVICE_PATH_PROTOCOL *Remove
  )
{
  assert_null (Remove);
  assert_true (mVarCount < ARRAY_SIZE (mVarType));
  mVarType[mVarCount]   = Type;
  mVarPath[mVarCount++] = Add;
  Trace ('V');
  return EFI_SUCCESS;
}
EFI_STATUS EFIAPI
EfiBootManagerRegisterContinueKeyOption (
  UINT32 Modifier,
  ...
  )
{
  abort ();
}
EFI_STATUS EFIAPI
EfiBootManagerGetBootManagerMenu (
  EFI_BOOT_MANAGER_LOAD_OPTION *Option
  )
{
  abort ();
}
EFI_STATUS EFIAPI
EfiBootManagerAddKeyOptionVariable (
  EFI_BOOT_MANAGER_KEY_OPTION *Added,
  UINT16 Number,
  UINT32 Modifier,
  ...
  )
{
  abort ();
}
EFI_BOOT_MANAGER_LOAD_OPTION *EFIAPI
EfiBootManagerGetLoadOptions (
  UINTN *Count,
  EFI_BOOT_MANAGER_LOAD_OPTION_TYPE Type
  )
{
  abort ();
}
EFI_STATUS EFIAPI
EfiBootManagerFreeLoadOptions (
  EFI_BOOT_MANAGER_LOAD_OPTION *Options,
  UINTN Count
  )
{
  abort ();
}
INTN EFIAPI
EfiBootManagerFindLoadOption (
  CONST EFI_BOOT_MANAGER_LOAD_OPTION *Key,
  CONST EFI_BOOT_MANAGER_LOAD_OPTION *Array,
  UINTN Count
  )
{
  abort ();
}
EFI_STATUS EFIAPI
EfiBootManagerAddLoadOptionVariable (
  EFI_BOOT_MANAGER_LOAD_OPTION *Option,
  UINTN Position
  )
{
  abort ();
}
CHAR16 *EFIAPI
ConvertDevicePathToText (
  CONST EFI_DEVICE_PATH_PROTOCOL *Path,
  BOOLEAN Display,
  BOOLEAN Shortcuts
  )
{
  return NULL;
}
EFI_DEVICE_PATH_PROTOCOL *EFIAPI
DevicePathFromHandle (
  EFI_HANDLE Handle
  )
{
  return (Handle == GOP_HANDLE) ? &mGopPath : NULL;
}
BOOLEAN EFIAPI
PostCodeEnabled (
  VOID
  )
{
  abort ();
}
UINT32 EFIAPI
PostCode (
  POST_CODE_KEY Value
  )
{
  abort ();
}

STATIC VOID
RunScenario (
  EFI_STATUS Hierarchy
  )
{
  mHierarchyStatus                = Hierarchy;
  mPpCount = mProtectCount = mTraceSize = mEndOfDxeCount = 0;
  mStopped                        = FALSE;
  mRevokeCalls                    = 0;
  mSerialLength = mConsoleLength = 0;
  mSerialText[0] = mConsoleText[0] = 0;
  mOutput.OutputString = OutputString;
  mOutput.SetAttribute = SetAttribute;
  mOutput.Mode         = &mMode;
  mMode.Attribute      = EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK);
  mAttributeCount      = 0;
  mReportCalls         = 0;
  mStallMicroseconds   = 0;
  mVarCount            = 0;
  mEndOfDxeSignaled               = FALSE;
  ZeroMem (&mBootServices, sizeof (mBootServices));
  ZeroMem (&mSystemTable, sizeof (mSystemTable));
  // The console splitter, which owns every console that joins it.
  mSystemTable.ConIn  = &mInput;
  mSystemTable.ConOut = &mOutput;
  mBootServices.LocateProtocol     = LocateProtocol;
  mBootServices.LocateDevicePath   = LocateDevicePath;
  mBootServices.HandleProtocol     = HandleProtocol;
  mBootServices.ConnectController  = ConnectController;
  mBootServices.LocateHandleBuffer = LocateHandleBuffer;
  mBootServices.FreePool           = FreeBuffer;
  mBootServices.Stall              = Stall;
  gBS                              = &mBootServices;
  gST                              = &mSystemTable;
  if (setjmp (mStop) == 0) {
    PlatformBootManagerBeforeConsole ();
    fail ();
  }
  printf ("bootgate trace: %s\n", mTrace);
}
/** Status lines carry fixed text plus a status; count them. **/
STATIC UINTN
SerialLines (
  VOID
  )
{
  UINTN        Lines = 0;
  CONST CHAR8  *Text;

  for (Text = mSerialText; (Text = strstr (Text, "\r\n")) != NULL; Text += 2) {
    Lines++;
  }
  return Lines;
}
STATIC VOID
GateOrder (
  VOID **State
  )
{
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  // Without a pending request no console is connected before the lock.
  assert_string_equal (mTrace, "PHEU");
  assert_int_equal (SerialLines (), 1);
  assert_string_equal (mConsoleText, mSerialText);
  assert_int_equal (mRevokeCalls, 0);
}
/** A TPM started healthy; FTPMDxe reports nothing until it is revoked. **/
STATIC VOID
HealthyFtpm (
  VOID
  )
{
  ZeroMem (&mStartFailure, sizeof (mStartFailure));
  mStartFailureStatus = EFI_NOT_FOUND;
  mFtpmLocateStatus   = EFI_SUCCESS;
  mRevokeLocateStatus = EFI_SUCCESS;
  mRevokeStatus       = EFI_SUCCESS;
}

STATIC VOID AssertWarnedWith (CONST CHAR8 *Head, CONST CHAR8 *Detail);

STATIC CONST CHAR8  mRevokedHead[] = "\r\n*** WARNING: the firmware TPM failed. ***\r\n";

STATIC VOID
HierarchyFailureRevokes (
  VOID **State
  )
{
  // Hierarchy protection fails, as it does for a TPM that FTPMDxe stopped
  // serving: revoke, warn on every console and continue.
  HealthyFtpm ();
  RunScenario (EFI_DEVICE_ERROR);
  assert_false (mStopped);
  assert_int_equal (mRevokeCalls, 1);
  assert_string_equal (mTrace, "PHXEVVVVVVSGKRWU");
  assert_non_null (strstr (mSerialText, "TPM BootGate: TPM revoked for this boot, continuing (Device Error)\r\n"));
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: hierarchy protection failed.\r\n");

  // FTPMDxe revoked first: the warning names its reason.
  HealthyFtpm ();
  mStartFailure.RevokeReason = "measurement failed";
  mStartFailureStatus        = EFI_SUCCESS;
  RunScenario (EFI_DEVICE_ERROR);
  assert_false (mStopped);
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: measurement failed.\r\n");
}

STATIC VOID
RevokeRefusedStops (
  VOID **State
  )
{
  // Without a revocable TPM (no revoke protocol, or a refusal) a failed TPM
  // still stops before any console or option runs.
  for (UINTN Index = 0; Index < 2; Index++) {
    HealthyFtpm ();
    if (Index == 0) {
      mRevokeLocateStatus = EFI_NOT_FOUND;
    } else {
      mRevokeStatus = EFI_UNSUPPORTED;
    }
    RunScenario (EFI_DEVICE_ERROR);
    assert_true (mStopped);
    assert_string_equal (mTrace, (Index == 0) ? "PH!" : "PHX!");
    assert_int_equal (mEndOfDxeCount, 0);
  }
  HealthyFtpm ();
}
STATIC VOID
AbsentTpm (
  VOID **State
  )
{
  // A discrete-TPM build without a chip: absent from the start, no warning.
  TestFtpmSupport = FALSE;
  mTpmAbsent      = TRUE;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  assert_int_equal (mPpCount, 0);
  assert_int_equal (mProtectCount, 0);
  assert_int_equal (SerialLines (), 1);
  assert_string_equal (mSerialText, "TPM BootGate: TPM absent, continuing (Not Found)\r\n");
  assert_string_equal (mTrace, "EU");
  assert_int_equal (mReportCalls, 0);
  assert_int_equal (mStallMicroseconds, 0);
  mTpmAbsent      = FALSE;
  TestFtpmSupport = TRUE;
}

/** O6 defaults: fTPM built in, TPM 2.0 instance selected, Tcg2 missing. **/
STATIC VOID
ConfiguredFtpm (
  VOID
  )
{
  HealthyFtpm ();
  TestFtpmSupport = TRUE;
  CopyGuid (&TestTpmInstance, &gEfiTpmDeviceInstanceTpm20DtpmGuid);
  mTpmAbsent                 = TRUE;
  mTpmNotPresent             = FALSE;
  mEarlyRevoke               = FALSE;
  mUseTpmStatus              = EFI_DEVICE_ERROR;
  mStartFailureStatus        = EFI_SUCCESS;
  mStartFailure.ClientStatus = EFI_SUCCESS;
  mStartFailure.OpenResult   = TEEC_ERROR_TARGET_DEAD;
  mStartFailure.OpenOrigin   = TEEC_ORIGIN_TEE;
  mStartFailure.OpenAttempts = 3;
}

STATIC VOID
RestorePolicy (
  VOID
  )
{
  ZeroMem (&TestTpmInstance, sizeof (TestTpmInstance));
  mTpmAbsent     = FALSE;
  mTpmNotPresent = FALSE;
  mEarlyRevoke   = FALSE;
  mUseTpmStatus  = EFI_SUCCESS;
  mLocateStatus  = EFI_SUCCESS;
  mCapabilityStatus = EFI_SUCCESS;
  HealthyFtpm ();
}

STATIC CONST CHAR8  mWarningHead[] = "\r\n*** WARNING: the firmware TPM failed to start. ***\r\n";
STATIC CONST CHAR8  mWarningTail[] =
  "    This boot is NOT measured: PCRs and the TPM event log do not describe it.\r\n"
  "    Continuing without a TPM. Details: FtpmStatus variable, ACPI table OEMF.\r\n\r\n";

STATIC BOOLEAN
Registered (
  CONSOLE_TYPE Type,
  VOID *Path
  );

/** The warning reached the console splitter and the serial port, highlighted. **/
STATIC VOID
AssertWarnedWith (
  CONST CHAR8 *Head,
  CONST CHAR8 *Detail
  )
{
  CHAR8  Expected[512];

  snprintf (Expected, sizeof (Expected), "%s%s%s", Head, Detail, mWarningTail);
  assert_non_null (strstr (mConsoleText, Expected));
  assert_non_null (strstr (mSerialText, Expected));
  assert_int_equal (mAttributeCount, 2);
  assert_int_equal (mAttributes[0], EFI_TEXT_ATTR (EFI_LIGHTRED, EFI_BLACK));
  assert_int_equal (mAttributes[1], EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
  assert_true (mStallMicroseconds >= 1000000);
  // Every built-in console joined before the warning.
  assert_true (Registered (ConOut, &mSerialConsole));
  assert_true (Registered (ConOut, &mGopPath));
}

STATIC VOID
AssertWarned (
  CONST CHAR8 *Detail
  )
{
  AssertWarnedWith (mWarningHead, Detail);
}

STATIC VOID
DisabledTpm (
  VOID **State
  )
{
  // Deselecting the TPM 2.0 instance is intentional, even with a failed fTPM.
  STATIC EFI_GUID *CONST Instances[] = { &gEfiTpmDeviceInstanceNoneGuid, &gEfiTpmDeviceInstanceTpm12Guid };

  for (UINTN Index = 0; Index < ARRAY_SIZE (Instances); Index++) {
    ConfiguredFtpm ();
    CopyGuid (&TestTpmInstance, Instances[Index]);
    RunScenario (EFI_SUCCESS);
    assert_false (mStopped);
    assert_string_equal (mSerialText, "TPM BootGate: TPM disabled, continuing (Unsupported)\r\n");
    assert_string_equal (mConsoleText, mSerialText);
    assert_string_equal (mTrace, "EU");
    assert_int_equal (mReportCalls, 0);
    assert_int_equal (mStallMicroseconds, 0);
  }
  RestorePolicy ();
}

STATIC VOID
FailedTpmWarns (
  VOID **State
  )
{
  ConfiguredFtpm ();
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  // Consoles join, FTPMDxe records the warning, the user gets time to read
  // it, and only then do deferred images run. No transport: nothing revoked.
  assert_string_equal (mTrace, "EVVVVVVSGKRWU");
  assert_int_equal (mReportCalls, 1);
  assert_int_equal (mPpCount, 0);
  assert_non_null (strstr (mSerialText, "TPM BootGate: configured fTPM failed, boot not measured (Device Error)\r\n"));
  AssertWarned ("    Error 0xFFFF3024 from the OP-TEE core (origin 3) after 3 open attempt(s).\r\n");
  assert_null (strstr (mConsoleText, "absent"));

  // The OP-TEE client never started.
  ConfiguredFtpm ();
  mStartFailure.ClientStatus = EFI_UNSUPPORTED;
  mStartFailure.OpenAttempts = 0;
  RunScenario (EFI_SUCCESS);
  AssertWarned ("    The OP-TEE client did not start: Unsupported.\r\n");

  // FTPMDxe never published its protocol: still a failure, not an absence.
  ConfiguredFtpm ();
  mFtpmLocateStatus   = EFI_NOT_FOUND;
  mRevokeLocateStatus = EFI_NOT_FOUND;
  mUseTpmStatus       = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVSGKWU");
  assert_non_null (strstr (mSerialText, "TPM BootGate: configured fTPM failed, boot not measured (Not Found)\r\n"));
  AssertWarned ("    The fTPM driver published no status (Not Found).\r\n");
  RestorePolicy ();
}

STATIC VOID
LiveFtpmWithoutTcg2 (
  VOID **State
  )
{
  // A usable transport is a detected TPM: revoke before EndOfDxe, then warn.
  ConfiguredFtpm ();
  mEarlyRevoke        = TRUE;
  mUseTpmStatus       = EFI_SUCCESS;
  mStartFailure.OpenResult = TEEC_SUCCESS;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "XEVVVVVVSGKRWU");
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: fTPM live without Tcg2.\r\n");
  RestorePolicy ();
}

STATIC VOID
Tcg2UnusableRevokes (VOID **State)
{
  // Tcg2 is installed but cannot be queried: revoke before EndOfDxe, warn.
  for (UINTN Case = 0; Case < 2; Case++) {
    HealthyFtpm ();
    mEarlyRevoke = TRUE;
    if (Case == 0) {
      mLocateStatus = EFI_DEVICE_ERROR;
    } else {
      mCapabilityStatus = EFI_DEVICE_ERROR;
    }
    RunScenario (EFI_SUCCESS);
    assert_false (mStopped);
    assert_string_equal (mTrace, "XEVVVVVVSGKRWU");
    assert_non_null (strstr (mSerialText, "TPM BootGate: Tcg2 unavailable (Device Error)\r\n"));
    AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: Tcg2 unavailable.\r\n");
    RestorePolicy ();
  }
}

STATIC VOID
Tcg2ReportsNoTpm (
  VOID **State
  )
{
  // Tcg2Dxe revoked the TPM and reports it absent: the gate warns with the
  // revocation reason, leaves pending PP requests and the hierarchy alone,
  // and never revokes again.
  ConfiguredFtpm ();
  mTpmAbsent                 = FALSE;
  mTpmNotPresent             = TRUE;
  mNeedConfirm               = TRUE;
  mUseTpmStatus              = EFI_DEVICE_ERROR;
  mStartFailure.OpenResult   = TEEC_SUCCESS;
  mStartFailure.RevokeReason = "measurement failed";
  RunScenario (EFI_SUCCESS);
  mNeedConfirm = FALSE;
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVSGKRWU");
  assert_int_equal (mRevokeCalls, 0);
  assert_int_equal (mPpCount, 0);
  assert_int_equal (mProtectCount, 0);
  assert_non_null (strstr (mSerialText, "TPM BootGate: configured fTPM failed, boot not measured (Device Error)\r\n"));
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: measurement failed.\r\n");

  // Without a configured TPM the same report is an intentional absence.
  ConfiguredFtpm ();
  TestFtpmSupport = FALSE;
  mTpmAbsent      = FALSE;
  mTpmNotPresent  = TRUE;
  RunScenario (EFI_SUCCESS);
  assert_string_equal (mSerialText, "TPM BootGate: TPM absent, continuing (Not Found)\r\n");
  assert_int_equal (mStallMicroseconds, 0);
  TestFtpmSupport = TRUE;
  RestorePolicy ();
}
STATIC BOOLEAN
Registered (
  CONSOLE_TYPE Type,
  VOID *Path
  )
{
  for (UINTN Index = 0; Index < mVarCount; Index++) {
    if ((mVarType[Index] == Type) && (mVarPath[Index] == Path)) {
      return TRUE;
    }
  }
  return FALSE;
}
STATIC VOID
PromptOnAllConsoles (
  VOID **State
  )
{
  mNeedConfirm = TRUE;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  // EndOfDxe registers the USB controllers; the built-in paths are written
  // before ConPlatform sees serial, GOP and USB join, all before PP and the
  // lock; the deferred-image dispatch follows the lock.
  assert_string_equal (mTrace, "EVVVVVVSGKPHU");
  assert_true (Registered (ConIn, &mUsbKeyboard));
  assert_true (Registered (ConIn, &mSerialConsole));
  assert_true (Registered (ConOut, &mSerialConsole));
  assert_true (Registered (ErrOut, &mSerialConsole));
  assert_true (Registered (ConOut, &mGopPath));

  // A pending request on a TPM that fails the lock still revokes and warns.
  HealthyFtpm ();
  RunScenario (EFI_DEVICE_ERROR);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVSGKPHXVVVVVVSGKRWU");
  assert_int_equal (mRevokeCalls, 1);
  mNeedConfirm = FALSE;
}
STATIC VOID
PromptWithoutSerialTerminal (
  VOID **State
  )
{
  mNeedConfirm   = TRUE;
  mConsoleStatus = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVGKPHU");
  mConsoleStatus    = EFI_SUCCESS;
  // A partial match must not start TerminalDxe on another serial device.
  mWrongConsolePath = TRUE;
  RunScenario (EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVGKPHU");
  mWrongConsolePath = FALSE;
  mNeedConfirm      = FALSE;
}

int
main (
  void
  )
{
  const struct CMUnitTest Tests[] = {
    cmocka_unit_test (GateOrder), cmocka_unit_test (HierarchyFailureRevokes), cmocka_unit_test (RevokeRefusedStops),
    cmocka_unit_test (AbsentTpm), cmocka_unit_test (PromptOnAllConsoles), cmocka_unit_test (PromptWithoutSerialTerminal),
    cmocka_unit_test (Tcg2UnusableRevokes), cmocka_unit_test (DisabledTpm), cmocka_unit_test (FailedTpmWarns),
    cmocka_unit_test (LiveFtpmWithoutTcg2), cmocka_unit_test (Tcg2ReportsNoTpm)
  };
  if (getenv ("GATE_TEST_FILTER") != NULL) {
    cmocka_set_test_filter (getenv ("GATE_TEST_FILTER"));
  }
  return cmocka_run_group_tests (Tests, NULL, NULL);
}
