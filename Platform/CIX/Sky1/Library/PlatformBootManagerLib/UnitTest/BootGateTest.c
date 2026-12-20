/** @file
  The TPM boot gate in the real platform BDS hook, up to the first dispatch
  of code outside the firmware volumes: one row per TPM state, checked for
  the gate's ordering constraints and outcome.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdlib.h>
#include <string.h>
#include "HostRows.h"
#include <PiDxe.h>
extern EFI_GUID  gPlatformSetupVariableGuid;
extern EFI_GUID  gCixFastBootAppGuid;
extern EFI_GUID  gBootDiscoveryPolicyMgrFormsetGuid;
extern EFI_GUID  gCixFarmEnableFlagGuid;
extern EFI_GUID  gCixExitConsoleCallBackGuid;
extern EFI_GUID  gCixAndroidLoaderGuid;
extern EFI_GUID  gCixLinuxBootSelectGuid;
extern EFI_GUID  gUefiShellFileGuid;
extern EFI_GUID  gCixAbselectGuid;
// Platform policy read by the gate: FixedPcdGetBool (PcdFTPMSupport) and
// PcdGetPtr (PcdTpmInstanceGuid); see BootGatePcd.h.
BOOLEAN   TestFtpmSupport;
EFI_GUID  TestTpmInstance;
#include <Protocol/Tcg2Protocol.h>
#include <Protocol/SerialIo.h>
#include <Library/TpmPlatformHierarchyLib.h>
#include "../PlatformBm.c"
#include <Library/SerialPortLib.h>

EFI_BOOT_SERVICES     *gBS;
EFI_RUNTIME_SERVICES  *gRT;
EFI_SYSTEM_TABLE      *gST;
#define GUID(Name, Id)  EFI_GUID Name = { Id, 0, 0, { 0 } }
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

#define SERIAL_HANDLE  ((EFI_HANDLE)(UINTN)1)
#define GOP_HANDLE     ((EFI_HANDLE)(UINTN)3)
#define USB_HANDLE     ((EFI_HANDLE)(UINTN)4)
#define RED            EFI_TEXT_ATTR (EFI_LIGHTRED, EFI_BLACK)
#define NORMAL         EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK)

/** One TPM state, and what the gate must make of it. **/
typedef struct {
  BOOLEAN               NoFtpm;          ///< A build without the fTPM.
  EFI_GUID              *Instance;       ///< PcdTpmInstanceGuid; NULL: TPM 2.0.
  EFI_STATUS            Tcg2Locate;      ///< EFI_NOT_FOUND: no Tcg2.
  EFI_STATUS            Tcg2Capability;
  BOOLEAN               Tcg2Absent;      ///< Tcg2 reports no TPM.
  BOOLEAN               Confirm;         ///< A PP request needs confirmation.
  EFI_STATUS            Hierarchy;
  EFI_STATUS            UseTpm;          ///< The fTPM transport.
  EFI_STATUS            FtpmLocate;
  EFI_STATUS            Report;          ///< FTPMDxe's start-failure record.
  FTPM_START_FAILURE    Failure;
  EFI_STATUS            RevokeLocate;
  EFI_STATUS            Revoke;
  EFI_STATUS            Serial;          ///< Locating the serial port.
  BOOLEAN               SerialPartial;   ///< Only a prefix of its path matched.
  //
  // Outcome.
  //
  BOOLEAN               Stopped;
  BOOLEAN               Pp;              ///< PP and hierarchy protection ran.
  BOOLEAN               Revoked;
  BOOLEAN               Warned;
  CONST CHAR8           *Detail;         ///< The warning names this, if set.
} GATE_ROW;

