/** @file
  External service mocks. An unscripted service call is a test failure.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/ArmMmuLib.h>
#include <Pi/PiFirmwareFile.h>
#include <Library/DxeServicesLib.h>
#include "TestSupport.h"
// Production never finalizes; one unit lets TestFini reset its private state.
#include "../OpteeClientApiLib.c"
#include "../OpteeClientRpc.c"
#include "../OpteeReeFs.c"
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <stdarg.h>

UINTN TestDiagnosticCount;
CHAR8 TestDiagnostic[512];
CHAR8 TestFirstDiagnostic[512];
EFI_SYSTEM_TABLE *gST;
EFI_GUID gOpteeFtpmTaGuid = { 0xbc50d971, 0xd4c9, 0x42c4, { 0x82, 0xcb, 0x34, 0x3f, 0xb7, 0xf3, 0x78, 0x96 } };

VOID TestClearDiagnostics (VOID) {
  TestDiagnosticCount = 0;
  ZeroMem (TestDiagnostic, sizeof (TestDiagnostic));
}
UINTN EFIAPI SerialPortWrite (UINT8 *Buffer, UINTN Size) {
  assert (Size < sizeof (TestDiagnostic));
  // Exactly one nonempty line.
  assert (Size > 2 && Buffer[Size - 2] == '\r' && Buffer[Size - 1] == '\n');
  assert (memchr (Buffer, '\r', Size - 2) == NULL && memchr (Buffer, '\n', Size - 2) == NULL);
  memcpy (TestDiagnostic, Buffer, Size);
  TestDiagnostic[Size] = 0;
  TestDiagnosticCount++;
  if (TestFirstDiagnostic[0] == 0) { memcpy (TestFirstDiagnostic, TestDiagnostic, Size + 1); }
  assert (strstr (TestDiagnostic, "SECRET-CANARY") == NULL);
  return Size;
}
VOID TestExpectReject (VOID) {
  assert (TestDiagnosticCount == 1);
  TestClearDiagnostics ();
}
VOID TestExpectFirstCause (VOID) {
  OPTEE_CLIENT_DIAGNOSTICS Before;
  OPTEE_CLIENT_DIAGNOSTICS After;
  CHAR8 First[sizeof (TestFirstDiagnostic)];
  ARM_SMC_ARGS Smc = { .Arg0 = OPTEE_SMC_RETURN_RPC_PREFIX | 0x1234 };
  CONST CHAR8 *Prefix = "TPM OpteeClient: ";
  CONST CHAR8 *Label = TestFirstDiagnostic + strlen (Prefix);
  CONST CHAR8 *End;
  OpteeClientGetDiagnostics (&Before);
  assert (Before.Rejects != 0 && Before.FirstCheck != NULL && Before.FirstCheck[0] != 0);
  // The stored label is exactly the line's check field.
  assert (strncmp (TestFirstDiagnostic, Prefix, strlen (Prefix)) == 0);
  End = strstr (Label, " value=");
  assert (End != NULL && (size_t)(End - Label) == strlen (Before.FirstCheck));
  assert (strncmp (Label, Before.FirstCheck, (size_t)(End - Label)) == 0);
  memcpy (First, TestFirstDiagnostic, sizeof (First));
  // A later rejection counts but changes neither the record nor the first line.
  assert (!OpteeRpcHandle (&Smc));
  TestExpectReject ();
  OpteeClientGetDiagnostics (&After);
  assert (After.Rejects == Before.Rejects + 1);
  assert (After.FirstCheck == Before.FirstCheck && After.FirstValue == Before.FirstValue);
  assert (After.FirstStatus == Before.FirstStatus);
  assert (strcmp (First, TestFirstDiagnostic) == 0);
}

UINT8 TestPool[TEST_POOL_SIZE] __attribute__((aligned(65536)));
UINT64 TestShmBase;
UINT64 TestShmSize;
UINT64 TestShmFlags;
UINTN TestCapabilityStatus;
UINTN TestCapabilityFlags;
UINTN TestConfigStatus;
UINTN TestMapCalls;
EFI_STATUS TestMapStatus;
UINTN TestFvCalls;
VOID (*TestSmcHook)(ARM_SMC_ARGS *Args);
VOID (*TestFreeHook)(VOID *Buffer);
EFI_STATUS (*TestFvHook)(CONST EFI_GUID *Guid, VOID **Image, UINTN *Size);
STATIC UINTN mFailAllocation;
STATIC INTN mInitialPools;

VOID TestFailAllocation (UINTN N) { mFailAllocation = N; }
STATIC BOOLEAN FailPool (UINTN Size) {
  if ((mFailAllocation != 0) && (--mFailAllocation == 0)) { return TRUE; }
  return Size > 8 * 1024 * 1024;
}
VOID *EFIAPI __real_AllocatePool (UINTN Size);
VOID EFIAPI __real_FreePool (VOID *Buffer);
VOID EFIAPI __wrap_FreePool (VOID *Buffer) {
  if (TestFreeHook != NULL) { TestFreeHook (Buffer); }
  __real_FreePool (Buffer);
}
VOID *EFIAPI __wrap_AllocatePool (UINTN Size) {
  return FailPool (Size) ? NULL : __real_AllocatePool (Size);
}
VOID *EFIAPI __wrap_AllocateZeroPool (UINTN Size) {
  VOID *Buffer = __wrap_AllocatePool (Size);
  if (Buffer != NULL) { ZeroMem (Buffer, Size); }
  return Buffer;
}
VOID *EFIAPI __wrap_ReallocatePool (UINTN OldSize, UINTN NewSize, VOID *Old) {
  VOID *Buffer = __wrap_AllocateZeroPool (NewSize);
  if ((Buffer != NULL) && (Old != NULL)) {
    CopyMem (Buffer, Old, MIN (OldSize, NewSize));
    FreePool (Old);
  }
  return Buffer;
}
VOID EFIAPI ArmCallSmc (ARM_SMC_ARGS *Args) {
  if (Args->Arg0 == OPTEE_SMC_EXCHANGE_CAPABILITIES) {
    Args->Arg0 = TestCapabilityStatus;
    Args->Arg1 = TestCapabilityFlags;
  } else if (Args->Arg0 == OPTEE_SMC_GET_SHM_CONFIG) {
    Args->Arg0 = TestConfigStatus;
    Args->Arg1 = TestShmBase;
    Args->Arg2 = TestShmSize;
    Args->Arg3 = TestShmFlags;
  } else {
    assert (TestSmcHook != NULL);
    TestSmcHook (Args);
  }
}
EFI_STATUS ArmSetMemoryAttributes (EFI_PHYSICAL_ADDRESS Base, UINT64 Length, UINT64 Attrs, UINT64 Mask) {
  assert (Base >= (UINTN)TestPool && Length <= TEST_POOL_SIZE);
  assert (Base - (UINTN)TestPool <= TEST_POOL_SIZE - Length);
  assert (Attrs == EFI_MEMORY_WB || Attrs == EFI_MEMORY_UC);
  assert (Mask == 0);
  TestMapCalls++;
  return TestMapStatus;
}
EFI_STATUS EFIAPI GetSectionFromAnyFv (CONST EFI_GUID *Guid, EFI_SECTION_TYPE Type, UINTN Instance, VOID **Image, UINTN *Size) {
  assert (Type == EFI_SECTION_RAW && Instance == 0);
  assert (TestFvHook != NULL);
  TestFvCalls++;
  return TestFvHook (Guid, Image, Size);
}
VOID TestResetServices (VOID) {
  TestShmBase = (UINTN)TestPool;
  TestShmSize = TEST_POOL_SIZE;
  TestShmFlags = OPTEE_SMC_SHM_CACHED;
  TestCapabilityStatus = OPTEE_SMC_RETURN_OK;
  TestCapabilityFlags = OPTEE_SMC_SEC_CAP_HAVE_RESERVED_SHM;
  TestConfigStatus = OPTEE_SMC_RETURN_OK;
  TestMapCalls = TestFvCalls = 0;
  TestMapStatus = EFI_SUCCESS;
  TestSmcHook = NULL;
  TestFreeHook = NULL;
  TestFvHook = NULL;
  TestFailAllocation (0);
  TestClearDiagnostics ();
  TestFirstDiagnostic[0] = 0;
}
VOID TestInit (VOID) {
  TestResetServices ();
  mInitialPools = HostLivePoolAllocations ();
  memset (TestPool, 0xA7, sizeof (TestPool));
  assert (OpteeClientApiInitialize (NULL) == EFI_SUCCESS);
}
VOID TestFini (VOID) {
  for (UINTN Index = 0; Index < REE_FS_MAX_FILES; Index++) { Clear (&mFiles[Index]); }
  if (mShm != NULL) { FreePool (mShm); }
  mShm = NULL;
  mInitialized = mBroken = FALSE;
  ZeroMem (&mDiagnostics, sizeof (mDiagnostics));
  mCalls = mLastCallRpcs = 0;
  assert (HostLivePoolAllocations () == mInitialPools);
  TestResetServices ();
}
