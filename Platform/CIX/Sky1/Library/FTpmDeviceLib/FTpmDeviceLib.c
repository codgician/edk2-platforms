/** @file
  Tpm2DeviceLib over EDKII_TPM2_TRANSPORT_PROTOCOL, produced by FTPMDxe.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/Tpm2DeviceLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Tpm2Transport.h>

STATIC EDKII_TPM2_TRANSPORT_PROTOCOL  *mTransport;

STATIC
EDKII_TPM2_TRANSPORT_PROTOCOL *
GetTransport (
  VOID
  )
{
  if (mTransport == NULL) {
    gBS->LocateProtocol (&gEdkiiTpm2TransportProtocolGuid, NULL, (VOID **)&mTransport);
  }

  return mTransport;
}

EFI_STATUS
EFIAPI
Tpm2SubmitCommand (
  IN UINT32      InputParameterBlockSize,
  IN UINT8       *InputParameterBlock,
  IN OUT UINT32  *OutputParameterBlockSize,
  IN UINT8       *OutputParameterBlock
  )
{
  EDKII_TPM2_TRANSPORT_PROTOCOL  *Transport;

  Transport = GetTransport ();
  if (Transport == NULL) {
    return EFI_NOT_FOUND;
  }

  return Transport->Submit (
                      Transport,
                      InputParameterBlockSize,
                      InputParameterBlock,
                      OutputParameterBlockSize,
                      OutputParameterBlock
                      );
}

/**
  @retval EFI_SUCCESS       The TPM is usable.
  @retval EFI_NOT_FOUND     No transport was published.
  @retval EFI_DEVICE_ERROR  The transport failed or was revoked.
**/
EFI_STATUS
EFIAPI
Tpm2RequestUseTpm (
  VOID
  )
{
  EDKII_TPM2_TRANSPORT_PROTOCOL  *Transport;

  Transport = GetTransport ();
  if (Transport == NULL) {
    return EFI_NOT_FOUND;
  }

  return (Transport->Failure == NULL) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

EFI_STATUS
EFIAPI
Tpm2RegisterTpm2DeviceLib (
  IN TPM2_DEVICE_INTERFACE  *Tpm2Device
  )
{
  // Only Tpm2DeviceLibRouter registers devices; this platform links the transport directly.
  return EFI_UNSUPPORTED;
}