//
// Ordinals of the gate's observable steps; 0 if a step did not happen.
//
STATIC struct {
  CONST GATE_ROW                     *Row;
  jmp_buf                            Stop;
  BOOLEAN                            Stopped;
  UINTN                              Step;
  UINTN                              EndOfDxe, Pp, Hierarchy, Revoke, Warning, Restore, Pause, Dispatch;
  UINTN                              Vars, SerialTerminal, Gop, Usb;
  UINTN                              SerialVars, GopVars, UsbVars; ///< Paths registered at each connect.
  UINTN                              EndOfDxeCount, RevokeCount, ReportCount, PpCount, RedCount;
  UINTN                              StallMicroseconds;
  CONST CHAR8                        *RevokeReason;
  FTPM_START_FAILURE                 Failure;
  EFI_STATUS                         Report;
  CONSOLE_TYPE                       VarType[16];
  VOID                               *VarPath[16];
  UINTN                              VarCount;
  CHAR8                              Serial[4096];
  CHAR8                              Console[4096];
  CHAR8                              SerialRed[4096]; ///< What each sink received while red.
  CHAR8                              ConsoleRed[4096];
  EFI_SIMPLE_TEXT_OUTPUT_MODE        Mode;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL     Input;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL    Output;
  EFI_BOOT_SERVICES                  BootServices;
  EFI_SYSTEM_TABLE                   SystemTable;
} m;

STATIC NON_DISCOVERABLE_DEVICE   mUsbHost = { .Type = &gEdkiiNonDiscoverableXhciDeviceGuid };
STATIC EFI_DEVICE_PATH_PROTOCOL  mGopPath = {
  END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
};

STATIC VOID
At (
  UINTN  *Step
  )
{
  if (*Step == 0) {
    *Step = ++m.Step;
  }
}

VOID EFIAPI
CpuDeadLoop (
  VOID
  )
{
  m.Stopped = TRUE;
  longjmp (m.Stop, 1);
}

EFI_STATUS EFIAPI
EfiEventGroupSignal (
  CONST EFI_GUID  *Guid
  )
{
  assert_ptr_equal (Guid, &gEfiEndOfDxeEventGroupGuid);
  At (&m.EndOfDxe);
  m.EndOfDxeCount++;
  return EFI_SUCCESS;
}

/** FTPMDxe's EDKII_TPM2_REVOKE_PROTOCOL: the first reason is the one reported. **/
STATIC EFI_STATUS EFIAPI
RevokeForBoot (
  CONST CHAR8  *Reason,
  EFI_STATUS   Status
  )
{
  assert_true (EFI_ERROR (Status));
  // FTPMDxe reports the reason; an empty one names nothing.
  assert_true (Reason != NULL && Reason[0] != 0);
  At (&m.Revoke);
  m.RevokeCount++;
  if (!EFI_ERROR (m.Row->Revoke) && (m.Failure.RevokeReason == NULL)) {
    m.Failure.RevokeReason = Reason;
    m.Report               = EFI_SUCCESS;
  }

  m.RevokeReason = m.Failure.RevokeReason;
  return m.Row->Revoke;
}

STATIC EDKII_TPM2_REVOKE_PROTOCOL  mRevoke = { RevokeForBoot };

VOID EFIAPI
Tcg2PhysicalPresenceLibProcessRequest (
  TPM2B_AUTH  *Auth
  )
{
  assert_null (Auth);
  // A prompt reaches every console through the splitter.
  assert_ptr_equal (gST->ConIn, &m.Input);
  assert_ptr_equal (gST->ConOut, &m.Output);
  At (&m.Pp);
  m.PpCount++;
}

BOOLEAN EFIAPI
Tcg2PhysicalPresenceLibNeedUserConfirm (
  VOID
  )
{
  return m.Row->Confirm;
}

EFI_STATUS EFIAPI
ConfigureTpmPlatformHierarchy (
  VOID
  )
{
  At (&m.Hierarchy);
  return m.Row->Hierarchy;
}

EFI_STATUS EFIAPI
Tpm2RequestUseTpm (
  VOID
  )
{
  return m.Row->UseTpm;
}

