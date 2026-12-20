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
#include <Library/Tpm2CommandLib.h>
#include <Library/TpmPlatformHierarchyLib.h>
#include "../PlatformBm.c"
#include <string.h>
#include <Library/SerialPortLib.h>

STATIC EFI_STATUS  mLocateStatus;
STATIC EFI_STATUS  mCapabilityStatus;
STATIC EFI_STATUS  mRawStatus;
STATIC TPML_PCR_SELECTION  mAllocation;
STATIC BOOLEAN  mEarlyCap;
STATIC BOOLEAN  mBadAllocation;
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

STATIC jmp_buf                         mStop;
STATIC EFI_STATUS                      mHierarchyStatus;
STATIC EFI_STATUS                      mDisableStatus;
STATIC EFI_STATUS                      mCapStatus;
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
STATIC UINTN                           mDisableCount;
STATIC UINTN                           mCapCount;
STATIC BOOLEAN                         mStopped;
STATIC EFI_STATUS                      mRevokeStatus;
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
STATIC CONSOLE_TYPE              mVarType[8];
STATIC VOID                      *mVarPath[8];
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
  assert_int_equal (mPpCount, (mTpmAbsent || mTpmNotPresent || mEarlyCap || mNeedConfirm) ? 0 : 1);
  assert_int_equal (mProtectCount, (mTpmAbsent || mTpmNotPresent || mEarlyCap || mNeedConfirm) ? 0 : 1);
  // A revoked TPM joins the consoles only after its failed cap.
  if (mRevokeCalls != 0) {
    assert_true (EFI_ERROR (mRawStatus) || EFI_ERROR (mCapStatus) || mBadAllocation);
  } else if (mEarlyCap || (EFI_ERROR (mHierarchyStatus) && !mNeedConfirm)) {
    assert_int_equal (mCapCount, 8);
  }
  return EFI_SUCCESS;
}
/** Sky1's Tpm2RevokeLib: FTPMDxe revokes and reports the first reason. **/
EFI_STATUS EFIAPI
Tpm2RevokeForBoot (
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
EFI_STATUS EFIAPI
Tpm2HierarchyControl (
  TPMI_RH_HIERARCHY Auth,
  TPMS_AUTH_COMMAND *Session,
  TPMI_RH_HIERARCHY Hierarchy,
  TPMI_YES_NO State
  )
{
  assert_int_equal (Auth, TPM_RH_PLATFORM);
  assert_null (Session);
  assert_int_equal (Hierarchy, TPM_RH_PLATFORM);
  assert_int_equal (State, NO);
  mDisableCount++;
  Trace ('D');
  return mDisableStatus;
}
EFI_STATUS EFIAPI
Tpm2GetCapabilityPcrs (
  TPML_PCR_SELECTION *Pcrs
  )
{
  CopyMem (Pcrs, &mAllocation, sizeof (*Pcrs));
  return mRawStatus;
}

EFI_STATUS EFIAPI
Tpm2PcrExtend (
  TPMI_DH_PCR Pcr,
  TPML_DIGEST_VALUES *Digests
  )
{
  STATIC CONST UINT8 Sha256[] = {
    0x67, 0xab, 0xdd, 0x72, 0x10, 0x24, 0xf0, 0xff,
    0x4e, 0x0b, 0x3f, 0x4c, 0x2f, 0xc1, 0x3b, 0xc5,
    0xba, 0xd4, 0x2d, 0x0b, 0x78, 0x51, 0xd4, 0x56,
    0xd8, 0x8d, 0x20, 0x3d, 0x15, 0xaa, 0xa4, 0x50
  };
  assert_false (mBadAllocation);
  assert_int_equal (Pcr, mCapCount);
  assert_true (Digests->count >= 2);
  assert_int_equal (Digests->digests[0].hashAlg, TPM_ALG_SHA256);
  assert_memory_equal (&Digests->digests[0].digest, Sha256, sizeof (Sha256));
  assert_int_equal (Digests->digests[1].hashAlg, TPM_ALG_SHA384);
  mCapCount++;
  Trace ('C');
  return mCapStatus;
}

STATIC EFI_STATUS EFIAPI
Cap (
  EFI_TCG2_PROTOCOL *This,
  UINT64 Flags,
  EFI_PHYSICAL_ADDRESS Data,
  UINT64 Size,
  EFI_TCG2_EVENT *Event
  )
{
  // The protocol path cannot establish an independent cap.
  return EFI_UNSUPPORTED;
}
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
  .GetCapability = Capability, .HashLogExtendEvent = Cap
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
  assert_int_equal (mPpCount, (mTpmAbsent || mTpmNotPresent || mEarlyCap) ? 0 : 1);
  assert_int_equal (mProtectCount, (mTpmAbsent || mTpmNotPresent || mEarlyCap) ? 0 : 1);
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
  EFI_STATUS Hierarchy,
  EFI_STATUS Disable,
  EFI_STATUS CapStatus
  )
{
  mHierarchyStatus                = Hierarchy;
  mDisableStatus                  = Disable;
  mCapStatus                      = CapStatus;
  mPpCount = mProtectCount = mDisableCount = mCapCount = mTraceSize = mEndOfDxeCount = 0;
  mStopped                        = FALSE;
  mRevokeCalls                    = 0;
  mSerialLength = mConsoleLength = 0;
  mSerialText[0] = mConsoleText[0] = 0;
  ZeroMem (&mAllocation, sizeof (mAllocation));
  mAllocation.count = 2;
  mAllocation.pcrSelections[0].hash = TPM_ALG_SHA256;
  mAllocation.pcrSelections[1].hash = TPM_ALG_SHA384;
  mAllocation.pcrSelections[0].sizeofSelect = 3;
  mAllocation.pcrSelections[1].sizeofSelect = 3;
  mAllocation.pcrSelections[0].pcrSelect[0] = 0xff;
  mAllocation.pcrSelections[1].pcrSelect[0] = 0xff;
  if (mBadAllocation) {
    mAllocation.pcrSelections[1].pcrSelect[0] = 0x7f;
  }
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
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  // Without a pending request no console is connected before the lock.
  assert_string_equal (mTrace, "PHEU");
  assert_int_equal (SerialLines (), 1);
  assert_string_equal (mConsoleText, mSerialText);
}
STATIC VOID
DisableFallback (
  VOID **State
  )
{
  RunScenario (EFI_DEVICE_ERROR, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_int_equal (mDisableCount, 1);
  assert_int_equal (SerialLines (), 3);
  assert_int_equal (mCapCount, 8);
}
STATIC VOID
CapFallback (
  VOID **State
  )
{
  RunScenario (EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_SUCCESS);
  assert_false (mStopped);
  assert_int_equal (mCapCount, 8);
  assert_int_equal (SerialLines (), 3);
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
  mRevokeStatus       = EFI_SUCCESS;
}

STATIC VOID AssertWarnedWith (CONST CHAR8 *Head, CONST CHAR8 *Detail);

STATIC CONST CHAR8  mRevokedHead[] = "\r\n*** WARNING: the firmware TPM failed. ***\r\n";

STATIC VOID
CapFailureRevokes (
  VOID **State
  )
{
  // Hierarchy protection, its disable and the cap all fail, as they do for
  // a TPM that Tcg2Dxe already revoked: revoke (again), warn and continue.
  HealthyFtpm ();
  RunScenario (EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR);
  assert_false (mStopped);
  assert_int_equal (mRevokeCalls, 1);
  assert_string_equal (mTrace, "PHDCXEVVVVVVSGKRWU");
  assert_non_null (strstr (mSerialText, "TPM BootGate: PCR cap failed (Device Error)\r\n"
                                        "TPM BootGate: TPM revoked for this boot, continuing (Device Error)\r\n"));
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: boot manager PCR cap failed.\r\n");

  // Tcg2Dxe revoked first: the warning names its reason.
  HealthyFtpm ();
  mStartFailure.RevokeReason = "PCR bank discovery failed, protection unproven";
  mStartFailureStatus        = EFI_SUCCESS;
  RunScenario (EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR);
  assert_false (mStopped);
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: PCR bank discovery failed, protection unproven.\r\n");
}

STATIC VOID
RevokeRefusedStops (
  VOID **State
  )
{
  // Without a revocable TPM (the NULL library, or no fTPM protocol) an
  // unproven cap still stops before any console or option runs.
  STATIC CONST EFI_STATUS Refusals[] = { EFI_UNSUPPORTED, EFI_NOT_FOUND };

  for (UINTN Index = 0; Index < ARRAY_SIZE (Refusals); Index++) {
    HealthyFtpm ();
    mRevokeStatus = Refusals[Index];
    RunScenario (EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR);
    assert_true (mStopped);
    assert_int_equal (mRevokeCalls, 1);
    assert_string_equal (mTrace, "PHDCX!");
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
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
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
  TestFtpmSupport = TRUE;
  CopyGuid (&TestTpmInstance, &gEfiTpmDeviceInstanceTpm20DtpmGuid);
  mTpmAbsent                 = TRUE;
  mTpmNotPresent             = FALSE;
  mEarlyCap                  = FALSE;
  mUseTpmStatus              = EFI_DEVICE_ERROR;
  mFtpmLocateStatus          = EFI_SUCCESS;
  mStartFailureStatus        = EFI_SUCCESS;
  mStartFailure.ClientStatus = EFI_SUCCESS;
  mStartFailure.OpenResult   = TEEC_ERROR_TARGET_DEAD;
  mStartFailure.OpenOrigin   = TEEC_ORIGIN_TEE;
  mStartFailure.OpenAttempts = 3;
  mStartFailure.RevokeReason = NULL;
  mRevokeStatus              = EFI_SUCCESS;
}

STATIC VOID
RestorePolicy (
  VOID
  )
{
  ZeroMem (&TestTpmInstance, sizeof (TestTpmInstance));
  mTpmAbsent     = FALSE;
  mTpmNotPresent = FALSE;
  mEarlyCap      = FALSE;
  mUseTpmStatus  = EFI_SUCCESS;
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
    RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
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
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  // Consoles join, FTPMDxe records the warning, the user gets time to read
  // it, and only then do deferred images run. No transport: nothing capped.
  assert_string_equal (mTrace, "EVVVVVVSGKRWU");
  assert_int_equal (mCapCount, 0);
  assert_int_equal (mReportCalls, 1);
  assert_int_equal (mPpCount, 0);
  assert_non_null (strstr (mSerialText, "TPM BootGate: configured fTPM failed, boot not measured (Device Error)\r\n"));
  AssertWarned ("    Error 0xFFFF3024 from the OP-TEE core (origin 3) after 3 open attempt(s).\r\n");
  assert_null (strstr (mConsoleText, "capped"));
  assert_null (strstr (mConsoleText, "absent"));

  // The OP-TEE client never started.
  ConfiguredFtpm ();
  mStartFailure.ClientStatus = EFI_UNSUPPORTED;
  mStartFailure.OpenAttempts = 0;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  AssertWarned ("    The OP-TEE client did not start: Unsupported.\r\n");

  // FTPMDxe never published its protocol: still a failure, not an absence.
  ConfiguredFtpm ();
  mFtpmLocateStatus = EFI_NOT_FOUND;
  mUseTpmStatus     = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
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
  // A usable transport is a detected TPM: cap before EndOfDxe, then warn.
  ConfiguredFtpm ();
  mEarlyCap           = TRUE;
  mUseTpmStatus       = EFI_SUCCESS;
  mStartFailureStatus = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "CCCCCCCCEVVVVVVSGKRWU");
  assert_non_null (strstr (mSerialText, "TPM BootGate: PCRs 0-7 capped, continuing (Success)\r\n"));
  AssertWarned ("    The fTPM started, but the TCG2 measurement service is unavailable.\r\n");

  // An unproven cap revokes the TPM, then warns.
  ConfiguredFtpm ();
  HealthyFtpm ();
  mEarlyCap     = TRUE;
  mUseTpmStatus = EFI_SUCCESS;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_DEVICE_ERROR);
  assert_false (mStopped);
  assert_string_equal (mTrace, "CXEVVVVVVSGKRWU");
  assert_int_equal (mRevokeCalls, 1);
  AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: boot manager PCR cap failed.\r\n");
  RestorePolicy ();
}

