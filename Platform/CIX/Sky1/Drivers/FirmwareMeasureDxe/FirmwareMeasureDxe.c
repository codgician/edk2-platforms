/** @file
  Measure the firmware volumes extracted from the boot firmware into PCR0.

  Sky1 has no PEI phase, so Tcg2Pei never measures the DXE firmware volume,
  and DxeTpm2MeasureBootLib deliberately skips images loaded from firmware
  volumes. Without this driver PCR0 holds only its separator, whatever
  firmware runs.

  PrePi publishes every volume it extracts from the FD as an FV2 HOB. Those
  copies are only read after extraction, so their bytes equal the build's FV
  files and the resulting PCR0 is predictable from the build output. The FD
  itself is not measured: PrePi executes in place from it and keeps writable
  globals there.

  A volume that cannot be measured leaves PCR0 unproven, so the TPM is revoked
  for this boot (EDKII_TPM2_REVOKE_PROTOCOL); without that protocol the boot
  stops.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/HobLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TcgEventLogRecordLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/Tcg2Protocol.h>
#include <Protocol/Tpm2Revoke.h>

/** Emit a measurement decision independently of DEBUG output. **/
STATIC
VOID
FirmwareMeasureStatus (
  IN CONST CHAR8  *Decision,
  IN EFI_STATUS   Status
  )
{
  CHAR8  Line[128];
  UINTN  Length;

  Length = AsciiSPrint (Line, sizeof (Line), "TPM FirmwareMeasure: %a (%r)\r\n", Decision, Status);
  SerialPortWrite ((UINT8 *)Line, Length);
  if ((gST != NULL) && (gST->ConOut != NULL)) {
    Print (L"%a", Line);
  }
}

/**
  Revoke the TPM for this boot because PCR0 lacks the firmware measurement.
  A measurement failure inside Tcg2Dxe has already revoked it; Tcg2 then
  reports the TPM absent. Stop if the platform cannot revoke it.

  @param[in]  Reason  Why PCR0 is unproven.
  @param[in]  Status  The failure that left it unproven.
**/
STATIC
VOID
FirmwareMeasureRevoke (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  )
{
  EFI_STATUS                        RevokeStatus;
  EFI_TCG2_PROTOCOL                 *Tcg2;
  EFI_TCG2_BOOT_SERVICE_CAPABILITY  Capability;
  EDKII_TPM2_REVOKE_PROTOCOL        *Revoke;

  FirmwareMeasureStatus (Reason, Status);
  RevokeStatus = gBS->LocateProtocol (&gEfiTcg2ProtocolGuid, NULL, (VOID **)&Tcg2);
  if (!EFI_ERROR (RevokeStatus)) {
    Capability.Size = (UINT8)sizeof (Capability);
    RevokeStatus    = Tcg2->GetCapability (Tcg2, &Capability);
  }

  if (EFI_ERROR (RevokeStatus) || Capability.TPMPresentFlag) {
    RevokeStatus = gBS->LocateProtocol (&gEdkiiTpm2RevokeProtocolGuid, NULL, (VOID **)&Revoke);
    if (!EFI_ERROR (RevokeStatus)) {
      RevokeStatus = Revoke->RevokeForBoot (Reason, Status);
    }

    if (EFI_ERROR (RevokeStatus)) {
      FirmwareMeasureStatus ("TPM revocation unavailable, stopping", RevokeStatus);
      for (;;) {
        CpuDeadLoop ();
      }
    }
  }

  FirmwareMeasureStatus ("TPM revoked for this boot, continuing", Status);
}

/**
  Extend PCR0 with every extracted firmware volume before BDS signals the
  PCR0 separator at ReadyToBoot. On failure the TPM is revoked for this boot.

  @param[in]  ImageHandle  Image handle of this driver.
  @param[in]  SystemTable  UEFI system table.

  @retval EFI_SUCCESS    Every extracted volume was measured.
  @retval EFI_NOT_FOUND  PrePi published no extracted volume; the TPM is
                         revoked.
  @return                The TCG2 measurement error; the TPM is revoked.
**/
EFI_STATUS
EFIAPI
FirmwareMeasureDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_PEI_HOB_POINTERS  Hob;
  EFI_STATUS            Status;
  UINTN                 Measured;

  Measured = 0;
  for (Hob.Raw = GetFirstHob (EFI_HOB_TYPE_FV2);
       Hob.Raw != NULL;
       Hob.Raw = GetNextHob (EFI_HOB_TYPE_FV2, GET_NEXT_HOB (Hob)))
  {
    Status = MeasureFirmwareBlob (
               0,
               NULL,
               Hob.FirmwareVolume2->BaseAddress,
               Hob.FirmwareVolume2->Length
               );
    if (EFI_ERROR (Status)) {
      FirmwareMeasureRevoke ("firmware volume measurement failed", Status);
      return Status;
    }

    Measured++;
  }

  if (Measured == 0) {
    FirmwareMeasureRevoke ("no extracted firmware volume, PCR0 not extended", EFI_NOT_FOUND);
    return EFI_NOT_FOUND;
  }

  return EFI_SUCCESS;
}
