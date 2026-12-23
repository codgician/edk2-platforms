/** @file
  Host test of FTPMDxe's own decisions against a scripted OP-TEE: Submit,
  Revoke and ExitBootServices state, and the REE FS operations OP-TEE uses.
  One case per process (argv[1]), so every case starts from fresh statics.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <PiDxe.h>
#include <Library/ArmMmuLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/DxeServicesLib.h>
#include "HostSupport.h"

EFI_GUID  gCixFtpmInitProtocolGuid;
#include "../FTPMDxe.c"
#include "../Optee.c"
#include "../OpteeFs.c"

EFI_GUID  gOpteeFtpmTaGuid;
EFI_GUID  gEdkiiTpm2TransportProtocolGuid;
EFI_GUID  gEfiEventBeforeExitBootServicesGuid;
EFI_GUID  gEfiEventExitBootServicesGuid;

STATIC UINT8   mPool[16 * EFI_PAGE_SIZE] __attribute__ ((aligned (EFI_PAGE_SIZE)));
STATIC UINT32  mOpenResult;     // TEE result of OpenSession
STATIC UINT32  mInvokeResult;   // TEE result of SUBMIT
STATIC UINT32  mResponseCode;   // TPM response code of a successful SUBMIT
STATIC UINT64  mReplySize = 10; // Response size the TA reports
STATIC UINTN   mForeign;        // FOREIGN_INTR RPCs before the next call proceeds
STATIC UINT64  mClock;          // ns; each FOREIGN_INTR takes a 10 ms timer tick
STATIC UINTN   mSmcs, mSubmits, mTaRevokes, mCloses, mInstalls, mVariables, mSerialLines;
STATIC CHAR8   mVariable[256];

VOID
ArmCallSmc (
  IN OUT ARM_SMC_ARGS  *Args
  )
{
  OPTEE_MSG_ARG  *Arg;
  UINT8          *Rsp;

  mSmcs++;
  Arg = (OPTEE_MSG_ARG *)(UINTN)(((UINT64)Args->Arg1 << 32) | (UINT32)Args->Arg2);
  if (Args->Arg0 == 0xB2000009) {
    Args->Arg0 = 0;
    Args->Arg1 = 1;                                  // HAVE_RESERVED_SHM
  } else if (Args->Arg0 == 0xB2000007) {
    Args->Arg0 = 0;
    Args->Arg1 = (UINTN)mPool;
    Args->Arg2 = sizeof (mPool);
    Args->Arg3 = 1;
  } else if (mForeign != 0) {
    mForeign--;
    mClock    += 10000000;
    Args->Arg0 = 0xFFFF0004;
  } else {
    assert (Args->Arg0 == 0x32000004 || Args->Arg0 == 0x32000003);  // call, or resume (a1/a2 kept)
    Args->Arg0     = 0;
    Arg->Ret       = TEEC_SUCCESS;
    Arg->RetOrigin = TEEC_ORIGIN_TRUSTED_APP;
    if (Arg->Cmd == 0) {
      Arg->Session = 7;
      Arg->Ret     = mOpenResult;
    } else if (Arg->Cmd == 2) {
      assert (Arg->Session == 7);
      mCloses++;
    } else if (Arg->Func == TA_FTPM_REVOKE) {
      mTaRevokes++;
    } else {
      mSubmits++;
      Arg->Ret = mInvokeResult;
      Rsp      = (UINT8 *)(UINTN)Arg->Params[1].U.Tmem.BufPtr;
      Rsp[0]   = 0x80;
      Rsp[1]   = 0x01;
      WriteUnaligned32 ((UINT32 *)(Rsp + 2), SwapBytes32 (10));
      WriteUnaligned32 ((UINT32 *)(Rsp + 6), SwapBytes32 (mResponseCode));
      Arg->Params[1].U.Tmem.Size = mReplySize;
    }
  }
}

EFI_STATUS
ArmSetMemoryAttributes (
  IN EFI_PHYSICAL_ADDRESS  BaseAddress,
  IN UINT64                Length,
  IN UINT64                Attributes,
  IN UINT64                AttributeMask
  )
{
  assert (BaseAddress == (UINTN)mPool && Attributes == EFI_MEMORY_WB);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GetSectionFromAnyFv (
  IN  CONST EFI_GUID    *NameGuid,
  IN  EFI_SECTION_TYPE  SectionType,
  IN  UINTN             SectionInstance,
  OUT VOID              **Buffer,
  OUT UINTN             *Size
  )
{
  return EFI_NOT_FOUND;
}

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  mSerialLines++;
  return NumberOfBytes;
}

UINT64
EFIAPI
GetPerformanceCounter (
  VOID
  )
{
  return mClock;
}

UINT64
EFIAPI
GetTimeInNanoSecond (
  IN UINT64  Ticks
  )
{
  return Ticks;
}

STATIC
EFI_STATUS
EFIAPI
SetVariable (
  IN CHAR16    *Name,
  IN EFI_GUID  *Guid,
  IN UINT32    Attributes,
  IN UINTN     Size,
  IN VOID      *Data
  )
{
  assert (Size < sizeof (mVariable));
  memcpy (mVariable, Data, Size);
  mVariable[Size] = 0;
  mVariables++;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
CreateEventEx (
  IN UINT32 Type, IN EFI_TPL Tpl, IN EFI_EVENT_NOTIFY Notify, IN CONST VOID *Context,
  IN CONST EFI_GUID *Group, OUT EFI_EVENT *Event
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Install (
  IN OUT EFI_HANDLE  *Handle,
  ...
  )
{
  mInstalls++;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
EfiCreateEventReadyToBootEx (
  IN EFI_TPL Tpl, IN EFI_EVENT_NOTIFY Notify, IN VOID *Context, OUT EFI_EVENT *Event
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_RUNTIME_SERVICES  mRt = { .SetVariable = SetVariable };
STATIC EFI_BOOT_SERVICES     mBs = { .CreateEventEx = CreateEventEx, .InstallMultipleProtocolInterfaces = Install };
EFI_RUNTIME_SERVICES         *gRT = &mRt;
EFI_BOOT_SERVICES            *gBS = &mBs;

/** TPM2_PCR_Extend header; the fake TA answers every command with a bare header. */
STATIC
EFI_STATUS
SubmitExtend (
  VOID
  )
{
  UINT8   Command[10] = { 0x80, 0x02, 0, 0, 0, 10, 0, 0, 0x01, 0x82 };
  UINT8   Response[64];
  UINT32  Size = sizeof (Response);

  return mTransport.Submit (&mTransport, sizeof (Command), Command, &Size, Response);
}