STATIC VOID
Tcg2ReportsNoTpm (
  VOID **State
  )
{
  // Tcg2Dxe's degraded service already capped; the gate warns, never re-caps.
  ConfiguredFtpm ();
  mTpmAbsent          = FALSE;
  mTpmNotPresent      = TRUE;
  mUseTpmStatus       = EFI_SUCCESS;
  mStartFailureStatus = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVSGKRWU");
  assert_int_equal (mCapCount, 0);
  assert_non_null (strstr (mSerialText, "TPM BootGate: configured fTPM failed, boot not measured (Not started)\r\n"));
  AssertWarned ("    The fTPM started, but the TCG2 measurement service is unavailable.\r\n");

  // Without a configured TPM the same report is an intentional absence.
  ConfiguredFtpm ();
  TestFtpmSupport = FALSE;
  mTpmAbsent      = FALSE;
  mTpmNotPresent  = TRUE;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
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
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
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
  mNeedConfirm = FALSE;
}
STATIC VOID
PromptWithoutSerialTerminal (
  VOID **State
  )
{
  mNeedConfirm   = TRUE;
  mConsoleStatus = EFI_NOT_FOUND;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVGKPHU");
  mConsoleStatus    = EFI_SUCCESS;
  // A partial match must not start TerminalDxe on another serial device.
  mWrongConsolePath = TRUE;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "EVVVVVVGKPHU");
  mWrongConsolePath = FALSE;
  mNeedConfirm      = FALSE;
}