STATIC EFI_STATUS EFIAPI
Capability (
  EFI_TCG2_PROTOCOL                 *This,
  EFI_TCG2_BOOT_SERVICE_CAPABILITY  *Cap
  )
{
  Cap->TPMPresentFlag = !m.Row->Tcg2Absent;
  return m.Row->Tcg2Capability;
}

STATIC EFI_TCG2_PROTOCOL  mTcg2 = { .GetCapability = Capability };

STATIC EFI_STATUS EFIAPI
ReportStartFailure (
  FTPM_INIT_PROTOCOL  *This,
  FTPM_START_FAILURE  *Failure
  )
{
  m.ReportCount++;
  if (!EFI_ERROR (m.Report)) {
    *Failure = m.Failure;
  }

  return m.Report;
}

STATIC FTPM_INIT_PROTOCOL  mFtpm = { .ReportStartFailure = ReportStartFailure };

STATIC EFI_STATUS EFIAPI
Stall (
  UINTN  Microseconds
  )
{
  At (&m.Pause);
  m.StallMicroseconds += Microseconds;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
SetAttribute (
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  UINTN                            Attribute
  )
{
  if (Attribute == RED) {
    m.RedCount++;
  } else if (m.Warning != 0) {
    At (&m.Restore);
  }

  m.Mode.Attribute = (INT32)Attribute;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
LocateProtocol (
  EFI_GUID  *Guid,
  VOID      *Registration,
  VOID      **Interface
  )
{
  assert_null (Registration);
  if (Guid == &gEfiTcg2ProtocolGuid) {
    *Interface = &mTcg2;
    return m.Row->Tcg2Locate;
  }

  if (Guid == &gCixFtpmInitProtocolGuid) {
    *Interface = &mFtpm;
    return m.Row->FtpmLocate;
  }

  if (Guid == &gEdkiiTpm2RevokeProtocolGuid) {
    *Interface = &mRevoke;
    return m.Row->RevokeLocate;
  }

  assert_ptr_equal (Guid, &gPlatformBootManagerProtocolGuid);
  return EFI_NOT_FOUND;
}

STATIC EFI_STATUS EFIAPI
LocateDevicePath (
  EFI_GUID                  *Guid,
  EFI_DEVICE_PATH_PROTOCOL  **Path,
  EFI_HANDLE                *Handle
  )
{
  assert_ptr_equal (Guid, &gEfiSerialIoProtocolGuid);
  assert_ptr_equal (*Path, &mSerialConsole);
  assert_memory_equal (&mSerialConsole.TermType.Guid, &gEfiTtyTermGuid, sizeof (EFI_GUID));
  if (EFI_ERROR (m.Row->Serial)) {
    return m.Row->Serial;
  }

  *Path   = m.Row->SerialPartial ? &mSerialConsole.Uart.Header : &mSerialConsole.TermType.Header;
  *Handle = SERIAL_HANDLE;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
HandleProtocol (
  EFI_HANDLE  Handle,
  EFI_GUID    *Guid,
  VOID        **Interface
  )
{
  assert_ptr_equal (Handle, USB_HANDLE);
  assert_ptr_equal (Guid, &gEdkiiNonDiscoverableDeviceProtocolGuid);
  *Interface = &mUsbHost;
  return EFI_SUCCESS;
}

/** A console joins: ConPlatform admits it only if its path is registered now. **/
STATIC VOID
Connected (
  UINTN  *Step,
  UINTN  *Vars
  )
{
  if (*Step == 0) {
    At (Step);
    *Vars = m.VarCount;
  }
}

STATIC EFI_STATUS EFIAPI
ConnectController (
  EFI_HANDLE                Handle,
  EFI_HANDLE                *Drivers,
  EFI_DEVICE_PATH_PROTOCOL  *Path,
  BOOLEAN                   Recursive
  )
{
  assert_null (Drivers);
  if (Handle == SERIAL_HANDLE) {
    // Recursion lets ConPlatform and ConSplitter adopt the terminal child.
    assert_ptr_equal (Path, &mSerialConsole.TermType.Header);
    assert_true (Recursive);
    Connected (&m.SerialTerminal, &m.SerialVars);
    return EFI_SUCCESS;
  }

  assert_null (Path);
  assert_false (Recursive);
  if (Handle == GOP_HANDLE) {
    Connected (&m.Gop, &m.GopVars);
  } else {
    Connected (&m.Usb, &m.UsbVars);
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
LocateHandleBuffer (
  EFI_LOCATE_SEARCH_TYPE  Type,
  EFI_GUID                *Guid,
  VOID                    *Key,
  UINTN                   *Count,
  EFI_HANDLE              **Buffer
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
    assert_int_equal (m.EndOfDxeCount, 1);
    **Buffer = USB_HANDLE;
  }

  *Count = 1;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
FreeBuffer (
  VOID  *Buffer
  )
{
  free (Buffer);
  return EFI_SUCCESS;
}

STATIC VOID
Append (
  CHAR8        *Text,
  CONST CHAR8  *Bytes,
  UINTN        Size
  )
{
  UINTN  Used = strlen (Text);

  assert_true (Used + Size < sizeof (m.Serial));
  memcpy (Text + Used, Bytes, Size);
  Text[Used + Size] = 0;
}

/** A sink received Bytes; the warning is what it received while red. **/
STATIC VOID
Receive (
  CHAR8        *All,
  CHAR8        *Red,
  CONST CHAR8  *Bytes,
  UINTN        Size
  )
{
  Append (All, Bytes, Size);
  if ((m.Mode.Attribute == RED) && (Size != 0)) {
    At (&m.Warning);
    Append (Red, Bytes, Size);
  }
}

UINTN EFIAPI
SerialPortWrite (
  UINT8  *Buffer,
  UINTN  Size
  )
{
  Receive (m.Serial, m.SerialRed, (CONST CHAR8 *)Buffer, Size);
  return Size;
}

STATIC EFI_STATUS EFIAPI
OutputString (
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  CHAR16                           *Text
  )
{
  CHAR8  Ch;

  for ( ; *Text != 0; Text++) {
    Ch = (CHAR8)*Text;
    Receive (m.Console, m.ConsoleRed, &Ch, 1);
  }

  return EFI_SUCCESS;
}

/* The first dispatch of code outside the trust set: deferred images. */
EFI_STATUS EFIAPI
EfiBootManagerDispatchDeferredImages (
  VOID
  )
{
  At (&m.Dispatch);
  longjmp (m.Stop, 1);
}

EFI_STATUS EFIAPI
EfiBootManagerUpdateConsoleVariable (
  CONSOLE_TYPE              Type,
  EFI_DEVICE_PATH_PROTOCOL  *Add,
  EFI_DEVICE_PATH_PROTOCOL  *Remove
  )
{
  assert_null (Remove);
  assert_true (m.VarCount < ARRAY_SIZE (m.VarType));
  At (&m.Vars);
  m.VarType[m.VarCount]   = Type;
  m.VarPath[m.VarCount++] = Add;
  return EFI_SUCCESS;
}

UINTN EFIAPI Print (CONST CHAR16 *Format, ...) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerRegisterContinueKeyOption (UINT32 Modifier, ...) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerGetBootManagerMenu (EFI_BOOT_MANAGER_LOAD_OPTION *Option) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerAddKeyOptionVariable (EFI_BOOT_MANAGER_KEY_OPTION *Added, UINT16 Number, UINT32 Modifier, ...) { abort (); }
EFI_BOOT_MANAGER_LOAD_OPTION *EFIAPI EfiBootManagerGetLoadOptions (UINTN *Count, EFI_BOOT_MANAGER_LOAD_OPTION_TYPE Type) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerFreeLoadOptions (EFI_BOOT_MANAGER_LOAD_OPTION *Options, UINTN Count) { abort (); }
INTN EFIAPI EfiBootManagerFindLoadOption (CONST EFI_BOOT_MANAGER_LOAD_OPTION *Key, CONST EFI_BOOT_MANAGER_LOAD_OPTION *Array, UINTN Count) { abort (); }
EFI_STATUS EFIAPI EfiBootManagerAddLoadOptionVariable (EFI_BOOT_MANAGER_LOAD_OPTION *Option, UINTN Position) { abort (); }
CHAR16 *EFIAPI ConvertDevicePathToText (CONST EFI_DEVICE_PATH_PROTOCOL *Path, BOOLEAN Display, BOOLEAN Shortcuts) { return NULL; }
EFI_DEVICE_PATH_PROTOCOL *EFIAPI DevicePathFromHandle (EFI_HANDLE Handle) { return (Handle == GOP_HANDLE) ? &mGopPath : NULL; }
BOOLEAN EFIAPI PostCodeEnabled (VOID) { abort (); }
UINT32 EFIAPI PostCode (POST_CODE_KEY Value) { abort (); }

/** Path was among the first Count console-variable updates. **/
STATIC BOOLEAN
Registered (
  CONSOLE_TYPE  Type,
  VOID          *Path,
  UINTN         Count
  )
{
  for (UINTN Index = 0; Index < Count; Index++) {
    if ((m.VarType[Index] == Type) && (m.VarPath[Index] == Path)) {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  Every built-in console joined the splitter before the step at Before:
  serial, GOP and the USB hosts EndOfDxe registered were connected, each with
  its built-in paths already registered, so ConPlatform admits it.
**/
STATIC VOID
AssertConsolesBefore (
  UINTN  Before
  )
{
  BOOLEAN  Serial   = !EFI_ERROR (m.Row->Serial) && !m.Row->SerialPartial;
  UINTN    AtSerial = Serial ? m.SerialVars : m.VarCount;

  assert_true (Registered (ConIn, &mSerialConsole, AtSerial));
  assert_true (Registered (ConOut, &mSerialConsole, AtSerial));
  assert_true (Registered (ErrOut, &mSerialConsole, AtSerial));
  assert_true (Registered (ConOut, &mGopPath, m.GopVars));
  assert_true (Registered (ErrOut, &mGopPath, m.GopVars));
  assert_true (Registered (ConIn, &mUsbKeyboard, m.UsbVars));
  // A partial match must not start TerminalDxe on another serial device.
  assert_int_equal (m.SerialTerminal != 0, Serial);
  assert_true (m.SerialTerminal < Before && m.Gop < Before && m.Usb < Before);
}

STATIC VOID
Gate (
  void  **State
  )
{
  CONST GATE_ROW  *Row = *State;

  ZeroMem (&m, sizeof (m));
  m.Row     = Row;
  m.Report  = Row->Report;
  m.Failure = Row->Failure;
  TestFtpmSupport = !Row->NoFtpm;
  ZeroMem (&TestTpmInstance, sizeof (TestTpmInstance));
  if (Row->Instance != NULL) {
    CopyGuid (&TestTpmInstance, Row->Instance);
  }

  mEndOfDxeSignaled                 = FALSE;
  m.Mode.Attribute                  = NORMAL;
  m.Output.OutputString             = OutputString;
  m.Output.SetAttribute             = SetAttribute;
  m.Output.Mode                     = &m.Mode;
  m.SystemTable.ConIn               = &m.Input;
  m.SystemTable.ConOut              = &m.Output;
  m.BootServices.LocateProtocol     = LocateProtocol;
  m.BootServices.LocateDevicePath   = LocateDevicePath;
  m.BootServices.HandleProtocol     = HandleProtocol;
  m.BootServices.ConnectController  = ConnectController;
  m.BootServices.LocateHandleBuffer = LocateHandleBuffer;
  m.BootServices.FreePool           = FreeBuffer;
  m.BootServices.Stall              = Stall;
  gBS                               = &m.BootServices;
  gST                               = &m.SystemTable;
  if (setjmp (m.Stop) == 0) {
    PlatformBootManagerBeforeConsole ();
    fail_msg ("no dispatch");
  }

  // Every decision reaches the serial port and every console alike.
  assert_string_equal (m.Console, m.Serial);
  assert_int_equal (m.Stopped, Row->Stopped);
  assert_int_equal (m.RevokeCount, (Row->Revoked || (Row->Stopped && !EFI_ERROR (Row->RevokeLocate))) ? 1 : 0);
  if (Row->Stopped) {
    // A TPM that cannot be revoked stops before any console or option runs.
    assert_int_equal (m.EndOfDxeCount, 0);
    assert_int_equal (m.Dispatch, 0);
    assert_int_equal (m.Warning, 0);
    return;
  }

  // Exactly one EndOfDxe, before the dispatch boundary.
  assert_int_equal (m.EndOfDxeCount, 1);
  assert_true (m.EndOfDxe < m.Dispatch);

  // A pending request is confirmed on every console; otherwise the
  // hierarchy is locked before EndOfDxe and before any console joins.
  assert_int_equal (m.PpCount, Row->Pp);
  assert_int_equal (m.Hierarchy != 0, Row->Pp);
  if (Row->Pp) {
    assert_true (m.Pp < m.Hierarchy && m.Hierarchy < m.Dispatch);
    if (Row->Confirm) {
      AssertConsolesBefore (m.Pp);
    } else {
      assert_true (m.Hierarchy < m.EndOfDxe);
      assert_true (m.Vars == 0 || m.Hierarchy < m.Vars);
    }
  }

  // A failed TPM is revoked before the warning and before any option runs,
  // and before any console joins unless a prompt needed them.
  if (Row->Revoked) {
    assert_true (m.Revoke < m.Warning && m.Revoke < m.Dispatch);
    assert_true (Row->Confirm || m.Revoke < m.EndOfDxe);
  }

  // The warning: written in red, then the attribute restored and a pause to
  // read it, all before the dispatch boundary.
  assert_int_equal (m.Warning != 0, Row->Warned);
  if (!Row->Warned) {
    assert_int_equal (m.StallMicroseconds, 0);
    assert_int_equal (m.ReportCount, 0);
    return;
  }

  AssertConsolesBefore (m.Warning);
  assert_int_equal (m.RedCount, 1);
  assert_true (m.Warning < m.Restore && m.Restore < m.Pause && m.Pause < m.Dispatch);
  assert_int_equal (m.Mode.Attribute, NORMAL);
  assert_true (m.StallMicroseconds >= 1000000);
  // Every local console shows, in red, the warning and its cause: the
  // revocation reason, or else the start failure or missing status.
  assert_true (Row->Detail != NULL || m.RevokeReason != NULL);
  CONST CHAR8  *Red[] = { m.SerialRed, m.ConsoleRed };

  for (UINTN Sink = 0; Sink < ARRAY_SIZE (Red); Sink++) {
    assert_non_null (strstr (Red[Sink], "*** WARNING: the firmware TPM failed"));
    assert_non_null (strstr (Red[Sink], "This boot is NOT measured"));
    assert_true (Row->Detail == NULL || strstr (Red[Sink], Row->Detail) != NULL);
    assert_true (m.RevokeReason == NULL || (m.RevokeReason[0] != 0 && strstr (Red[Sink], m.RevokeReason) != NULL));
  }
}

#define HEALTHY     .Report = EFI_NOT_FOUND
#define CONFIGURED  .Tcg2Locate = EFI_NOT_FOUND, .UseTpm = EFI_DEVICE_ERROR
#define TA_DIED     .Failure = { EFI_SUCCESS, TEEC_ERROR_TARGET_DEAD, TEEC_ORIGIN_TEE, 3 }
#define REVOKED     .Revoked = TRUE, .Warned = TRUE
#define LOCK_FAILED .Hierarchy = EFI_DEVICE_ERROR, .Detail = "revoked for this boot: hierarchy protection failed"

STATIC CONST GATE_ROW  mRows[] = {
  // A healthy TPM: PP and the lock, nothing to warn about.
  { HEALTHY, .Pp = TRUE },
  // Hierarchy protection fails, as it does for a TPM FTPMDxe stopped serving.
  { HEALTHY, LOCK_FAILED, .Pp = TRUE, REVOKED },
  // FTPMDxe revoked first: the warning names its reason.
  { .Failure = { .RevokeReason = "measurement failed" }, .Hierarchy = EFI_DEVICE_ERROR, .Pp = TRUE, REVOKED,
    .Detail = "measurement failed" },
  // Without a revocable TPM, a failed one stops.
  { HEALTHY, .Hierarchy = EFI_DEVICE_ERROR, .RevokeLocate = EFI_NOT_FOUND, .Pp = TRUE, .Stopped = TRUE },
  { HEALTHY, .Hierarchy = EFI_DEVICE_ERROR, .Revoke = EFI_UNSUPPORTED, .Pp = TRUE, .Stopped = TRUE },
  // A pending request joins every console first; a TPM failing the lock
  // after it still revokes and warns.
  { HEALTHY, .Confirm = TRUE, .Pp = TRUE },
  { HEALTHY, .Confirm = TRUE, LOCK_FAILED, .Pp = TRUE, REVOKED },
  { HEALTHY, .Confirm = TRUE, .Serial = EFI_NOT_FOUND, .Pp = TRUE },
  { HEALTHY, .Confirm = TRUE, .SerialPartial = TRUE, .Pp = TRUE },
  // Tcg2 is installed but cannot be queried.
  { HEALTHY, .Tcg2Locate = EFI_DEVICE_ERROR, REVOKED },
  { HEALTHY, .Tcg2Capability = EFI_DEVICE_ERROR, REVOKED },
  // A discrete-TPM build without a chip: absent from the start.
  { HEALTHY, .NoFtpm = TRUE, .Tcg2Locate = EFI_NOT_FOUND },
  { HEALTHY, .NoFtpm = TRUE, .Tcg2Absent = TRUE },
  // Deselecting the TPM 2.0 instance is intentional, even with a failed fTPM.
  { CONFIGURED, TA_DIED, .Instance = &gEfiTpmDeviceInstanceNoneGuid },
  { CONFIGURED, TA_DIED, .Instance = &gEfiTpmDeviceInstanceTpm12Guid },
  // The configured fTPM failed to start: warn and continue, nothing to revoke.
  { CONFIGURED, TA_DIED, .Warned = TRUE, .Detail = "0xFFFF3024" },
  { CONFIGURED, .Failure = { EFI_UNSUPPORTED }, .Warned = TRUE, .Detail = "Unsupported" },
  { CONFIGURED, .FtpmLocate = EFI_NOT_FOUND, .RevokeLocate = EFI_NOT_FOUND, .Warned = TRUE,
    .Detail = "published no status (Not Found)" },
  // A usable transport is a detected TPM, whether Tcg2 is missing or reports none.
  { .Tcg2Locate = EFI_NOT_FOUND, .Failure = { EFI_SUCCESS, TEEC_SUCCESS }, REVOKED },
  { .Tcg2Absent = TRUE, .Failure = { EFI_SUCCESS, TEEC_SUCCESS }, REVOKED },
  // Tcg2Dxe revoked the TPM and reports it absent: warn with its reason,
  // leave pending PP requests and the hierarchy alone, never revoke again.
  { .Tcg2Absent = TRUE, .Confirm = TRUE, .UseTpm = EFI_DEVICE_ERROR,
    .Failure = { .RevokeReason = "measurement failed" }, .Warned = TRUE, .Detail = "measurement failed" },
};

int
main (
  void
  )
{
  STATIC HOST_TESTS  Tests;

  HOST_ROWS (&Tests, Gate, NULL, mRows);
  return HOST_RUN (&Tests);
}
