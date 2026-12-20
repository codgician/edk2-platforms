/** @file
  Scripted external services for the real FTPMDxe translation unit.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef FTPM_DRIVER_HARNESS_H_
#define FTPM_DRIVER_HARNESS_H_

#include <Uefi.h>
#include <PiDxe.h>
#include <Guid/EventGroup.h>
#include <Library/tee_client_api.h>
#include <Library/BaseMemoryLib.h>
#include <Protocol/FTPMInitProtocol.h>
#include <Protocol/Tpm2Revoke.h>
#include "../../../Library/OpteeClientApiLib/OpteeClientDiagnostics.h"

#define TEST_TPM_MAX          0x1000
#define TEST_OPEN_SCRIPT_MAX  4

/** The driver's environment: scripted inputs first, then what it observed. **/
typedef struct {
  //
  // OP-TEE and the TA. OpenScript, if set, answers one OpenSession attempt
  // each; otherwise every open returns OpenResult from the TA. Response,
  // ResponseBytes and ReturnedSize answer TPM commands; an upstream
  // optee_ftpm TA (SizeAtCapacity) leaves the response memref size alone.
  //
  EFI_STATUS                  ClientResult;
  TEEC_Result                 OpenResult;
  TEEC_Result                 OpenScript[TEST_OPEN_SCRIPT_MAX];
  UINT32                      OpenOrigins[TEST_OPEN_SCRIPT_MAX];
  UINTN                       OpenScriptLength;
  TEEC_Result                 InvokeResult;
  UINT8                       Response[TEST_TPM_MAX];
  UINTN                       ResponseBytes;
  UINTN                       ReturnedSize;
  BOOLEAN                     SizeAtCapacity;
  BOOLEAN                     RevokeDuringCommand;
  TEEC_Result                 CloseResult;
  TEEC_Result                 TaRevokeResult;
  UINT32                      TaRevokeOrigin;
  OPTEE_CLIENT_DIAGNOSTICS    ClientDiagnostics;
  //
  // The TA's answer to the TPM2_GetTestResult probe: vendor-style success
  // by default.
  //
  TEEC_Result                 ProbeInvokeResult;
  UINT32                      ProbeResponseCode;
  UINT32                      ProbeTestResult;
  UINT8                       ProbeData[16];
  UINT16                      ProbeDataSize;
  UINT16                      ProbeDataSizeSkew;
  //
  // DXE services.
  //
  EFI_STATUS                  EventResult;
  UINTN                       EventFailCall;  ///< 0: every registration.
  BOOLEAN                     NoPool;         ///< DXE Core cannot allocate events.
  EFI_STATUS                  SignalResult;
  EFI_STATUS                  ReadyEventResult;
  EFI_STATUS                  InstallResult;
  EFI_STATUS                  AcpiLocateResult;
  EFI_STATUS                  AcpiInstallResult;
  BOOLEAN                     AcpiCopyHidden;
  //
  // Observations.
  //
  FTPM_INIT_PROTOCOL          *Protocol;
  EDKII_TPM2_REVOKE_PROTOCOL  *Revoke;
  UINT8                       *CallerOutput;  ///< Must never be the TA's buffer.
  UINT8                       *SavedResponse; ///< The TA's response buffer.
  UINTN                       OpenCalls;
  UINTN                       StallCalls;
  UINTN                       StalledMicroseconds;
  UINTN                       Probes;
  UINTN                       Invocations;    ///< TPM commands, probe excluded.
  UINTN                       TaRevokes;      ///< Revocations that reached the TA.
  UINTN                       CheckedCloses;
  BOOLEAN                     CloseSawRevokedReadiness;
  UINTN                       ClosedEvents;
  UINTN                       EventCalls;
  UINTN                       RevokedSignals;
  UINTN                       SignalSawPublished; ///< TestPublished () at the signal.
  UINTN                       VariableWrites;
  UINTN                       ConsoleWrites;
  UINTN                       AcpiUninstalls;
  BOOLEAN                     SerialOnly;
  BOOLEAN                     AtEbs;
  CHAR8                       Serial[4096];
  CHAR8                       StatusVariable[512];
} TEST_MOCK;

extern TEST_MOCK  Mock;

/** Fresh mocks and driver globals, as the image loader leaves them. **/
VOID
TestReset (
  VOID
  );

EFI_STATUS
TestStart (
  VOID
  );

VOID
TestReadyToBoot (
  VOID
  );

/** DXE Core signals this group once, on the first ExitBootServices call. **/
VOID
TestBeforeExitBootServices (
  VOID
  );

VOID
TestExitBootServices (
  VOID
  );

BOOLEAN
TestSessionStillOpen (
  VOID
  );

/** Grows with every console, variable, serial or TA-revoke publication. **/
UINTN
TestPublished (
  VOID
  );

/** The transport accepts commands; also for an unpublished protocol. **/
BOOLEAN
TestUsable (
  VOID
  );

/** The installed OEMF text after the OS-side checks, or NULL if absent. **/
CONST CHAR8 *
TestAcpiStatusText (
  VOID
  );

/** OEMF's revision, announcing the appended fields. **/
UINT8
TestAcpiStatusRevision (
  VOID
  );

VOID
TestHeader (
  UINT8   *Buffer,
  UINT16  Tag,
  UINT32  Size
  );

VOID
TestRequire (
  BOOLEAN  Condition
  );

#endif