STATIC VOID
LookupFailureCaps (VOID **State)
{
  mEarlyCap = TRUE;
  mLocateStatus = EFI_DEVICE_ERROR;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "CCCCCCCCEU");
  assert_int_equal (SerialLines (), 2);
  mLocateStatus = EFI_SUCCESS;
  mEarlyCap = FALSE;
}

STATIC VOID
CapabilityFailureCaps (VOID **State)
{
  mEarlyCap = TRUE;
  mCapabilityStatus = EFI_DEVICE_ERROR;
  RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
  assert_false (mStopped);
  assert_string_equal (mTrace, "CCCCCCCCEU");
  assert_int_equal (SerialLines (), 2);
  mCapabilityStatus = EFI_SUCCESS;
  mEarlyCap = FALSE;
}

STATIC VOID
UnprovenCapRevokes (VOID **State)
{
  // Tcg2 unusable and its PCRs cannot be capped: revoke, warn, continue.
  for (UINTN Case = 0; Case < 2; Case++) {
    HealthyFtpm ();
    mEarlyCap = TRUE;
    mLocateStatus = EFI_DEVICE_ERROR;
    mRawStatus = (Case == 0) ? EFI_TIMEOUT : EFI_SUCCESS;
    mBadAllocation = (Case == 1);
    RunScenario (EFI_SUCCESS, EFI_SUCCESS, EFI_SUCCESS);
    assert_false (mStopped);
    assert_int_equal (mCapCount, 0);
    assert_int_equal (mRevokeCalls, 1);
    assert_string_equal (mTrace, "XEVVVVVVSGKRWU");
    assert_non_null (strstr (mSerialText, (Case == 0) ? "TPM BootGate: PCR cap failed (Time out)\r\n" :
                                          "TPM BootGate: PCR cap failed (Compromised Data)\r\n"));
    AssertWarnedWith (mRevokedHead, "    The TPM is revoked for this boot: boot manager PCR cap failed.\r\n");
  }
  mRawStatus = EFI_SUCCESS;
  mBadAllocation = FALSE;
  mLocateStatus = EFI_SUCCESS;
  mEarlyCap = FALSE;
}