STATIC
VOID
ExitBootServices (
  VOID
  )
{
  OnBeforeExitBootServices (NULL, NULL);
  OnExitBootServices (NULL, NULL);
}

STATIC
UINT32
Fs (
  IN     UINT64  Op,
  IN     UINT64  Fd,
  IN     UINT64  Offset,
  IN OUT VOID    *Buffer,
  IN OUT UINT64  *Size
  )
{
  UINT64         Storage[16] = { 0 };
  OPTEE_MSG_ARG  *Arg        = (OPTEE_MSG_ARG *)Storage;
  UINT32         Result;

  Arg->Params[0].U.Value.A      = Op;
  Arg->Params[0].U.Value.B      = Fd;
  Arg->Params[0].U.Value.C      = Offset;
  Arg->Params[1].U.Tmem.BufPtr  = (UINTN)Buffer;
  Arg->Params[1].U.Tmem.Size    = *Size;
  Result                        = OpteeFsRpc (Arg);
  *Size                         = (Op == OPTEE_RPC_FS_READ) ? Arg->Params[1].U.Tmem.Size : Arg->Params[2].U.Value.A;
  return Result;
}

STATIC
VOID
ReeFs (
  VOID
  )
{
  INTN    Live = HostLivePoolAllocations ();
  UINT64  Dir, Obj, N;
  UINT8   Data[8];

  N = 0;
  assert (Fs (OPTEE_RPC_FS_OPEN, 0, 0, "/dirf.db", &N) == TEEC_ERROR_ITEM_NOT_FOUND);
  assert (Fs (OPTEE_RPC_FS_CREATE, 0, 0, "/dirf.db", &Dir) == TEEC_SUCCESS);
  assert (Fs (OPTEE_RPC_FS_CREATE, 0, 0, "/0", &Obj) == TEEC_SUCCESS && Obj != Dir);
  N = 3;
  assert (Fs (OPTEE_RPC_FS_WRITE, Dir, 4, "abc", &N) == TEEC_SUCCESS);
  assert (Fs (OPTEE_RPC_FS_CLOSE, Dir, 0, NULL, &N) == TEEC_SUCCESS);
  assert (Fs (OPTEE_RPC_FS_OPEN, 0, 0, "/dirf.db", &N) == TEEC_SUCCESS && N == Dir);
  N = sizeof (Data);
  assert (Fs (OPTEE_RPC_FS_READ, Dir, 0, Data, &N) == TEEC_SUCCESS && N == 7);
  assert (memcmp (Data, "\0\0\0\0abc", 7) == 0);    // the gap reads as zero
  N = sizeof (Data);
  assert (Fs (OPTEE_RPC_FS_READ, Dir, 9, Data, &N) == TEEC_SUCCESS && N == 0);
  N = 0;
  assert (Fs (OPTEE_RPC_FS_TRUNCATE, Dir, 5, NULL, &N) == TEEC_SUCCESS);
  N = sizeof (Data);
  assert (Fs (OPTEE_RPC_FS_READ, Dir, 0, Data, &N) == TEEC_SUCCESS && N == 5 && Data[4] == 'a');
  assert (Fs (OPTEE_RPC_FS_CREATE, 0, 0, "/dirf.db", &N) == TEEC_SUCCESS && N == Dir);
  N = sizeof (Data);
  assert (Fs (OPTEE_RPC_FS_READ, Dir, 0, Data, &N) == TEEC_SUCCESS && N == 0);   // CREATE truncates
  assert (Fs (OPTEE_RPC_FS_REMOVE, 0, 0, "/0", &N) == TEEC_SUCCESS);
  assert (Fs (OPTEE_RPC_FS_REMOVE, 0, 0, "/0", &N) == TEEC_ERROR_ITEM_NOT_FOUND);
  assert (Fs (OPTEE_RPC_FS_OPEN, 0, 0, "/0", &N) == TEEC_ERROR_ITEM_NOT_FOUND);
  assert (Fs (OPTEE_RPC_FS_REMOVE, 0, 0, "/dirf.db", &N) == TEEC_SUCCESS);
  assert (HostLivePoolAllocations () == Live);
}

