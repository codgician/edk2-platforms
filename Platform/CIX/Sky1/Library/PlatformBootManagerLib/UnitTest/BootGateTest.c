/** @file
  Boot gate decisions in the real platform BDS hook, up to the first dispatch
  of code outside the firmware volumes.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <string.h>
#include "HostRows.h"
#include <PiDxe.h>
extern EFI_GUID  gPlatformSetupVariableGuid, gCixFastBootAppGuid, gBootDiscoveryPolicyMgrFormsetGuid;
extern EFI_GUID  gCixFarmEnableFlagGuid, gCixExitConsoleCallBackGuid, gCixAndroidLoaderGuid;
extern EFI_GUID  gCixLinuxBootSelectGuid, gUefiShellFileGuid, gCixAbselectGuid;
#include "../PlatformBm.c"
#include <Library/PrintLib.h>

EFI_BOOT_SERVICES     *gBS;
EFI_RUNTIME_SERVICES  *gRT;
EFI_SYSTEM_TABLE      *gST;
#define GUID(Name, Id)  EFI_GUID Name = { Id, 0, 0, { 0 } }
GUID (gEfiEndOfDxeEventGroupGuid, 1); GUID (gEfiPciRootBridgeIoProtocolGuid, 2); GUID (gEfiPciIoProtocolGuid, 3);
GUID (gEfiGraphicsOutputProtocolGuid, 4); GUID (gEdkiiNonDiscoverableDeviceProtocolGuid, 5);
GUID (gEdkiiNonDiscoverableUhciDeviceGuid, 6); GUID (gEdkiiNonDiscoverableEhciDeviceGuid, 7);
GUID (gEdkiiNonDiscoverableXhciDeviceGuid, 8); GUID (gEfiTtyTermGuid, 9); GUID (gEfiSimpleTextInProtocolGuid, 10);
GUID (gEfiDevicePathProtocolGuid, 11); GUID (gPlatformBootManagerProtocolGuid, 12); GUID (gEfiTcg2ProtocolGuid, 13);
GUID (gEfiSerialIoProtocolGuid, 14); GUID (gEdkiiTpm2TransportProtocolGuid, 15);
GUID (gEdkiiVariableLockProtocolGuid, 16); GUID (gEfiTcg2PhysicalPresenceGuid, 17);

typedef struct {
  BOOLEAN        NoTransport;
  CONST CHAR8    *Failure;    ///< The transport's Failure before the gate.
  BOOLEAN        Tcg2Absent;
  BOOLEAN        Confirm;     ///< A PP request needs confirmation.
  EFI_STATUS     Hierarchy;
  BOOLEAN        Warned;
} GATE_ROW;

STATIC struct {
  CONST GATE_ROW                    *Row;
  jmp_buf                           Stop;
  UINTN                             Step, EndOfDxe, Lock, Vars, Serial, Pp, Hierarchy, Revoke, Dispatch, Stall;
  CHAR8                             Warning[256];
  EDKII_TPM2_TRANSPORT_PROTOCOL     Tpm;
  EFI_SIMPLE_TEXT_OUTPUT_MODE       Mode;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL   Output;
  EFI_BOOT_SERVICES                 BootServices;
  EFI_SYSTEM_TABLE                  SystemTable;
} m;

STATIC VOID At (UINTN *Step) { if (*Step == 0) { *Step = ++m.Step; } }

EFI_STATUS EFIAPI
EfiEventGroupSignal (CONST EFI_GUID *Guid)
{
  assert_true (Guid == &gEfiEndOfDxeEventGroupGuid && m.EndOfDxe == 0);
  At (&m.EndOfDxe);
  return EFI_SUCCESS;
}

STATIC VOID EFIAPI
Revoke (EDKII_TPM2_TRANSPORT_PROTOCOL *This, CONST CHAR8 *Reason)
{
  At (&m.Revoke);
  This->Failure = (This->Failure == NULL) ? Reason : This->Failure;
}

STATIC EFI_STATUS EFIAPI
RequestToLock (CONST EDKII_VARIABLE_LOCK_PROTOCOL *This, CHAR16 *Name, EFI_GUID *Guid)
{
  assert_ptr_equal (Guid, &gEfiTcg2PhysicalPresenceGuid);
  assert_int_equal (StrCmp (Name, TCG2_PHYSICAL_PRESENCE_FLAGS_VARIABLE), 0);
  At (&m.Lock);
  return EFI_SUCCESS;
}

STATIC EDKII_VARIABLE_LOCK_PROTOCOL  mLock = { RequestToLock };

VOID EFIAPI
Tcg2PhysicalPresenceLibProcessRequest (TPM2B_AUTH *Auth)
{
  assert_true (Auth == NULL && m.Pp == 0);
  At (&m.Pp);
}

BOOLEAN EFIAPI Tcg2PhysicalPresenceLibNeedUserConfirm (VOID) { return m.Row->Confirm; }

EFI_STATUS EFIAPI
Tpm2HierarchyControl (TPMI_RH_HIERARCHY Auth, TPMS_AUTH_COMMAND *Session, TPMI_RH_HIERARCHY Hierarchy, TPMI_YES_NO State)
{
  assert_true (Auth == TPM_RH_PLATFORM && Session == NULL && Hierarchy == TPM_RH_PLATFORM && State == NO);
  At (&m.Hierarchy);
  return m.Row->Hierarchy;
}

STATIC EFI_STATUS EFIAPI
Capability (EFI_TCG2_PROTOCOL *This, EFI_TCG2_BOOT_SERVICE_CAPABILITY *Cap)
{
  assert_int_equal (Cap->Size, sizeof (*Cap));
  Cap->TPMPresentFlag = !m.Row->Tcg2Absent;
  return EFI_SUCCESS;
}

STATIC EFI_TCG2_PROTOCOL  mTcg2 = { .GetCapability = Capability };

STATIC EFI_STATUS EFIAPI
LocateProtocol (EFI_GUID *Guid, VOID *Registration, VOID **Interface)
{
  if (Guid == &gEdkiiTpm2TransportProtocolGuid) {
    *Interface = &m.Tpm;
    return m.Row->NoTransport ? EFI_NOT_FOUND : EFI_SUCCESS;
  }

  *Interface = (Guid == &gEfiTcg2ProtocolGuid) ? (VOID *)&mTcg2 : (Guid == &gEdkiiVariableLockProtocolGuid) ? (VOID *)&mLock : NULL;
  return (*Interface == NULL) ? EFI_NOT_FOUND : EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
LocateDevicePath (EFI_GUID *Guid, EFI_DEVICE_PATH_PROTOCOL **Path, EFI_HANDLE *Handle)
{
  *Path   = &mSerialConsole.TermType.Header;
  *Handle = (EFI_HANDLE)&m;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
ConnectController (EFI_HANDLE Handle, EFI_HANDLE *Drivers, EFI_DEVICE_PATH_PROTOCOL *Path, BOOLEAN Recursive)
{
  // ConPlatform admits the terminal only if ConOut names it; USB hosts appear at EndOfDxe.
  assert_true (Handle == (EFI_HANDLE)&m && Recursive && m.Vars != 0 && m.EndOfDxe != 0);
  At (&m.Serial);
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
EfiBootManagerUpdateConsoleVariable (CONSOLE_TYPE Type, EFI_DEVICE_PATH_PROTOCOL *Add, EFI_DEVICE_PATH_PROTOCOL *Remove)
{
  if ((Type == ConOut) && (Add == (VOID *)&mSerialConsole)) {
    At (&m.Vars);
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI LocateHandleBuffer (EFI_LOCATE_SEARCH_TYPE Type, EFI_GUID *Guid, VOID *Key, UINTN *Count, EFI_HANDLE **Buffer) { return EFI_NOT_FOUND; }
STATIC EFI_STATUS EFIAPI Stall (UINTN Microseconds) { m.Stall += Microseconds; return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SetAttribute (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute) { m.Mode.Attribute = (INT32)Attribute; return EFI_SUCCESS; }

UINTN EFIAPI
Print (CONST CHAR16 *Format, ...)
{
  CHAR16   Text[256];
  VA_LIST  Marker;

  assert_int_equal (m.Mode.Attribute, EFI_TEXT_ATTR (EFI_LIGHTRED, EFI_BLACK));
  assert_int_equal (m.Warning[0], 0);
  VA_START (Marker, Format);
  UnicodeVSPrint (Text, sizeof (Text), Format, Marker);
  VA_END (Marker);
  return UnicodeStrToAsciiStrS (Text, m.Warning, sizeof (m.Warning)) == RETURN_SUCCESS;
}

EFI_STATUS EFIAPI EfiBootManagerDispatchDeferredImages (VOID) { At (&m.Dispatch); longjmp (m.Stop, 1); }

EFI_STATUS EFIAPI EfiBootManagerRegisterContinueKeyOption (UINT32 Modifier, ...) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerGetBootManagerMenu (EFI_BOOT_MANAGER_LOAD_OPTION *Option) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerAddKeyOptionVariable (EFI_BOOT_MANAGER_KEY_OPTION *Added, UINT16 Number, UINT32 Modifier, ...) { abort (); }
EFI_BOOT_MANAGER_LOAD_OPTION *EFIAPI EfiBootManagerGetLoadOptions (UINTN *Count, EFI_BOOT_MANAGER_LOAD_OPTION_TYPE Type) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerFreeLoadOptions (EFI_BOOT_MANAGER_LOAD_OPTION *Options, UINTN Count) { abort (); }
INTN EFIAPI EfiBootManagerFindLoadOption (CONST EFI_BOOT_MANAGER_LOAD_OPTION *Key, CONST EFI_BOOT_MANAGER_LOAD_OPTION *Array, UINTN Count) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerAddLoadOptionVariable (EFI_BOOT_MANAGER_LOAD_OPTION *Option, UINTN Position) { abort (); }
CHAR16 *EFIAPI ConvertDevicePathToText (CONST EFI_DEVICE_PATH_PROTOCOL *Path, BOOLEAN Display, BOOLEAN Shortcuts) { abort (); }
EFI_DEVICE_PATH_PROTOCOL *EFIAPI DevicePathFromHandle (EFI_HANDLE Handle) { abort (); }
BOOLEAN EFIAPI PostCodeEnabled (VOID) { abort (); }
UINT32 EFIAPI PostCode (POST_CODE_KEY Value) { abort (); }

STATIC VOID
Gate (void **State)
{
  CONST GATE_ROW  *Row = *State;

  ZeroMem (&m, sizeof (m));
  m.Row                             = Row;
  m.Tpm.Revoke                      = Revoke;
  m.Tpm.Failure                     = Row->Failure;
  m.Output.SetAttribute             = SetAttribute;
  m.Output.Mode                     = &m.Mode;
  m.SystemTable.ConOut              = &m.Output;
  m.BootServices.LocateProtocol     = LocateProtocol;
  m.BootServices.LocateDevicePath   = LocateDevicePath;
  m.BootServices.ConnectController  = ConnectController;
  m.BootServices.LocateHandleBuffer = LocateHandleBuffer;
  m.BootServices.Stall              = Stall;
  gBS                               = &m.BootServices;
  gST                               = &m.SystemTable;
  mEndOfDxeSignaled                 = FALSE;
  if (setjmp (m.Stop) == 0) {
    PlatformBootManagerBeforeConsole ();
    fail_msg ("no dispatch");
  }

  assert_true (m.EndOfDxe != 0 && m.EndOfDxe < m.Dispatch && m.Revoke < m.Dispatch && m.Hierarchy < m.Dispatch);
  assert_int_equal (m.Revoke != 0, Row->Warned && !Row->NoTransport);
  // PP and the hierarchy run only on a usable TPM; without a prompt, before EndOfDxe.
  assert_int_equal (m.Pp != 0, !(Row->NoTransport || Row->Failure || Row->Tcg2Absent));
  assert_true (m.Hierarchy == 0 || (m.Pp < m.Hierarchy && (Row->Confirm || m.Hierarchy < m.EndOfDxe)));
  // A prompt: the flags locked before EndOfDxe, the serial console joined before PP.
  assert_int_equal (m.Lock != 0, Row->Confirm);
  assert_true (!Row->Confirm || (m.Lock < m.EndOfDxe && m.Serial < m.Pp));
  // One red warning naming FTPMDxe's recorded failure, the attribute restored, a pause.
  assert_int_equal (m.Warning[0] != 0, Row->Warned);
  assert_int_equal (m.Stall, Row->Warned ? 5000000 : 0);
  assert_true (!Row->Warned || (m.Serial != 0 && m.Serial < m.Dispatch && m.Mode.Attribute == 0));
  assert_true (m.Tpm.Failure == NULL || strstr (m.Warning, m.Tpm.Failure) != NULL);
}

STATIC CONST GATE_ROW  mRows[] = {
  { 0 },
  { .NoTransport = TRUE, .Warned = TRUE },
  { .Failure = "TA open failed", .Warned = TRUE },
  { .Tcg2Absent = TRUE, .Warned = TRUE },
  { .Hierarchy = EFI_DEVICE_ERROR, .Warned = TRUE },
  { .Confirm = TRUE },
  { .Confirm = TRUE, .Hierarchy = EFI_DEVICE_ERROR, .Warned = TRUE },
};

int
main (void)
{
  STATIC HOST_TESTS  Tests;

  HOST_ROWS (&Tests, Gate, NULL, mRows);
  return HOST_RUN (&Tests);
}
