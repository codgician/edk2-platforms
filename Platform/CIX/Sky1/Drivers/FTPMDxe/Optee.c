/** @file
  OP-TEE SMC client over the reserved shared memory OP-TEE reports.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Pi/PiFirmwareFile.h>
#include <Library/ArmMmuLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include "Optee.h"

#define OPTEE_SMC_RETURN_FROM_RPC            0x32000003
#define OPTEE_SMC_CALL_WITH_ARG              0x32000004
#define OPTEE_SMC_GET_SHM_CONFIG             0xB2000007
#define OPTEE_SMC_EXCHANGE_CAPABILITIES      0xB2000009
#define OPTEE_SMC_SEC_CAP_HAVE_RESERVED_SHM  BIT0
#define OPTEE_SMC_SHM_CACHED                 1
#define OPTEE_SMC_RETURN_OK                  0
#define OPTEE_SMC_RETURN_UNKNOWN_FUNCTION    0xFFFFFFFF
#define OPTEE_SMC_RPC_PREFIX                 0xFFFF0000
#define OPTEE_SMC_RPC_ALLOC                  0
#define OPTEE_SMC_RPC_FREE                   2
#define OPTEE_SMC_RPC_FOREIGN_INTR           4
#define OPTEE_SMC_RPC_CMD                    5
#define OPTEE_CALL_TIMEOUT_NS                60000000000ULL  // wall clock, not an RPC count: TCG is slow
#define ABANDONED                            "FTPMDxe: OP-TEE thread abandoned\r\n"
#define OPTEE_MSG_ATTR_VALUE_INPUT  0x1
#define OPTEE_MSG_ATTR_TMEM_INPUT   0x9
#define OPTEE_MSG_ATTR_TMEM_OUTPUT  0xA
#define OPTEE_MSG_ATTR_TMEM_INOUT   0xB
#define OPTEE_MSG_ATTR_META         BIT8
#define OPTEE_MSG_CMD_OPEN_SESSION  0
#define OPTEE_MSG_CMD_INVOKE        1
#define OPTEE_MSG_CMD_CLOSE         2
#define OPTEE_RPC_CMD_LOAD_TA       0
#define OPTEE_RPC_CMD_FS            2
#define OPTEE_RPC_CMD_SHM_ALLOC     6
#define OPTEE_RPC_CMD_SHM_FREE      7

STATIC UINT8    *mShm;
STATIC UINTN    mPages;
STATIC UINTN    *mRun;   ///< Per page: page count of the allocation holding it, or 0.
STATIC BOOLEAN  mBroken; ///< A secure thread was abandoned: never call OP-TEE again.

/** Allocate zeroed, page-aligned shared memory; its address is also its cookie. */
STATIC
VOID *
ShmAlloc (
  IN UINT64  Size
  )
{
  UINTN  Pages;
  UINTN  Start;
  UINTN  Index;

  Pages = MAX (EFI_SIZE_TO_PAGES ((UINTN)Size), 1);
  for (Start = 0; Start + Pages <= mPages; Start += Index + 1) {
    for (Index = 0; Index < Pages && mRun[Start + Index] == 0; Index++) {
    }

    if (Index == Pages) {
      for (Index = 0; Index < Pages; Index++) {
        mRun[Start + Index] = Pages;
      }

      return ZeroMem (mShm + Start * EFI_PAGE_SIZE, Pages * EFI_PAGE_SIZE);
    }
  }

  return NULL;
}

STATIC
VOID
ShmFree (
  IN UINT64  Address
  )
{
  UINTN  Page;

  Page = (UINTN)(Address - (UINTN)mShm) / EFI_PAGE_SIZE;
  ZeroMem (&mRun[Page], mRun[Page] * sizeof (*mRun));
}

/** GUID <-> TEE UUID octets; the conversion is its own inverse. */
STATIC
VOID
SwapUuid (
  OUT EFI_GUID        *To,
  IN  CONST EFI_GUID  *From
  )
{
  To->Data1 = SwapBytes32 (From->Data1);
  To->Data2 = SwapBytes16 (From->Data2);
  To->Data3 = SwapBytes16 (From->Data3);
  CopyMem (To->Data4, From->Data4, sizeof (To->Data4));
}

STATIC
VOID
SetTmem (
  OUT OPTEE_MSG_PARAM  *Param,
  IN  UINT64           Attr,
  IN  VOID             *Buffer,
  IN  UINT64           Size
  )
{
  Param->Attr          = Attr;
  Param->U.Tmem.BufPtr = (UINTN)Buffer;
  Param->U.Tmem.ShmRef = (UINTN)Buffer;
  Param->U.Tmem.Size   = Size;
}

