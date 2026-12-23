/** @file
  Minimal OP-TEE client and tee-supplicant for FTPMDxe. The secure world is
  trusted: its replies are used as given.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef OPTEE_H_
#define OPTEE_H_

#include <Uefi.h>
#include <Library/tee_client_api.h>

typedef struct {
  UINT64    Attr;
  union {
    struct {
      UINT64    BufPtr;
      UINT64    Size;
      UINT64    ShmRef;
    } Tmem;
    struct {
      UINT64    A;
      UINT64    B;
      UINT64    C;
    } Value;
  } U;
} OPTEE_MSG_PARAM;

typedef struct {
  UINT32             Cmd;
  UINT32             Func;
  UINT32             Session;
  UINT32             CancelId;
  UINT32             Pad;
  UINT32             Ret;
  UINT32             RetOrigin;
  UINT32             NumParams;
  OPTEE_MSG_PARAM    Params[];
} OPTEE_MSG_ARG;

#define OPTEE_RPC_FS_OPEN      0
#define OPTEE_RPC_FS_CREATE    1
#define OPTEE_RPC_FS_CLOSE     2
#define OPTEE_RPC_FS_READ      3
#define OPTEE_RPC_FS_WRITE     4
#define OPTEE_RPC_FS_TRUNCATE  5
#define OPTEE_RPC_FS_REMOVE    6

/** Query OP-TEE's reserved shared memory and map it. */
EFI_STATUS
OpteeInit (
  VOID
  );

/** Open a public-login session to the TA named Uuid. Returns a TEEC result. */
UINT32
OpteeOpenSession (
  IN  CONST EFI_GUID  *Uuid,
  OUT UINT32          *Session,
  OUT UINT32          *Origin
  );

/** Invoke Func; on success or SHORT_BUFFER, *OutSize is the TA response size. **/
UINT32
OpteeInvoke (
  IN     UINT32      Session,
  IN     UINT32      Func,
  IN     CONST VOID  *In      OPTIONAL,
  IN     UINT32      InSize,
  OUT    VOID        *Out     OPTIONAL,
  IN OUT UINT32      *OutSize OPTIONAL,
  OUT    UINT32      *Origin
  );

UINT32
OpteeCloseSession (
  IN UINT32  Session
  );

/** OPTEE_RPC_CMD_FS; see OpteeFs.c. */
UINT32
OpteeFsRpc (
  IN OUT OPTEE_MSG_ARG  *Arg
  );

#endif
