/** @file
  Firmware TPM on Sky1: the fTPM TA under OP-TEE behind EDKII_TPM2_TRANSPORT_PROTOCOL,
  which alone decides whether the TPM is usable this boot. The TA is single-instance
  and keep-alive: a session held past ExitBootServices locks the OS out of it.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Guid/EventGroup.h>
#include <IndustryStandard/Tpm20.h>
#include <Library/BaseLib.h>
#include <Library/OpteeTrustedAppGuids.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/Tpm2Transport.h>
#include "Optee.h"

// optee-ftpm-sky1 include/ftpm_ta.h and include/fTPM.h
#define TA_FTPM_SUBMIT_COMMAND  0
#define TA_FTPM_REVOKE          0x80000001
#define TA_FTPM_MAX_RESPONSE    4096

STATIC UINT32   mSession;
STATIC BOOLEAN  mSessionOpen;
STATIC BOOLEAN  mExiting;      ///< Variable services are off limits from BeforeExitBootServices on.
STATIC UINT32   mCommands;
STATIC UINT32   mLastCommand;  ///< Last TPM command answered with a nonzero response code.
STATIC UINT32   mLastResponse;
STATIC UINT32   mTeeResult;    ///< TEE result and origin of the transport failure.
STATIC UINT32   mTeeOrigin;

STATIC EDKII_TPM2_TRANSPORT_PROTOCOL  mTransport;

/** Write the diagnostic record to serial and, before ExitBootServices, to FtpmStatus. */
STATIC
VOID
Report (
  VOID
  )
{
  CHAR8  Line[192];
  UINTN  Length;

  Length = AsciiSPrint (
             Line,
             sizeof (Line),
             "FTPMDxe: failure=\"%a\" commands=%u last-error=0x%x/0x%x tee=0x%x/%u\n",
             (mTransport.Failure == NULL) ? "" : mTransport.Failure,
             mCommands, mLastCommand, mLastResponse, mTeeResult, mTeeOrigin);
  SerialPortWrite ((UINT8 *)Line, Length);
  if (!mExiting) {
    gRT->SetVariable (L"FtpmStatus", &gCixFtpmInitProtocolGuid,
      EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS, Length, Line);
  }
}

STATIC
VOID
EFIAPI
Revoke (
  IN EDKII_TPM2_TRANSPORT_PROTOCOL  *This,
  IN CONST CHAR8                    *Reason
  )
{
  UINT32  Origin;

  if (mTransport.Failure != NULL) {
    return;
  }

  // The client refuses at once if it abandoned an OP-TEE thread.
  mTransport.Failure = Reason;
  if (mSessionOpen) {
    OpteeInvoke (mSession, TA_FTPM_REVOKE, NULL, 0, NULL, NULL, &Origin);
  }

  Report ();
}

STATIC
EFI_STATUS
EFIAPI
Submit (
  IN     EDKII_TPM2_TRANSPORT_PROTOCOL  *This,
  IN     UINT32                         InputSize,
  IN     UINT8                          *Input,
  IN OUT UINT32                         *OutputSize,
  OUT    UINT8                          *Output
  )
{
  UINT32  Result;
  UINT32  Origin;
  UINT32  Code;
  UINT32  Capacity;

  if (mTransport.Failure != NULL) {
    return EFI_DEVICE_ERROR;
  }

  mCommands++;
  // The TA refuses a response buffer larger than its own.
  Capacity    = MIN (*OutputSize, TA_FTPM_MAX_RESPONSE);
  *OutputSize = Capacity;
  Result      = OpteeInvoke (mSession, TA_FTPM_SUBMIT_COMMAND, Input, InputSize, Output, OutputSize, &Origin);
  if ((Result == TEEC_ERROR_SHORT_BUFFER) && (*OutputSize > Capacity)) {
    return EFI_BUFFER_TOO_SMALL;
  }

  // Only DEVICE_ERROR makes Tcg2Dxe treat a failed measurement as a lost TPM.
  if ((Result != TEEC_SUCCESS) || (*OutputSize > Capacity) || (*OutputSize < sizeof (TPM2_RESPONSE_HEADER))) {
    mTeeResult = (Result == TEEC_SUCCESS) ? TEEC_ERROR_BAD_FORMAT : Result;
    mTeeOrigin = Origin;
    Revoke (This, "fTPM transport failed");
    return EFI_DEVICE_ERROR;
  }

  Code = SwapBytes32 (ReadUnaligned32 ((UINT32 *)(Output + OFFSET_OF (TPM2_RESPONSE_HEADER, responseCode))));
  if (Code != TPM_RC_SUCCESS) {
    mLastCommand  = SwapBytes32 (ReadUnaligned32 ((UINT32 *)(Input + OFFSET_OF (TPM2_COMMAND_HEADER, commandCode))));
    mLastResponse = Code;
  }

  return EFI_SUCCESS;
}

STATIC EDKII_TPM2_TRANSPORT_PROTOCOL  mTransport = { Submit, Revoke, NULL };

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  Report ();
}

STATIC
VOID
EFIAPI
OnBeforeExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mExiting = TRUE;
}

/** TPL_CALLBACK: runs after Tcg2Dxe's final measurements at TPL_NOTIFY. */
STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mTransport.Failure == NULL) {
    OpteeCloseSession (mSession);
  }
}

EFI_STATUS
EFIAPI
FtpmDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle;
  EFI_EVENT   Event;
  EFI_STATUS  Status;

  mTeeOrigin = TEEC_ORIGIN_API;
  mTeeResult = EFI_ERROR (OpteeInit ()) ? TEEC_ERROR_COMMUNICATION
               : OpteeOpenSession (&gOpteeFtpmTaGuid, &mSession, &mTeeOrigin);
  mSessionOpen = (mTeeResult == TEEC_SUCCESS);
  if (!mSessionOpen) {
    Revoke (&mTransport, "fTPM session not opened");
  }

  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnBeforeExitBootServices, NULL, &gEfiEventBeforeExitBootServicesGuid, &Event);
  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnExitBootServices, NULL, &gEfiEventExitBootServicesGuid, &Event);
  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &Event);
  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (&Handle, &gEdkiiTpm2TransportProtocolGuid, &mTransport, NULL);
  if (EFI_ERROR (Status)) {
    // Tcg2Dxe will not measure: the OS must not open a TPM with reset PCRs.
    Revoke (&mTransport, "transport not installed");
  }

  // The events above point into this image: never unload it.
  return EFI_SUCCESS;
}