STATIC VOID
RawCapBanks (VOID **State)
{
  STATIC CONST TPMI_ALG_HASH Algorithms[] = {
    TPM_ALG_SHA1, TPM_ALG_SHA256, TPM_ALG_SHA384, TPM_ALG_SHA512, TPM_ALG_SM3_256
  };
  UINTN Index;

  ZeroMem (&mAllocation, sizeof (mAllocation));
  mAllocation.count = ARRAY_SIZE (Algorithms);
  for (Index = 0; Index < ARRAY_SIZE (Algorithms); Index++) {
    mAllocation.pcrSelections[Index].hash = Algorithms[Index];
    mAllocation.pcrSelections[Index].sizeofSelect = 3;
    mAllocation.pcrSelections[Index].pcrSelect[0] = 0xff;
  }
  // Keep the mock's first two banks stable; cover the remaining algorithms.
  mAllocation.pcrSelections[0].hash = TPM_ALG_SHA256;
  mAllocation.pcrSelections[1].hash = TPM_ALG_SHA384;
  mAllocation.pcrSelections[2].hash = TPM_ALG_SHA1;
  mCapCount = 0;
  mCapStatus = EFI_SUCCESS;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_SUCCESS);
  assert_int_equal (mCapCount, 8);
  mAllocation.pcrSelections[4].pcrSelect[0] = 0;
  mCapCount = 0;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_SUCCESS);
  assert_int_equal (mCapCount, 8);
  mAllocation.pcrSelections[4].hash = 0xffff;
  mCapCount = 0;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_SUCCESS);
  mAllocation.pcrSelections[4].pcrSelect[0] = 0xff;
  mCapCount = 0;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_COMPROMISED_DATA);
  assert_int_equal (mCapCount, 0);
  mAllocation.pcrSelections[4].hash = TPM_ALG_SHA256;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_COMPROMISED_DATA);
  mAllocation.pcrSelections[4].hash = TPM_ALG_SM3_256;
  mAllocation.pcrSelections[4].sizeofSelect = 0;
  assert_int_equal (PlatformTpmCapPcrs (), EFI_COMPROMISED_DATA);
}

int
main (
  void
  )
{
  const struct CMUnitTest Tests[] = {
    cmocka_unit_test (GateOrder), cmocka_unit_test (DisableFallback), cmocka_unit_test (CapFallback), cmocka_unit_test (CapFailureRevokes), cmocka_unit_test (RevokeRefusedStops), cmocka_unit_test (AbsentTpm), cmocka_unit_test (PromptOnAllConsoles), cmocka_unit_test (PromptWithoutSerialTerminal)
    , cmocka_unit_test (LookupFailureCaps), cmocka_unit_test (CapabilityFailureCaps), cmocka_unit_test (UnprovenCapRevokes), cmocka_unit_test (RawCapBanks)
    , cmocka_unit_test (DisabledTpm), cmocka_unit_test (FailedTpmWarns), cmocka_unit_test (LiveFtpmWithoutTcg2), cmocka_unit_test (Tcg2ReportsNoTpm)
  };
  if (getenv ("GATE_TEST_FILTER") != NULL) {
    cmocka_set_test_filter (getenv ("GATE_TEST_FILTER"));
  }
  return cmocka_run_group_tests (Tests, NULL, NULL);
}
