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
#include "../../../Library/OpteeClientApiLib/OpteeClientDiagnostics.h"

#define TEST_TPM_MAX          0x1000
#define TEST_OPEN_SCRIPT_MAX  4

extern FTPM_INIT_PROTOCOL  *TestProtocol;
extern UINT8               TestResponse[TEST_TPM_MAX];
extern UINTN               TestResponseBytes;
extern UINTN               TestReturnedSize;
extern TEEC_Result         TestInvokeResult;
extern TEEC_Result         TestCloseResult;
extern TEEC_Result         TestOpenResult;
extern EFI_STATUS          TestEventResult;
extern UINTN               TestEventFailCall;
extern BOOLEAN             TestSerialOnly;
extern EFI_STATUS          TestInstallResult;
extern BOOLEAN             TestCloseSawReadinessRevoked;
extern UINT32              TestLastDiagnosticCommands;
extern UINT32              TestLastDiagnosticFailures;
extern UINTN               TestInvocations;
extern UINTN               TestCheckedCloses;
extern UINTN               TestVariableWrites;
extern BOOLEAN             TestAtEbs;
extern BOOLEAN             TestHalted;
extern BOOLEAN             TestCheckZeroResponse;
extern UINT8               *TestCallerOutput;
extern UINT8               *TestSavedCommand;
extern UINT8               *TestSavedResponse;
extern UINTN               TestSavedCommandSize;
extern UINTN               TestSavedResponseSize;
extern CHAR8               TestSerial[4096];
extern UINTN               TestConsoleWrites;
extern EFI_STATUS          TestClientResult;
extern EFI_STATUS          TestReadyEventResult;
extern UINTN               TestClosedEvents;
extern UINTN               TestCapExtends;
extern EFI_STATUS          TestCapResult;
extern TEEC_Result         TestCapDiscoveryResult;
extern BOOLEAN             TestCapMalformedFrame;
extern UINTN               TestCapFailPcr;
extern OPTEE_CLIENT_DIAGNOSTICS  TestClientDiagnostics;
extern EFI_STATUS          TestAcpiLocateResult;
extern EFI_STATUS          TestAcpiInstallResult;
extern BOOLEAN             TestAcpiCopyHidden;
extern UINTN               TestAcpiUninstalls;
extern CHAR8               TestStatusVariable[512];
extern TEEC_Result         TestOpenScript[TEST_OPEN_SCRIPT_MAX];
extern UINT32              TestOpenScriptOrigin[TEST_OPEN_SCRIPT_MAX];
extern UINTN               TestOpenScriptLength;
extern UINTN               TestOpenCalls;
extern UINTN               TestStallCalls;
extern UINTN               TestStalledMicroseconds;
//
// The TA's answer to FTPMDxe's TPM2_GetTestResult probe; vendor-style
// success by default. Probe invocations are counted apart from TestInvocations.
//
extern BOOLEAN             TestSizeAtCapacity;
extern TEEC_Result         TestProbeInvokeResult;
extern UINT32              TestProbeResponseCode;
extern UINT32              TestProbeTestResult;
extern UINT8               TestProbeData[16];
extern UINT16              TestProbeDataSize;
extern UINT16              TestProbeDataSizeSkew;
extern UINTN               TestProbes;
//
// The TA's answer to TA_FTPM_REVOKE, and a revocation requested from a
// notification that interrupts a TPM command.
//
extern TEEC_Result         TestTaRevokeResult;
extern UINT32              TestTaRevokeOrigin;
extern UINTN               TestTaRevokes;
extern BOOLEAN             TestRevokeDuringCommand;

/** The installed OEMF text after OS-side checks, or NULL if absent. **/
CONST CHAR8 *
TestAcpiStatusText (
  VOID
  );

BOOLEAN
TestPrivateReady (
  VOID
  );

VOID
TestReset (
  VOID
  );

EFI_STATUS
TestStart (
  VOID
  );

VOID
TestBeforeExitBootServices (
  VOID
  );

VOID
TestExitBootServices (
  VOID
  );

VOID
TestReadyToBoot (
  VOID
  );

BOOLEAN
TestSessionStillOpen (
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
