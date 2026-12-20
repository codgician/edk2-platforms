/** @file
  Consumer-visible shared-memory, response and session regressions.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "TestSupport.h"

STATIC UINTN mResponseSize;
STATIC UINT32 mResponseResult;
STATIC UINTN mMutation;
STATIC UINT8 *mCommand;
STATIC UINT8 *mBounce;
STATIC UINTN mSmcCalls;
STATIC UINTN mRpcStep;
STATIC OPTEE_MSG_ARG *mRpcArgument;
STATIC CONST UINT8 mTpmCommand[10] = { 0x80, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x01, 0x7b };

// FTPMDxe's submit (command INPUT, response INOUT) and revoke (four NONE).
STATIC VOID Respond (ARM_SMC_ARGS *Args) {
  OPTEE_MSG_ARG *Arg = (VOID *)(UINTN)(((UINT64)Args->Arg1 << 32) | (UINT32)Args->Arg2);
  assert (Args->Arg0 == OPTEE_SMC_CALL_WITH_ARG);
  mSmcCalls++;
  if (Arg->Cmd == OPTEE_MSG_CMD_INVOKE_COMMAND) {
    assert (Arg->NumParams == 4);
    assert (Arg->Params[2].Attr == OPTEE_MSG_ATTR_TYPE_NONE && Arg->Params[3].Attr == OPTEE_MSG_ATTR_TYPE_NONE);
    mCommand = (VOID *)(UINTN)Arg->Params[0].U.Tmem.BufPtr;
    mBounce = (VOID *)(UINTN)Arg->Params[1].U.Tmem.BufPtr;
    if (mBounce != NULL) {
      assert (Arg->Params[0].Attr == OPTEE_MSG_ATTR_TYPE_TMEM_INPUT);
      assert (Arg->Params[0].U.Tmem.Size == sizeof (mTpmCommand) && Arg->Params[0].U.Tmem.ShmRef == (UINTN)mCommand);
      assert (Arg->Params[1].Attr == OPTEE_MSG_ATTR_TYPE_TMEM_INOUT);
      assert (Arg->Params[1].U.Tmem.Size == 16 && Arg->Params[1].U.Tmem.ShmRef == (UINTN)mBounce);
      for (UINTN I = 0; I < 4096; I++) {
        assert (mCommand[I] == (I < sizeof (mTpmCommand) ? mTpmCommand[I] : 0));
        assert (mBounce[I] == (I < 16 ? 0xA6 : 0));
      }
      memset (mBounce, 0x5C, 16);
      if (mMutation != 0) {
        CopyMem (mBounce, "SECRET-CANARY", sizeof ("SECRET-CANARY"));
      }
      Arg->Params[1].U.Tmem.Size = mResponseSize;
    } else {
      assert (mCommand == NULL && Arg->Params[0].Attr == OPTEE_MSG_ATTR_TYPE_NONE);
      assert (Arg->Params[1].Attr == OPTEE_MSG_ATTR_TYPE_NONE);
    }
    switch (mMutation) {
      case 1: Arg->Params[1].Attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT; break;
      case 2: Arg->Params[1].U.Tmem.ShmRef++; break;
      case 3: Arg->Params[1].U.Tmem.BufPtr = 1; break;
      case 4: Arg->Session++; break;
      case 5: Arg->NumParams = MAX_UINT32; break;
      case 10: Arg->Params[3].Attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT; break;
      case 11: Arg->Func++; break;
      case 12: Arg->Params[0].U.Tmem.ShmRef++; break;
    }
  } else if (Arg->Cmd == OPTEE_MSG_CMD_OPEN_SESSION) {
    STATIC CONST UINT8 Uuid[] = {0xbc,0x50,0xd9,0x71,0xd4,0xc9,0x42,0xc4,0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96};
    assert (Arg->NumParams == 6);
    assert (Arg->Params[0].Attr == (OPTEE_MSG_ATTR_META | OPTEE_MSG_ATTR_TYPE_VALUE_INPUT));
    assert (memcmp (&Arg->Params[0].U.Value, Uuid, 16) == 0);
    assert (Arg->Params[1].U.Value.C == TEEC_LOGIN_PUBLIC);
    for (UINTN I = 2; I < 6; I++) { assert (Arg->Params[I].Attr == OPTEE_MSG_ATTR_TYPE_NONE); }
    Arg->Session = 19;
    if ((mMutation == 6) || (mMutation == 9)) { Arg->Params[2].Attr = OPTEE_MSG_ATTR_TYPE_VALUE_OUTPUT; }
    if (mMutation == 7) { Arg->NumParams = 17; }
  } else if (Arg->Cmd == OPTEE_MSG_CMD_CLOSE_SESSION) {
    if (mMutation == 8) { Arg->NumParams = 17; }
    if (mMutation == 9) {
      TestExpectDiagnostic ("response attribute", OPTEE_MSG_ATTR_TYPE_VALUE_OUTPUT, TEEC_ERROR_COMMUNICATION);
      Arg->Session++;
    }
  }
  Arg->Ret = mResponseResult;
  Arg->RetOrigin = TEEC_ORIGIN_TRUSTED_APP;
  Args->Arg0 = OPTEE_SMC_RETURN_OK;
}

STATIC VOID SubmitOperation (TEEC_Operation *Op, UINT8 *Out) {
  ZeroMem (Op, sizeof (*Op));
  memset (Out, 0xA6, 18);
  Op->paramTypes = TEEC_PARAM_TYPES (TEEC_MEMREF_TEMP_INPUT, TEEC_MEMREF_TEMP_INOUT, TEEC_NONE, TEEC_NONE);
  Op->params[0].tmpref.buffer = (VOID *)mTpmCommand;
  Op->params[0].tmpref.size = sizeof (mTpmCommand);
  Op->params[1].tmpref.buffer = Out + 1;
  Op->params[1].tmpref.size = 16;
}

STATIC VOID AssertScrubbed (VOID) {
  for (UINTN J = 0; J < 4096; J++) { assert (mCommand[J] == 0 && mBounce[J] == 0); }
}

STATIC VOID InvokeSizes (VOID) {
  STATIC CONST UINTN Lengths[] = {0, 1, 9, 10, 16, 17, (UINTN)MAX_UINT32 + 1};
  TEEC_Context Ctx = { 1 };
  TEEC_Session Session = { &Ctx, 7 };
  for (UINTN Result = 0; Result < 3; Result++) {
    for (UINTN I = 0; I < ARRAY_SIZE (Lengths); I++) {
      TEEC_Operation Op;
      UINT8 Out[18];
      SubmitOperation (&Op, Out);
      TestSmcHook = Respond;
      mResponseSize = Lengths[I];
      mResponseResult = Result == 0 ? TEEC_SUCCESS : (Result == 1 ? TEEC_ERROR_SHORT_BUFFER : TEEC_ERROR_GENERIC);
      TEEC_Result Expected = Result == 0 && Lengths[I] > 16 ? TEEC_ERROR_SHORT_BUFFER : mResponseResult;
      assert (TEEC_InvokeCommand (&Session, 42, &Op, NULL) == Expected);
      if (mResponseResult != TEEC_SUCCESS) {
        TestExpectDiagnostic ("secure result", mResponseResult, mResponseResult);
      } else if (Expected != TEEC_SUCCESS) {
        TestExpectDiagnostic ("response capacity", Lengths[I], TEEC_ERROR_SHORT_BUFFER);
      } else {
        assert (TestDiagnosticCount == 0);
      }
      assert (Op.params[1].tmpref.size == (Result == 2 ? 16 : Lengths[I]));
      for (UINTN J = 0; J < sizeof (Out); J++) {
        assert (Out[J] == (Expected == TEEC_SUCCESS && J > 0 && J <= Lengths[I] ? 0x5C : 0xA6));
      }
      AssertScrubbed ();
    }
  }
}

// Production submit and revoke complete, publish exactly the reply, and
// leave every shared page scrubbed and free.
STATIC VOID RoundTrip (VOID) {
  TEEC_Context Ctx = { 1 };
  TEEC_Session Session = { &Ctx, 7 };
  TEEC_Operation Op;
  UINT8 Out[18];
  UINT32 Origin = 0;
  OPTEE_CLIENT_DIAGNOSTICS Diag;
  TestSmcHook = Respond; mResponseResult = TEEC_SUCCESS; mResponseSize = 12;
  SubmitOperation (&Op, Out);
  assert (TEEC_InvokeCommand (&Session, 2, &Op, &Origin) == TEEC_SUCCESS);
  assert (Origin == TEEC_ORIGIN_TRUSTED_APP && Op.params[1].tmpref.size == 12);
  for (UINTN J = 0; J < sizeof (Out); J++) { assert (Out[J] == (J > 0 && J <= 12 ? 0x5C : 0xA6)); }
  AssertScrubbed ();
  ZeroMem (&Op, sizeof (Op));
  Op.paramTypes = TEEC_PARAM_TYPES (TEEC_NONE, TEEC_NONE, TEEC_NONE, TEEC_NONE);
  Origin = 0;
  assert (TEEC_InvokeCommand (&Session, 3, &Op, &Origin) == TEEC_SUCCESS);
  assert (Origin == TEEC_ORIGIN_TRUSTED_APP && mSmcCalls == 2);
  OpteeClientGetDiagnostics (&Diag);
  assert (Diag.Rejects == 0 && !Diag.Broken);
  VOID *All = OpteeShmAllocOwned (TEST_POOL_SIZE, 4096, OPTEE_SHM_CLIENT);
  assert (All != NULL);
  OpteeShmFreeOwned (All, OPTEE_SHM_CLIENT);
}

// Every other outgoing shape is refused before shared memory or the secure
// world is touched; TestSmcHook stays NULL, so any SMC aborts.
STATIC VOID Shapes (VOID) {
  STATIC UINT8 Untouched[4096];
  STATIC CONST UINT32 Extra[] = { 0x10000, 0x10000 | 0x75, 0x80000000 };
  TEEC_Context Ctx = { 1 };
  TEEC_Session Session = { &Ctx, 7 };
  TEEC_Session Opened = { NULL, 0 };
  TEEC_UUID Uuid = {0xbc50d971,0xd4c9,0x42c4,{0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96}};
  UINT8 Buffer[16];
  UINT32 Rejects = 0;
  OPTEE_CLIENT_DIAGNOSTICS Diag;
  memset (Untouched, 0xA7, sizeof (Untouched));
  for (UINTN I = 0; I < 0x10000 + ARRAY_SIZE (Extra); I++) {
    TEEC_Operation Op = { 0 };
    UINT32 Origin;
    Op.paramTypes = I < 0x10000 ? (UINT32)I : Extra[I - 0x10000];
    for (UINTN P = 0; P < 4; P++) { Op.params[P].tmpref.buffer = Buffer; Op.params[P].tmpref.size = sizeof (Buffer); }
    if ((Op.paramTypes != 0) && (Op.paramTypes != 0x75)) {
      Origin = 0;
      assert (TEEC_InvokeCommand (&Session, 42, &Op, &Origin) == TEEC_ERROR_NOT_SUPPORTED);
      assert (Origin == TEEC_ORIGIN_API);
      TestExpectDiagnostic ("unsupported operation shape", Op.paramTypes, TEEC_ERROR_NOT_SUPPORTED);
      Rejects++;
    }
    if (Op.paramTypes != 0) {
      Origin = 0;
      assert (TEEC_OpenSession (&Ctx, &Opened, &Uuid, TEEC_LOGIN_PUBLIC, NULL, &Op, &Origin) == TEEC_ERROR_NOT_SUPPORTED);
      assert (Origin == TEEC_ORIGIN_API && Opened.ctx == NULL);
      TestExpectDiagnostic ("unsupported operation shape", Op.paramTypes, TEEC_ERROR_NOT_SUPPORTED);
      Rejects++;
    }
    assert (memcmp (TestPool, Untouched, sizeof (Untouched)) == 0);
  }
  for (UINTN P = 0; P < 2; P++) {
    TEEC_Operation Op;
    UINT8 Out[18];
    SubmitOperation (&Op, Out);
    Op.params[P].tmpref.buffer = NULL;
    assert (TEEC_InvokeCommand (&Session, 42, &Op, NULL) == TEEC_ERROR_BAD_PARAMETERS);
    assert (memcmp (TestPool, Untouched, sizeof (Untouched)) == 0);
  }
  OpteeClientGetDiagnostics (&Diag);
  assert (Diag.Rejects == Rejects && !Diag.Broken && TestDiagnosticCount == 0);
}

STATIC VOID ConfigFailures (VOID) {
  for (UINTN Case = 0; Case < 12; Case++) {
    TestResetServices ();
    switch (Case) {
      case 0: TestShmBase++; TestShmSize = 1; break;
      case 1: TestShmBase = MAX_UINT64 - 4095; TestShmSize = 8192; break;
      case 2: TestShmSize = MAX_UINT64; break;
      case 3: TestShmSize += 4096; break;
      case 4: TestShmBase -= 4096; break;
      case 5: TestShmFlags = 3; break;
      case 6: TestShmSize = 0; break;
      case 7: TestFailAllocation (1); break;
      case 8: TestMapStatus = EFI_DEVICE_ERROR; break;
      case 9: TestCapabilityStatus = OPTEE_SMC_RETURN_UNKNOWN_FUNCTION; break;
      case 10: TestCapabilityFlags = 0; break;
      case 11: TestConfigStatus = OPTEE_SMC_RETURN_UNKNOWN_FUNCTION; break;
    }
    assert (EFI_ERROR (OpteeClientApiInitialize (NULL)));
    switch (Case) {
      case 0: case 1: case 4: TestExpectDiagnostic ("SHM base", TestShmBase, EFI_UNSUPPORTED); break;
      case 2: case 3: case 6: TestExpectDiagnostic ("SHM size", TestShmSize, EFI_UNSUPPORTED); break;
      case 5: TestExpectDiagnostic ("SHM cache mode", 3, EFI_UNSUPPORTED); break;
      case 7: TestExpectDiagnostic ("SHM records allocation", TEST_POOL_SIZE / 4096, EFI_OUT_OF_RESOURCES); break;
      case 8: TestExpectDiagnostic ("SHM mapping", TEST_POOL_SIZE, EFI_DEVICE_ERROR); break;
      case 9: TestExpectDiagnostic ("SHM capabilities", TestCapabilityStatus, EFI_UNSUPPORTED); break;
      case 10: TestExpectDiagnostic ("SHM capabilities", 0, EFI_UNSUPPORTED); break;
      case 11: TestExpectDiagnostic ("SHM configuration status", TestConfigStatus, EFI_UNSUPPORTED); break;
    }
    assert (TestMapCalls == (Case == 8 ? 1 : 0));
    assert (HostLivePoolAllocations () == 0);
  }
  TestInit ();
  TestFini ();
}

STATIC VOID RpcConversation (ARM_SMC_ARGS *Args) {
  if (mRpcStep == 0) {
    assert (Args->Arg0 == OPTEE_SMC_CALL_WITH_ARG);
    Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_ALLOC;
    Args->Arg1 = OPTEE_MSG_ARG_SIZE (1);
    Args->Arg3 = 0x12345678;
    Args->Arg6 = 0xABCDEF;
    Args->Arg7 = 0x13579;
  } else {
    assert (Args->Arg0 == OPTEE_SMC_RETURN_FROM_RPC);
    assert (Args->Arg3 == 0x12345678 && Args->Arg6 == 0xABCDEF && Args->Arg7 == 0x13579);
    if (mRpcStep == 1) {
      mRpcArgument = (VOID *)(UINTN)(((UINT64)Args->Arg1 << 32) | (UINT32)Args->Arg2);
      assert (OpteeShmIsOwned ((UINTN)mRpcArgument, OPTEE_MSG_ARG_SIZE (1), OPTEE_SHM_RPC_ARG));
      mRpcArgument->Cmd = OPTEE_RPC_CMD_SHM_ALLOC;
      mRpcArgument->NumParams = 1;
      mRpcArgument->Params[0].Attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT;
      mRpcArgument->Params[0].U.Value.B = 1;
      mRpcArgument->Params[0].U.Value.C = 8;
      Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_CMD;
    } else if (mRpcStep == 2) {
      assert (mRpcArgument->Ret == TEEC_SUCCESS);
      assert (OpteeShmIsOwned (mRpcArgument->Params[0].U.Tmem.BufPtr, 1, OPTEE_SHM_RPC_APPL));
      Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_FREE;
    } else {
      assert (!OpteeShmIsOwned ((UINTN)mRpcArgument, 0, OPTEE_SHM_RPC_ARG));
      Args->Arg0 = OPTEE_SMC_RETURN_OK;
    }
  }
  mRpcStep++;
}

//
// OP-TEE opening a TA that is not loaded: it asks for the image with LOAD_TA,
// then reports the TA's create result. TARGET_DEAD from the TEE is a TA that
// panicked during create; the core has destroyed that instance.
//
STATIC OPTEE_MSG_ARG *mOpenArgument;
STATIC UINT32 mOpenSecureResult;

STATIC EFI_STATUS TaImage (CONST EFI_GUID *Guid, VOID **Image, UINTN *Size) {
  *Size = 16;
  *Image = AllocatePool (*Size);
  assert (*Image != NULL);
  SetMem (*Image, *Size, 0x3c);
  return EFI_SUCCESS;
}

STATIC VOID LoadingOpen (ARM_SMC_ARGS *Args) {
  STATIC CONST UINT8 Uuid[] = {0xbc,0x50,0xd9,0x71,0xd4,0xc9,0x42,0xc4,0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96};
  mSmcCalls++;
  switch (mRpcStep++) {
    case 0:
      assert (Args->Arg0 == OPTEE_SMC_CALL_WITH_ARG);
      mOpenArgument = (VOID *)(UINTN)(((UINT64)Args->Arg1 << 32) | (UINT32)Args->Arg2);
      assert (mOpenArgument->Cmd == OPTEE_MSG_CMD_OPEN_SESSION);
      Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_ALLOC;
      Args->Arg1 = OPTEE_MSG_ARG_SIZE (2);
      break;
    case 1:
      assert (Args->Arg0 == OPTEE_SMC_RETURN_FROM_RPC);
      mRpcArgument = (VOID *)(UINTN)(((UINT64)Args->Arg1 << 32) | (UINT32)Args->Arg2);
      assert (OpteeShmIsOwned ((UINTN)mRpcArgument, OPTEE_MSG_ARG_SIZE (2), OPTEE_SHM_RPC_ARG));
      ZeroMem (mRpcArgument, OPTEE_MSG_ARG_SIZE (2));
      mRpcArgument->Cmd = OPTEE_RPC_CMD_LOAD_TA;
      mRpcArgument->NumParams = 2;
      mRpcArgument->Params[0].Attr = OPTEE_MSG_ATTR_TYPE_VALUE_INPUT;
      CopyMem (&mRpcArgument->Params[0].U.Value, Uuid, sizeof (Uuid));
      mRpcArgument->Params[1].Attr = OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT;
      Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_CMD;
      break;
    case 2:
      // The image size query was served from the firmware volume.
      assert (Args->Arg0 == OPTEE_SMC_RETURN_FROM_RPC);
      assert (mRpcArgument->Ret == TEEC_SUCCESS && mRpcArgument->Params[1].U.Tmem.Size == 16);
      Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_FREE;
      break;
    default:
      assert (Args->Arg0 == OPTEE_SMC_RETURN_FROM_RPC);
      mOpenArgument->Ret = mOpenSecureResult;
      mOpenArgument->RetOrigin = (mOpenSecureResult == TEEC_SUCCESS) ? TEEC_ORIGIN_TRUSTED_APP : TEEC_ORIGIN_TEE;
      mOpenArgument->Session = 19;
      Args->Arg0 = OPTEE_SMC_RETURN_OK;
      break;
  }
}

STATIC VOID EndlessRpc (ARM_SMC_ARGS *Args) {
  mSmcCalls++;
  if (mSmcCalls == 1) {
    Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_ALLOC;
    Args->Arg1 = OPTEE_MSG_ARG_SIZE (1);
  } else {
    Args->Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | OPTEE_SMC_RPC_FUNC_FOREIGN_INTR;
  }
}

STATIC VOID TransportFailure (ARM_SMC_ARGS *Args) {
  mSmcCalls++;
  Args->Arg0 = OPTEE_SMC_RETURN_ETHREAD_LIMIT;
}

int main (int Argc, char **Argv) {
  if (Argc == 1) { ConfigFailures (); return 0; }
  assert (Argc == 2);
  if (strcmp (Argv[1], "config") == 0) { ConfigFailures (); return 0; }
  TestInit ();
  if (strcmp (Argv[1], "zero") == 0) {
    UINT8 *P = OpteeShmAllocOwned (17, 4096, OPTEE_SHM_CLIENT);
    assert (P != NULL);
    for (UINTN I = 0; I < 4096; I++) { assert (P[I] == 0); }
    memset (P, 0x5C, 4096);
    OpteeShmFreeOwned (P, OPTEE_SHM_CLIENT);
    for (UINTN I = 0; I < 4096; I++) { assert (P[I] == 0); }
  } else if (strcmp (Argv[1], "ownership") == 0) {
    UINT8 *P = OpteeShmAllocOwned (4097, 4096, OPTEE_SHM_CLIENT);
    UINT8 *Q = OpteeShmAllocOwned (17, 4096, OPTEE_SHM_CLIENT);
    assert (P != NULL && Q != NULL && OpteeShmIsOwned ((UINTN)P, 4097, OPTEE_SHM_CLIENT));
    assert (!OpteeShmIsOwned ((UINTN)P, 4098, OPTEE_SHM_CLIENT));
    assert (!OpteeShmFreeOwned (P + 4096, OPTEE_SHM_CLIENT));
    assert (!OpteeShmFreeOwned (P, OPTEE_SHM_RPC_APPL));
    assert (OpteeShmAllocOwned (MAX_UINTN, 4096, OPTEE_SHM_CLIENT) == NULL);
    assert (OpteeShmAllocOwned (1, MAX_UINTN, OPTEE_SHM_CLIENT) == NULL);
    assert (OpteeShmAllocOwned (1, 3, OPTEE_SHM_CLIENT) == NULL);
    assert (OpteeShmAllocOwned (1, 0, OPTEE_SHM_CLIENT) == NULL);
    OpteeShmFreeOwned (P, OPTEE_SHM_CLIENT);
    assert (!OpteeShmIsOwned ((UINTN)P, 0, OPTEE_SHM_CLIENT));
    assert (OpteeShmIsOwned ((UINTN)Q, 17, OPTEE_SHM_CLIENT));
    assert (!OpteeShmFreeOwned (P, OPTEE_SHM_CLIENT));
  } else if (strcmp (Argv[1], "size") == 0) {
    InvokeSizes ();
  } else if (strcmp (Argv[1], "metadata") == 0) {
    STATIC CONST UINTN Mutations[] = { 1, 2, 3, 4, 5, 10, 11, 12 };
    TEEC_Context Ctx = { 1 };
    TEEC_Session Session = { &Ctx, 7 };
    for (UINTN M = 0; M < ARRAY_SIZE (Mutations); M++) {
      TEEC_Operation Op; UINT8 Out[18];
      SubmitOperation (&Op, Out);
      mMutation = Mutations[M];
      mResponseSize = 10; mResponseResult = TEEC_SUCCESS; TestSmcHook = Respond;
      assert (TEEC_InvokeCommand (&Session, 42, &Op, NULL) == TEEC_ERROR_COMMUNICATION);
      switch (mMutation) {
        case 1: TestExpectDiagnostic ("response attribute", OPTEE_MSG_ATTR_TYPE_TMEM_INPUT, TEEC_ERROR_COMMUNICATION); break;
        case 10: TestExpectDiagnostic ("response attribute", OPTEE_MSG_ATTR_TYPE_VALUE_INPUT, TEEC_ERROR_COMMUNICATION); break;
        case 2: case 3: case 12: TestExpectCheck ("response memref"); break;
        default: TestExpectCheck ("invoke response framing"); break;
      }
      assert (Op.params[1].tmpref.size == 16);
      for (UINTN J = 0; J < sizeof (Out); J++) { assert (Out[J] == 0xA6); }
      AssertScrubbed ();
    }
  } else if (strcmp (Argv[1], "close") == 0) {
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { &Ctx, 7 };
    TestSmcHook = Respond; mResponseResult = TEEC_ERROR_GENERIC;
    assert (OpteeClientCloseSession (&Session) == TEEC_ERROR_GENERIC);
    TestExpectDiagnostic ("close secure result", TEEC_ERROR_GENERIC, TEEC_ERROR_GENERIC);
    assert (Session.ctx == &Ctx && Session.session_id == 7);
    VOID *All = OpteeShmAllocOwned (TEST_POOL_SIZE, 4096, OPTEE_SHM_CLIENT); assert (All != NULL);
    assert (OpteeClientCloseSession (&Session) == TEEC_ERROR_OUT_OF_MEMORY);
    assert (Session.ctx == &Ctx && Session.session_id == 7);
    OpteeShmFreeOwned (All, OPTEE_SHM_CLIENT);
    mResponseResult = TEEC_SUCCESS;
    mMutation = 8;
    assert (OpteeClientCloseSession (&Session) == TEEC_ERROR_COMMUNICATION);
    TestExpectDiagnostic ("close response framing", 17, TEEC_ERROR_COMMUNICATION);
    assert (Session.ctx == &Ctx && Session.session_id == 7);
    mMutation = 0;
    assert (OpteeClientCloseSession (&Session) == TEEC_SUCCESS);
    assert (Session.ctx == NULL && Session.session_id == 0);
  } else if (strcmp (Argv[1], "open") == 0) {
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { NULL, 0 };
    TEEC_UUID Uuid = {0xbc50d971,0xd4c9,0x42c4,{0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96}};
    TestSmcHook = Respond; mResponseResult = TEEC_ERROR_ITEM_NOT_FOUND;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, NULL) == TEEC_ERROR_ITEM_NOT_FOUND);
    TestExpectDiagnostic ("secure result", TEEC_ERROR_ITEM_NOT_FOUND, TEEC_ERROR_ITEM_NOT_FOUND);
    assert (Session.ctx == NULL && Session.session_id == 0);
    mResponseResult = TEEC_SUCCESS;
    mMutation = 7;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, NULL) == TEEC_ERROR_COMMUNICATION);
    TestExpectDiagnostic ("open response framing", 17, TEEC_ERROR_COMMUNICATION);
    mMutation = 0;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, NULL) == TEEC_SUCCESS);
    assert (Session.ctx == &Ctx && Session.session_id == 19);
    assert (OpteeClientCloseSession (&Session) == TEEC_SUCCESS);
  } else if (strcmp (Argv[1], "open_reload") == 0) {
    // A TA that died during create leaves the client usable, and the next
    // open loads the image from the firmware volume again.
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { NULL, 0 }; UINT32 Origin = 0;
    TEEC_UUID Uuid = {0xbc50d971,0xd4c9,0x42c4,{0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96}};
    OPTEE_CLIENT_DIAGNOSTICS Diag;
    TestSmcHook = LoadingOpen; TestFvHook = TaImage;
    mOpenSecureResult = TEEC_ERROR_TARGET_DEAD;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, &Origin) == TEEC_ERROR_TARGET_DEAD);
    assert (Origin == TEEC_ORIGIN_TEE);
    TestExpectDiagnostic ("secure result", TEEC_ERROR_TARGET_DEAD, TEEC_ERROR_TARGET_DEAD);
    assert (Session.ctx == NULL && Session.session_id == 0);
    assert (TestFvCalls == 1 && mSmcCalls == 4);
    OpteeClientGetDiagnostics (&Diag);
    assert (!Diag.Broken);
    mRpcStep = 0; mOpenSecureResult = TEEC_SUCCESS;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, &Origin) == TEEC_SUCCESS);
    assert (Origin == TEEC_ORIGIN_TRUSTED_APP && TestDiagnosticCount == 0);
    assert (Session.ctx == &Ctx && Session.session_id == 19);
    assert (TestFvCalls == 2 && mSmcCalls == 8);
    TestSmcHook = Respond; mResponseResult = TEEC_SUCCESS;
    assert (OpteeClientCloseSession (&Session) == TEEC_SUCCESS);
  } else if (strcmp (Argv[1], "open_rejected") == 0) {
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { NULL, 0 };
    TEEC_UUID Uuid = {0xbc50d971,0xd4c9,0x42c4,{0x82,0xcb,0x34,0x3f,0xb7,0xf3,0x78,0x96}};
    TestSmcHook = Respond; mResponseResult = TEEC_SUCCESS; mMutation = 6;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, NULL) == TEEC_ERROR_COMMUNICATION);
    TestExpectDiagnostic ("response attribute", OPTEE_MSG_ATTR_TYPE_VALUE_OUTPUT, TEEC_ERROR_COMMUNICATION);
    assert (Session.ctx == NULL && Session.session_id == 0);
    assert (mSmcCalls == 2);
    mMutation = 9;
    assert (TEEC_OpenSession (&Ctx, &Session, &Uuid, TEEC_LOGIN_PUBLIC, NULL, NULL, NULL) == TEEC_ERROR_COMMUNICATION);
    TestExpectCheck ("close response framing");
    // The cleanup call, not the open, abandoned the secure thread.
    OPTEE_CLIENT_DIAGNOSTICS Diag;
    OpteeClientGetDiagnostics (&Diag);
    assert (Diag.Broken && Diag.BrokenCall == 4 && Diag.BrokenRpcs == 0);
    assert (strcmp (Diag.FirstCheck, "response attribute") == 0 && Diag.Rejects == 3);
    assert (Session.ctx == NULL && Session.session_id == 0);
    assert (mSmcCalls == 4);
  } else if (strcmp (Argv[1], "partial") == 0) {
    // The response buffer cannot be allocated: the argument and command pages
    // are scrubbed and released, and nothing reaches the TA or the caller.
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { &Ctx, 7 }; TEEC_Operation Op; UINT8 Out[18];
    UINT8 *Tail = TestPool + TEST_POOL_SIZE - 8192;
    UINT32 Origin = 0;
    assert (OpteeShmAllocOwned (TEST_POOL_SIZE - 8192, 4096, OPTEE_SHM_CLIENT) == TestPool);
    SubmitOperation (&Op, Out);
    assert (TEEC_InvokeCommand (&Session, 42, &Op, &Origin) == TEEC_ERROR_OUT_OF_MEMORY);
    assert (Origin == TEEC_ORIGIN_API && Op.params[1].tmpref.size == 16);
    for (UINTN I = 0; I < sizeof (Out); I++) { assert (Out[I] == 0xA6); }
    for (UINTN I = 0; I < 8192; I++) { assert (Tail[I] == 0); }
    assert (OpteeShmAllocOwned (8192, 4096, OPTEE_SHM_CLIENT) == Tail);
  } else if (strcmp (Argv[1], "shapes") == 0) {
    Shapes ();
  } else if (strcmp (Argv[1], "roundtrip") == 0) {
    RoundTrip ();
  } else if (strcmp (Argv[1], "rpc") == 0) {
    OPTEE_MSG_ARG *Arg = OpteeShmAllocOwned (OPTEE_MSG_ARG_SIZE (0), 4096, OPTEE_SHM_CLIENT);
    assert (Arg != NULL); TestSmcHook = RpcConversation;
    assert (OpteeCallWithArg (Arg) == TEEC_SUCCESS && mRpcStep == 4);
    OpteeShmFreeOwned (Arg, OPTEE_SHM_CLIENT);
  } else if (strcmp (Argv[1], "loop") == 0) {
    OPTEE_MSG_ARG *Arg = OpteeShmAllocOwned (OPTEE_MSG_ARG_SIZE (0), 4096, OPTEE_SHM_CLIENT);
    TestSmcHook = EndlessRpc;
    assert (OpteeCallWithArg (Arg) == TEEC_ERROR_COMMUNICATION);
    TestExpectDiagnostic ("RPC loop bound", OPTEE_RPC_MAX_CALLS, TEEC_ERROR_COMMUNICATION);
    assert (mSmcCalls == OPTEE_RPC_MAX_CALLS + 1);
    OPTEE_CLIENT_DIAGNOSTICS Diag;
    OpteeClientGetDiagnostics (&Diag);
    assert (Diag.Broken && Diag.BrokenCall == 1 && Diag.BrokenRpcs == OPTEE_RPC_MAX_CALLS);
    assert (strcmp (Diag.FirstCheck, "RPC loop bound") == 0 && Diag.Rejects == 1);
    assert (Diag.FirstValue == OPTEE_RPC_MAX_CALLS && Diag.FirstStatus == TEEC_ERROR_COMMUNICATION);
    assert (!OpteeShmIsOwned ((UINTN)TestPool + 4096, 0, OPTEE_SHM_RPC_ARG));
    assert (OpteeCallWithArg (Arg) == TEEC_ERROR_COMMUNICATION);
    assert (mSmcCalls == OPTEE_RPC_MAX_CALLS + 1);
    OpteeShmFreeOwned (Arg, OPTEE_SHM_CLIENT);
  } else if (strcmp (Argv[1], "transport") == 0) {
    TEEC_Context Ctx = { 1 }; TEEC_Session Session = { &Ctx, 7 };
    TestSmcHook = TransportFailure;
    assert (OpteeClientCloseSession (&Session) == TEEC_ERROR_BUSY);
    TestExpectDiagnostic ("SMC return", OPTEE_SMC_RETURN_ETHREAD_LIMIT, TEEC_ERROR_BUSY);
    assert (Session.ctx == &Ctx && Session.session_id == 7);
    assert (mSmcCalls == 1);
    assert (OpteeClientCloseSession (&Session) != TEEC_SUCCESS && mSmcCalls == 1);
  } else { abort (); }
  TestFini ();
  return 0;
}
