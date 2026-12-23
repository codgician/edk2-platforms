/** @file
  Volatile REE FS, the tee-supplicant service OP-TEE uses at TA load for its
  TA database and TA version check ("/dirf.db" plus one file per object).
  The fTPM NV lives in secure NOR, not here. A descriptor is a file index.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include "Optee.h"

#define FS_FILES  8

typedef struct {
  CHAR8    Name[16];  ///< Empty for a free slot.
  UINT8    *Data;
  UINTN    Size;
} FS_FILE;

STATIC FS_FILE  mFiles[FS_FILES];

STATIC
FS_FILE *
Find (
  IN CONST CHAR8  *Name
  )
{
  UINTN  Index;

  for (Index = 0; Index < FS_FILES; Index++) {
    if (AsciiStrCmp (mFiles[Index].Name, Name) == 0) {
      return &mFiles[Index];
    }
  }

  return NULL;
}

/** Bytes past the old size read as zero. */
STATIC
UINT32
Resize (
  IN OUT FS_FILE  *File,
  IN     UINT64   Size
  )
{
  UINT8  *Data;

  Data = ReallocatePool (File->Size, (UINTN)Size, File->Data);
  if (Data == NULL) {
    return TEEC_ERROR_OUT_OF_MEMORY;
  }

  File->Data = Data;
  File->Size = (UINTN)Size;
  return TEEC_SUCCESS;
}

UINT32
OpteeFsRpc (
  IN OUT OPTEE_MSG_ARG  *Arg
  )
{
  OPTEE_MSG_PARAM  *Param;
  FS_FILE          *File;
  CHAR8            *Buffer;
  UINT64           Offset;

  Param  = Arg->Params;
  File   = &mFiles[Param[0].U.Value.B];
  Offset = Param[0].U.Value.C;
  Buffer = (CHAR8 *)(UINTN)Param[1].U.Tmem.BufPtr;
  switch (Param[0].U.Value.A) {
    case OPTEE_RPC_FS_OPEN:
    case OPTEE_RPC_FS_CREATE:
      File = Find (Buffer);
      if ((File == NULL) && (Param[0].U.Value.A == OPTEE_RPC_FS_OPEN)) {
        return TEEC_ERROR_ITEM_NOT_FOUND;
      }

      if (File == NULL) {
        File = Find ("");
        if (File == NULL) {
          return TEEC_ERROR_OUT_OF_MEMORY;
        }

        AsciiStrCpyS (File->Name, sizeof (File->Name), Buffer);
      }

      // CREATE truncates an existing file, as tee-supplicant's O_TRUNC.
      Param[2].U.Value.A = File - mFiles;
      return (Param[0].U.Value.A == OPTEE_RPC_FS_CREATE) ? Resize (File, 0) : TEEC_SUCCESS;
    case OPTEE_RPC_FS_CLOSE:
      return TEEC_SUCCESS;
    case OPTEE_RPC_FS_READ:
      Param[1].U.Tmem.Size = (Offset < File->Size) ? MIN (Param[1].U.Tmem.Size, File->Size - Offset) : 0;
      if (Param[1].U.Tmem.Size != 0) {
        CopyMem (Buffer, File->Data + Offset, (UINTN)Param[1].U.Tmem.Size);
      }

      return TEEC_SUCCESS;
    case OPTEE_RPC_FS_WRITE:
      if ((Offset + Param[1].U.Tmem.Size > File->Size) &&
          (Resize (File, Offset + Param[1].U.Tmem.Size) != TEEC_SUCCESS))
      {
        return TEEC_ERROR_OUT_OF_MEMORY;
      }

      CopyMem (File->Data + Offset, Buffer, (UINTN)Param[1].U.Tmem.Size);
      return TEEC_SUCCESS;
    case OPTEE_RPC_FS_TRUNCATE:
      return Resize (File, Offset);
    case OPTEE_RPC_FS_REMOVE:
      File = Find (Buffer);
      if (File == NULL) {
        return TEEC_ERROR_ITEM_NOT_FOUND;
      }

      if (File->Data != NULL) {
        FreePool (File->Data);
      }

      ZeroMem (File, sizeof (*File));
      return TEEC_SUCCESS;
    default:
      return TEEC_ERROR_NOT_SUPPORTED;
  }
}