/** LOAD_TA: TAs ship as RAW sections of FV files named by their UUID. */
STATIC
UINT32
LoadTa (
  IN OUT OPTEE_MSG_ARG  *Arg
  )
{
  EFI_GUID  Uuid;
  VOID      *Image;
  UINTN     Size;

  SwapUuid (&Uuid, (EFI_GUID *)&Arg->Params[0].U.Value);
  if (EFI_ERROR (GetSectionFromAnyFv (&Uuid, EFI_SECTION_RAW, 0, &Image, &Size))) {
    return TEEC_ERROR_ITEM_NOT_FOUND;
  }

  // A NULL buffer asks for the size.
  if (Arg->Params[1].U.Tmem.BufPtr != 0) {
    CopyMem ((VOID *)(UINTN)Arg->Params[1].U.Tmem.BufPtr, Image, Size);
  }

  Arg->Params[1].U.Tmem.Size = Size;
  FreePool (Image);
  return TEEC_SUCCESS;
}

STATIC
VOID
RpcCmd (
  IN OUT OPTEE_MSG_ARG  *Arg
  )
{
  VOID  *Buffer;

  switch (Arg->Cmd) {
    case OPTEE_RPC_CMD_LOAD_TA:
      Arg->Ret = LoadTa (Arg);
      break;
    case OPTEE_RPC_CMD_FS:
      Arg->Ret = OpteeFsRpc (Arg);
      break;
    case OPTEE_RPC_CMD_SHM_ALLOC:
      Buffer   = ShmAlloc (Arg->Params[0].U.Value.B);
      Arg->Ret = (Buffer == NULL) ? TEEC_ERROR_OUT_OF_MEMORY : TEEC_SUCCESS;
      SetTmem (&Arg->Params[0], OPTEE_MSG_ATTR_TMEM_OUTPUT, Buffer, Arg->Params[0].U.Value.B);
      break;
    case OPTEE_RPC_CMD_SHM_FREE:
      ShmFree (Arg->Params[0].U.Value.B);
      Arg->Ret = TEEC_SUCCESS;
      break;
    default:
      Arg->Ret = TEEC_ERROR_NOT_SUPPORTED;
      break;
  }
}

/** Serve one RPC. a3-a7 are the thread's resume state and stay as returned. */
STATIC
BOOLEAN
Rpc (
  IN OUT ARM_SMC_ARGS  *Smc
  )
{
  UINT64  Address;

  Address = ((UINT64)(UINT32)Smc->Arg1 << 32) | (UINT32)Smc->Arg2;
  switch (Smc->Arg0 & 0xFFFF) {
    case OPTEE_SMC_RPC_ALLOC:
      Address    = (UINTN)ShmAlloc (Smc->Arg1);
      Smc->Arg1  = (UINTN)(Address >> 32);
      Smc->Arg2  = (UINT32)Address;
      Smc->Arg4  = Smc->Arg1;
      Smc->Arg5  = Smc->Arg2;
      return TRUE;
    case OPTEE_SMC_RPC_FREE:
      ShmFree (Address);
      return TRUE;
    case OPTEE_SMC_RPC_FOREIGN_INTR:
      // Pending normal-world interrupts are taken on return from the SMC.
      return TRUE;
    case OPTEE_SMC_RPC_CMD:
      RpcCmd ((OPTEE_MSG_ARG *)(UINTN)Address);
      return TRUE;
    default:
      return FALSE;
  }
}

/** Run Arg in OP-TEE. Returns Arg's TEE result, or COMMUNICATION from the transport. */
STATIC
UINT32
Call (
  IN OUT OPTEE_MSG_ARG  *Arg,
  OUT    UINT32         *Origin
  )
{
  ARM_SMC_ARGS  Smc;
  UINT64        Deadline;

  *Origin = TEEC_ORIGIN_COMMS;
  if (mBroken) {
    return TEEC_ERROR_COMMUNICATION;
  }

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = OPTEE_SMC_CALL_WITH_ARG;
  Smc.Arg1 = (UINTN)((UINT64)(UINTN)Arg >> 32);
  Smc.Arg2 = (UINT32)(UINTN)Arg;
  Deadline = GetTimeInNanoSecond (GetPerformanceCounter ()) + OPTEE_CALL_TIMEOUT_NS;
  while (GetTimeInNanoSecond (GetPerformanceCounter ()) < Deadline) {
    ArmCallSmc (&Smc);
    if (((Smc.Arg0 & OPTEE_SMC_RPC_PREFIX) != OPTEE_SMC_RPC_PREFIX) ||
        (Smc.Arg0 == OPTEE_SMC_RETURN_UNKNOWN_FUNCTION))
    {
      if (Smc.Arg0 != OPTEE_SMC_RETURN_OK) {
        return TEEC_ERROR_COMMUNICATION;
      }

      *Origin = Arg->RetOrigin;
      return Arg->Ret;
    }

    if (!Rpc (&Smc)) {
      break;
    }

    Smc.Arg0 = OPTEE_SMC_RETURN_FROM_RPC;
  }

  mBroken = TRUE;
  SerialPortWrite ((UINT8 *)ABANDONED, sizeof (ABANDONED) - 1);
  return TEEC_ERROR_COMMUNICATION;
}