int
main (
  int   Argc,
  char  **Argv
  )
{
  assert (Argc == 2);
  if (strcmp (Argv[1], "ree-fs") == 0) {
    ReeFs ();
    return 0;
  }

  mOpenResult = strcmp (Argv[1], "no-session") == 0 ? TEEC_ERROR_TARGET_DEAD : TEEC_SUCCESS;
  FtpmDxeEntryPoint (NULL, NULL);
  assert (mInstalls == 1);
  if (strcmp (Argv[1], "no-session") == 0) {
    // The protocol is still installed, refusing every command.
    assert (mTransport.Failure != NULL && mVariables == 1 && strstr (mVariable, "tee=0xFFFF3024/4"));
    assert (SubmitExtend () == EFI_DEVICE_ERROR && mSubmits == 0 && mTaRevokes == 0);
  } else if (strcmp (Argv[1], "transport") == 0) {
    mInvokeResult = TEEC_ERROR_TARGET_DEAD;
    assert (SubmitExtend () == EFI_DEVICE_ERROR);
    assert (mTransport.Failure != NULL && mTaRevokes == 1 && mVariables == 1);
    assert (strstr (mVariable, "failure=\"fTPM transport failed\" commands=1 last-error=0x0/0x0 tee=0xFFFF3024/4"));
    mSmcs = 0;
    assert (SubmitExtend () == EFI_DEVICE_ERROR && mSmcs == 0);
    mTransport.Revoke (&mTransport, "measurement failed");
    assert (mSmcs == 0 && mVariables == 1 && strstr (mVariable, "fTPM transport failed"));
  } else if (strcmp (Argv[1], "bad-size") == 0) {
    mReplySize = 65;                             // beyond the 64-byte buffer, yet "success"
    assert (SubmitExtend () == EFI_DEVICE_ERROR && mTaRevokes == 1);
    assert (strstr (mVariable, "tee=0xFFFF0005/4"));
  } else if (strcmp (Argv[1], "tpm-error") == 0) {
    mResponseCode = 0x1D5;                       // TPM_RC_SIZE
    assert (SubmitExtend () == EFI_SUCCESS && mTransport.Failure == NULL);
    mResponseCode = 0;
    assert (SubmitExtend () == EFI_SUCCESS);
    OnReadyToBoot (NULL, NULL);
    assert (strstr (mVariable, "failure=\"\" commands=2 last-error=0x182/0x1D5 tee=0x0/4"));
  } else if (strcmp (Argv[1], "exiting") == 0) {
    OnBeforeExitBootServices (NULL, NULL);
    mSerialLines = 0;
    mTransport.Revoke (&mTransport, "measurement failed");
    assert (mTaRevokes == 1 && mSerialLines == 1 && mVariables == 0);
  } else if (strcmp (Argv[1], "abandoned") == 0) {
    mForeign = 5000;                             // 50 s of interrupts: still answered
    assert (SubmitExtend () == EFI_SUCCESS && mTransport.Failure == NULL);
    mForeign = MAX_UINTN;
    mSmcs    = 0;
    assert (SubmitExtend () == EFI_DEVICE_ERROR && mSmcs == 6000);   // abandoned after 60 s
    assert (mTransport.Failure != NULL && strstr (mVariable, "tee=0xFFFF000E/2"));
    assert (mSmcs == 6000);     // neither the TA revoke nor the close reach OP-TEE
  } else {
    return 2;
  }

  // ExitBootServices closes the session only while the TPM is healthy.
  ExitBootServices ();
  assert (mCloses == (strcmp (Argv[1], "tpm-error") == 0 ? 1 : 0));
  return 0;
}
