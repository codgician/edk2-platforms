/** @file

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>

#include <Library/DebugLib.h>
#include <Library/RngLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MailBoxLib.h>

/** Replaces the binary TrngLib, which reports success without random bytes on some failures. **/
STATIC
EFI_STATUS
GenerateRandomNumbers (
  OUT UINT8  *Rand,
  IN  UINTN  Size
  )
{
  MBOX_TRNG_PARAMETER  Params;
  MBOX_TRNG_RESPONSE   Response;
  EFI_STATUS           Status;

  // MboxGetTrng can succeed without writing Response; ErrCode tells.
  ZeroMem (&Response, sizeof (Response));
  Response.ErrCode = MAX_UINT32;
  Params.TrngLen   = (UINT32)Size;
  Status           = MboxGetTrng (&Params, &Response);
  if (EFI_ERROR (Status) || (Response.ErrCode != 0) || (Response.TrngLen < Size)) {
    return EFI_DEVICE_ERROR;
  }

  CopyMem (Rand, Response.Trng, Size);
  return EFI_SUCCESS;
}

/**
  Generates a 16-bit random number.

  if Rand is NULL, then ASSERT().

  @param[out] Rand     Buffer pointer to store the 16-bit random value.

  @retval TRUE         Random number generated successfully.
  @retval FALSE        Failed to generate the random number.

**/
BOOLEAN
EFIAPI
GetRandomNumber16 (
  OUT UINT16  *Rand
  )
{
  EFI_STATUS  Status;

  ASSERT (Rand != NULL);
  if (Rand == NULL) {
    return FALSE;
  }

  Status = GenerateRandomNumbers ((UINT8 *)Rand, sizeof (UINT16));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return TRUE;
}

/**
  Generates a 32-bit random number.

  if Rand is NULL, then ASSERT().

  @param[out] Rand     Buffer pointer to store the 32-bit random value.

  @retval TRUE         Random number generated successfully.
  @retval FALSE        Failed to generate the random number.

**/
BOOLEAN
EFIAPI
GetRandomNumber32 (
  OUT UINT32  *Rand
  )
{
  EFI_STATUS  Status;

  ASSERT (Rand != NULL);
  if (Rand == NULL) {
    return FALSE;
  }

  Status = GenerateRandomNumbers ((UINT8 *)Rand, sizeof (UINT32));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return TRUE;
}

/**
  Generates a 64-bit random number.

  if Rand is NULL, then ASSERT().

  @param[out] Rand     Buffer pointer to store the 64-bit random value.

  @retval TRUE         Random number generated successfully.
  @retval FALSE        Failed to generate the random number.

**/
BOOLEAN
EFIAPI
GetRandomNumber64 (
  OUT UINT64  *Rand
  )
{
  EFI_STATUS  Status;

  ASSERT (Rand != NULL);
  if (Rand == NULL) {
    return FALSE;
  }

  Status = GenerateRandomNumbers ((UINT8 *)Rand, sizeof (UINT64));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return TRUE;
}

/**
  Generates a 128-bit random number.

  if Rand is NULL, then ASSERT().

  @param[out] Rand     Buffer pointer to store the 128-bit random value.

  @retval TRUE         Random number generated successfully.
  @retval FALSE        Failed to generate the random number.

**/
BOOLEAN
EFIAPI
GetRandomNumber128 (
  OUT UINT64  *Rand
  )
{
  EFI_STATUS  Status;

  ASSERT (Rand != NULL);
  if (Rand == NULL) {
    return FALSE;
  }

  Status = GenerateRandomNumbers ((UINT8 *)Rand, 2 * sizeof (UINT64));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return TRUE;
}
