#/** @file
#
#  Copyright 2022 Cix Technology (Shanghai) Co., Ltd. All Rights Reserved.
#
#**/


#ifndef _FTPM_INIT_PROTOCOL_H_
#define _FTPM_INIT_PROTOCOL_H_

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/PcdLib.h>
#include <Library/Tpm2DeviceLib.h>
#include <Library/OpteeClientApiLib.h>
#include <Library/tee_client_api.h>
#include <Library/Tcg2PhysicalPresenceLib.h>

#include <Protocol/TrEEProtocol.h>

#include <IndustryStandard/Tpm20.h>
#include <IndustryStandard/Tpm2Acpi.h>

#define CIX_FTPM_INIT_PROTOCOL_GUID \
        {0xc999ecfb, 0x43f8, 0xeb6e, { 0x4b, 0x55, 0x10, 0x1a, 0x06, 0x01, 0xa3, 0x55 }}

typedef struct _FTPM_INIT_PROTOCOL FTPM_INIT_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI* GET_FTPM_SESSION) (
  IN FTPM_INIT_PROTOCOL *this,
  OUT TEEC_Context* Context,
  OUT TEEC_Session* Session
  );

typedef
EFI_STATUS
(EFIAPI* FTPM_OPEN_SESSION) (
  IN FTPM_INIT_PROTOCOL *this
  );

typedef
BOOLEAN
(EFIAPI* FTPM_GET_STATUS) (
  IN FTPM_INIT_PROTOCOL *this
  );

/**
  Send a TPM command to the fTPM TA. FTPMDxe owns the only OP-TEE client in
  firmware. Success returns a complete, framed response; errors publish no
  response bytes.
**/
typedef
EFI_STATUS
(EFIAPI* FTPM_SUBMIT_COMMAND) (
  IN FTPM_INIT_PROTOCOL *this,
  IN UINT32             InputSize,
  IN UINT8              *Input,
  IN OUT UINT32         *OutputSize,
  OUT UINT8             *Output
  );

/**
  Why the firmware TPM did not start or was revoked for this boot; see
  FTPM_REPORT_START_FAILURE.
**/
typedef struct {
  EFI_STATUS    ClientStatus;   ///< OP-TEE client initialization.
  UINT32        OpenResult;     ///< TEEC result of the last OpenSession attempt, or, if
                                ///< the session opened but failed FTPMDxe's self-test
                                ///< query, the query's TEEC result or else its TPM code.
  UINT32        OpenOrigin;     ///< TEEC origin of OpenResult.
  UINT32        OpenAttempts;   ///< OpenSession calls; 0 if the client failed.
  CONST CHAR8   *RevokeReason;  ///< Why the TPM was revoked for this boot, or NULL.
} FTPM_START_FAILURE;

/**
  Describe why the firmware TPM failed to start or was revoked. A
  successful call also records, in FtpmStatus and OEMF, that the boot
  manager warned the user.

  @retval EFI_SUCCESS    The TPM failed to start or was revoked; Failure is filled.
  @retval EFI_NOT_FOUND  The TPM session started and is not revoked; Failure is unchanged.
**/
typedef
EFI_STATUS
(EFIAPI* FTPM_REPORT_START_FAILURE) (
  IN  FTPM_INIT_PROTOCOL  *this,
  OUT FTPM_START_FAILURE  *Failure
  );

/**
  Revoke the firmware TPM for the rest of this boot, by every means
  available: the TA refuses every later command and session
  (TA_FTPM_REVOKE), the firmware transport refuses every later command, and
  the session is held through ExitBootServices so that the OS cannot open
  the single-session TA. One-way and idempotent; the first reason is kept.

  @param[in] Reason  Why PCR protection is unproven, for diagnostics.
  @param[in] Status  The failure that left it unproven.

  @retval EFI_SUCCESS  No later TPM command is served in this boot.
**/
typedef
EFI_STATUS
(EFIAPI* FTPM_REVOKE) (
  IN FTPM_INIT_PROTOCOL  *This,
  IN CONST CHAR8         *Reason,
  IN EFI_STATUS          Status
  );

struct _FTPM_INIT_PROTOCOL {
    GET_FTPM_SESSION          GetFTPMSession;
    FTPM_OPEN_SESSION         FTPMOpenSession;
    FTPM_GET_STATUS           GetFTPMStatus;
    FTPM_SUBMIT_COMMAND       SubmitCommand;
    FTPM_REPORT_START_FAILURE ReportStartFailure;
    FTPM_REVOKE               Revoke;
};

extern EFI_GUID  gCixFtpmInitProtocolGuid;
#endif
