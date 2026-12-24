/** @file
  Measure the firmware volumes extracted from the boot firmware into PCR0.

  Sky1 has no PEI phase, so Tcg2Pei never measures the DXE firmware volume,
  and DxeTpm2MeasureBootLib skips images loaded from firmware volumes. PrePi
  publishes every volume it extracts from the FD as an FV2 HOB; those copies
  equal the build's FV files, so PCR0 is predictable from the build output.
  A failed measurement is Tcg2Dxe's to handle.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>
#include <Library/HobLib.h>
#include <Library/TcgEventLogRecordLib.h>

EFI_STATUS
EFIAPI
FirmwareMeasureDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_PEI_HOB_POINTERS  Hob;
  EFI_STATUS            Status;

  for (Hob.Raw = GetFirstHob (EFI_HOB_TYPE_FV2);
       Hob.Raw != NULL;
       Hob.Raw = GetNextHob (EFI_HOB_TYPE_FV2, GET_NEXT_HOB (Hob)))
  {
    Status = MeasureFirmwareBlob (0, NULL, Hob.FirmwareVolume2->BaseAddress, Hob.FirmwareVolume2->Length);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}