EFI_STATUS
OpteeInit (
  VOID
  )
{
  ARM_SMC_ARGS  Smc;
  EFI_STATUS    Status;

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = OPTEE_SMC_EXCHANGE_CAPABILITIES;
  ArmCallSmc (&Smc);
  if ((Smc.Arg0 != OPTEE_SMC_RETURN_OK) || ((Smc.Arg1 & OPTEE_SMC_SEC_CAP_HAVE_RESERVED_SHM) == 0)) {
    return EFI_UNSUPPORTED;
  }

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = OPTEE_SMC_GET_SHM_CONFIG;
  ArmCallSmc (&Smc);
  if (Smc.Arg0 != OPTEE_SMC_RETURN_OK) {
    return EFI_UNSUPPORTED;
  }

  Status = ArmSetMemoryAttributes (Smc.Arg1, Smc.Arg2, (Smc.Arg3 == OPTEE_SMC_SHM_CACHED) ? EFI_MEMORY_WB : EFI_MEMORY_UC, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mRun = AllocateZeroPool (EFI_SIZE_TO_PAGES (Smc.Arg2) * sizeof (*mRun));
  if (mRun == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  mShm   = (UINT8 *)(UINTN)Smc.Arg1;
  mPages = EFI_SIZE_TO_PAGES (Smc.Arg2);
  return EFI_SUCCESS;
}

UINT32
OpteeOpenSession (
  IN  CONST EFI_GUID  *Uuid,
  OUT UINT32          *Session,
  OUT UINT32          *Origin
  )
{
  OPTEE_MSG_ARG  *Arg;
  UINT32         Result;

  *Origin = TEEC_ORIGIN_API;
  Arg     = ShmAlloc (EFI_PAGE_SIZE);
  if (Arg == NULL) {
    return TEEC_ERROR_OUT_OF_MEMORY;
  }

  Arg->Cmd = OPTEE_MSG_CMD_OPEN_SESSION;

  // Meta parameters: the TA UUID, then the client identity (public login: zero).
  Arg->NumParams      = 2;
  Arg->Params[0].Attr = OPTEE_MSG_ATTR_VALUE_INPUT | OPTEE_MSG_ATTR_META;
  Arg->Params[1].Attr = OPTEE_MSG_ATTR_VALUE_INPUT | OPTEE_MSG_ATTR_META;
  SwapUuid ((EFI_GUID *)&Arg->Params[0].U.Value, Uuid);
  Result   = Call (Arg, Origin);
  *Session = Arg->Session;
  ShmFree ((UINTN)Arg);
  return Result;
}

UINT32
OpteeInvoke (
  IN     UINT32      Session,
  IN     UINT32      Func,
  IN     CONST VOID  *In      OPTIONAL,
  IN     UINT32      InSize,
  OUT    VOID        *Out     OPTIONAL,
  IN OUT UINT32      *OutSize OPTIONAL,
  OUT    UINT32      *Origin
  )
{
  OPTEE_MSG_ARG  *Arg;
  UINT8          *Buffer;
  UINT32         Capacity;
  UINT32         Result;

  *Origin  = TEEC_ORIGIN_API;
  Capacity = (Out == NULL) ? 0 : *OutSize;
  Arg      = ShmAlloc (EFI_PAGE_SIZE + InSize + Capacity);
  if (Arg == NULL) {
    return TEEC_ERROR_OUT_OF_MEMORY;
  }

  Buffer         = (UINT8 *)Arg + EFI_PAGE_SIZE;
  Arg->Cmd       = OPTEE_MSG_CMD_INVOKE;
  Arg->Session   = Session;
  Arg->Func      = Func;
  Arg->NumParams = 2;
  if (In != NULL) {
    CopyMem (Buffer, In, InSize);
    SetTmem (&Arg->Params[0], OPTEE_MSG_ATTR_TMEM_INPUT, Buffer, InSize);
  }

  if (Out != NULL) {
    SetTmem (&Arg->Params[1], OPTEE_MSG_ATTR_TMEM_INOUT, Buffer + InSize, Capacity);
  }

  Result = Call (Arg, Origin);
  if ((Out != NULL) && ((Result == TEEC_SUCCESS) || (Result == TEEC_ERROR_SHORT_BUFFER))) {
    *OutSize = (UINT32)Arg->Params[1].U.Tmem.Size;
    if (Result == TEEC_SUCCESS) {
      CopyMem (Out, Buffer + InSize, MIN (*OutSize, Capacity));
    }
  }

  ShmFree ((UINTN)Arg);
  return Result;
}

UINT32
OpteeCloseSession (
  IN UINT32  Session
  )
{
  OPTEE_MSG_ARG  *Arg;
  UINT32         Origin;
  UINT32         Result;

  Arg = ShmAlloc (EFI_PAGE_SIZE);
  if (Arg == NULL) {
    return TEEC_ERROR_OUT_OF_MEMORY;
  }

  Arg->Cmd     = OPTEE_MSG_CMD_CLOSE;
  Arg->Session = Session;
  Result = Call (Arg, &Origin);
  ShmFree ((UINTN)Arg);
  return Result;
}
