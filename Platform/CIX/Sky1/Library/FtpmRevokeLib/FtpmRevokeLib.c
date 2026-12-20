/** @file
  Tpm2RevokeLib for the Sky1 firmware TPM: FTPMDxe revokes its TA session
  for the rest of this boot; see FTPM_INIT_PROTOCOL.Revoke.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/Tpm2RevokeLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/FTPMInitProtocol.h>

/**
  Revoke the fTPM for the rest of this boot.

  Callers reach this only after a TPM command failed, so FTPMDxe published
  its protocol: it is the only firmware transport to the TA.

  @retval EFI_SUCCESS  FTPMDxe revoked the TPM; no later command is served.
  @return              No fTPM protocol: nothing can be revoked.
**/
EFI_STATUS
EFIAPI
Tpm2RevokeForBoot (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  )
{
  FTPM_INIT_PROTOCOL  *Ftpm;
  EFI_STATUS          LocateStatus;

  LocateStatus = gBS->LocateProtocol (&gCixFtpmInitProtocolGuid, NULL, (VOID **)&Ftpm);
  if (EFI_ERROR (LocateStatus)) {
    return LocateStatus;
  }

  return Ftpm->Revoke (Ftpm, Reason, Status);
}
