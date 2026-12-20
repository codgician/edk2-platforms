/** @file
  Host tests for the setup variable initialisers: a stored variable is kept
  only at exactly the current size; a missing or wrong-size one is replaced
  by current-size NV|BS defaults; any other read error is returned with no
  write; and the setup variable can never pick the TPM backend.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BaseLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/ConfigParamsDataBlockLib.h>
#include <PlatformSetupVar.h>
#include <Guid/NetworkStackSetup.h>

#define SETUP_ATTR  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS)

EFI_STATUS
PlatformSetupVariableInit (
  VOID
  );

EFI_STATUS
NetworkStackVariableInit (
  VOID
  );

EFI_STATUS
SystemTableVariableInit (
  VOID
  );

VOID
EFIAPI
ConstructSetupVariable (
  PLATFORM_SETUP_DATA  *PlatformSetupVar
  );

VOID
EFIAPI
UpdateConfigParams (
  CONFIG_PARAMS_DATA_BLOCK  *ConfigData
  );

EFI_GUID  gPlatformSetupVariableGuid = CIX_PLATFORM_SETUP_VARIABLE_GUID;
EFI_GUID  gEfiNetworkStackSetupGuid  = NETWORK_STACK_SETUP_VARIABLE_GUID;
EFI_GUID  gCixGlobalVariableGuid     = {
  0x31d1bbc6, 0xc793, 0x48af, { 0x8d, 0xcf, 0xf9, 0x18, 0x38, 0xc7, 0x3a, 0x2e }
};

typedef struct {
  BOOLEAN       Exists;
  UINT8         Data[512];
  UINTN         Size;
  UINT32        Attributes;
  UINTN         Writes;
  EFI_STATUS    ReadStatus;
} TEST_VARIABLE;

STATIC TEST_VARIABLE  mVariable;
STATIC CHAR16         *mName;
STATIC EFI_GUID       *mGuid;

VOID
EFIAPI
GetValidCpuCoreNum (
  IN OUT UINT8  *ValidCpuCoreNum
  )
{
  *ValidCpuCoreNum = 12;
}

VOID
EFIAPI
GetCpuShareInfo (
  IN OUT UINT32  *CpuShareInfo
  )
{
  *CpuShareInfo = 0x12345678;
}

STATIC EFI_STATUS EFIAPI
MockGetVariable (
  CHAR16    *Name,
  EFI_GUID  *Guid,
  UINT32    *Attributes,
  UINTN     *DataSize,
  VOID      *Data
  )
{
  assert_int_equal (StrCmp (Name, mName), 0);
  assert_true (CompareGuid (Guid, mGuid));
  if (EFI_ERROR (mVariable.ReadStatus)) {
    return mVariable.ReadStatus;
  }

  if (!mVariable.Exists) {
    return EFI_NOT_FOUND;
  }

  if (*DataSize < mVariable.Size) {
    *DataSize = mVariable.Size;
    return EFI_BUFFER_TOO_SMALL;
  }

  // Copy exactly the stored size so ASan sees any undersized buffer.
  CopyMem (Data, mVariable.Data, mVariable.Size);
  *DataSize = mVariable.Size;
  if (Attributes != NULL) {
    *Attributes = mVariable.Attributes;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
MockSetVariable (
  CHAR16    *Name,
  EFI_GUID  *Guid,
  UINT32    Attributes,
  UINTN     DataSize,
  VOID      *Data
  )
{
  assert_int_equal (StrCmp (Name, mName), 0);
  assert_true (CompareGuid (Guid, mGuid));
  assert_true (DataSize <= sizeof (mVariable.Data));
  mVariable.Writes++;
  mVariable.Exists     = TRUE;
  mVariable.Attributes = Attributes;
  mVariable.Size       = DataSize;
  ZeroMem (mVariable.Data, sizeof (mVariable.Data));
  CopyMem (mVariable.Data, Data, DataSize);
  return EFI_SUCCESS;
}

STATIC EFI_RUNTIME_SERVICES  mRuntime = {
  .GetVariable = MockGetVariable,
  .SetVariable = MockSetVariable
};
STATIC EFI_BOOT_SERVICES     mBoot;
EFI_RUNTIME_SERVICES         *gRT = &mRuntime;
EFI_BOOT_SERVICES            *gBS = &mBoot;

STATIC VOID
UseVariable (
  CHAR16    *Name,
  EFI_GUID  *Guid
  )
{
  ZeroMem (&mVariable, sizeof (mVariable));
  mName = Name;
  mGuid = Guid;
}

STATIC VOID
StorePattern (
  UINTN  Size
  )
{
  UINTN  Index;

  // Never 0 or 1, so stored bytes cannot pass for defaults.
  assert_true (Size <= sizeof (mVariable.Data));
  for (Index = 0; Index < Size; Index++) {
    mVariable.Data[Index] = (UINT8)(0x80 | (Index & 0x7F));
  }

  mVariable.Exists     = TRUE;
  mVariable.Attributes = SETUP_ATTR;
  mVariable.Size       = Size;
}

typedef struct {
  CHAR16        *Name;
  EFI_GUID      *Guid;
  EFI_STATUS    (*Init)(
    VOID
    );
  UINTN         Size;
  UINTN         ShortSize;  // 0: the layout has no shorter non-empty size.
} SETUP_VARIABLE_CASE;

STATIC VOID
CheckVariable (
  CONST SETUP_VARIABLE_CASE  *Case,
  CONST VOID                 *Defaults
  )
{
  CONST UINTN  WrongSizes[] = { Case->ShortSize, sizeof (mVariable.Data) };
  UINT8        Before[sizeof (mVariable.Data)];
  UINTN        Index;

  // Absent, short and oversized: replaced by exact-size NV|BS defaults.
  for (Index = 0; Index <= ARRAY_SIZE (WrongSizes); Index++) {
    UseVariable (Case->Name, Case->Guid);
    if (Index > 0) {
      if (WrongSizes[Index - 1] == 0) {
        continue;
      }

      StorePattern (WrongSizes[Index - 1]);
    }

    assert_int_equal (Case->Init (), EFI_SUCCESS);
    assert_int_equal (mVariable.Writes, 1);
    assert_int_equal (mVariable.Attributes, SETUP_ATTR);
    assert_int_equal (mVariable.Size, Case->Size);
    assert_memory_equal (mVariable.Data, Defaults, Case->Size);
  }

  // Exact size: kept as stored.
  UseVariable (Case->Name, Case->Guid);
  StorePattern (Case->Size);
  CopyMem (Before, mVariable.Data, Case->Size);
  assert_int_equal (Case->Init (), EFI_SUCCESS);
  assert_int_equal (mVariable.Writes, 0);
  assert_memory_equal (mVariable.Data, Before, Case->Size);

  // Any other read error: returned, nothing written.
  UseVariable (Case->Name, Case->Guid);
  StorePattern (Case->Size);
  mVariable.ReadStatus = EFI_DEVICE_ERROR;
  assert_int_equal (Case->Init (), EFI_DEVICE_ERROR);
  assert_int_equal (mVariable.Writes, 0);
}

STATIC VOID
PlatformSetupMatrix (
  VOID  **State
  )
{
  // The short size is the retired 2025Q4 layout, which now gets defaults.
  STATIC CONST SETUP_VARIABLE_CASE  Case = {
    PLATFORM_SETUP_VAR, &gPlatformSetupVariableGuid, PlatformSetupVariableInit,
    sizeof (PLATFORM_SETUP_DATA), sizeof (PLATFORM_SETUP_DATA) - 4
  };
  PLATFORM_SETUP_DATA               Defaults;

  ZeroMem (&Defaults, sizeof (Defaults));
  ConstructSetupVariable (&Defaults);
  CheckVariable (&Case, &Defaults);
}

STATIC VOID
NetworkStackMatrix (
  VOID  **State
  )
{
  STATIC CONST SETUP_VARIABLE_CASE  Case = {
    NETWORK_STACK_VAR, &gEfiNetworkStackSetupGuid, NetworkStackVariableInit,
    sizeof (NETWORK_STACK), sizeof (NETWORK_STACK) - 2
  };
  STATIC CONST NETWORK_STACK        Defaults = { 1, 1, 1, 1, 1 };

  CheckVariable (&Case, &Defaults);
}

STATIC VOID
SystemTableMatrix (
  VOID  **State
  )
{
  STATIC CONST SETUP_VARIABLE_CASE  Case = {
    SYSTEM_TABLE_VAR, &gCixGlobalVariableGuid, SystemTableVariableInit,
    sizeof (SYSTEM_TABLE), 0
  };
  STATIC CONST SYSTEM_TABLE         Defaults = { 1 };

  CheckVariable (&Case, &Defaults);
}

STATIC VOID
TpmBackendIsPinned (
  VOID  **State
  )
{
  STATIC CONST UINTN               Sizes[] = { sizeof (PLATFORM_SETUP_DATA) - 4, sizeof (PLATFORM_SETUP_DATA) };
  STATIC CONFIG_PARAMS_DATA_BLOCK  Config;
  PLATFORM_SETUP_DATA              Stored;
  UINTN                            Index;

  //
  // Stored bytes are 0x80 | offset; every PCD builds as 1. A wrong-size
  // variable is replaced by defaults; an exact-size one is kept and still
  // feeds the other fields, but never the TPM backend.
  //
  for (Index = 0; Index < ARRAY_SIZE (Sizes); Index++) {
    UseVariable (PLATFORM_SETUP_VAR, &gPlatformSetupVariableGuid);
    StorePattern (Sizes[Index]);
    assert_int_equal (PlatformSetupVariableInit (), EFI_SUCCESS);
    CopyMem (&Stored, mVariable.Data, sizeof (Stored));
    assert_int_equal (Stored.TPMDeviceSelect == 1, Sizes[Index] != sizeof (Stored));

    ZeroMem (&Config, sizeof (Config));
    UpdateConfigParams (&Config);
    assert_int_equal (Config.Spi.TPMDeviceSelect, 1);
    assert_int_equal (Config.Misc.SmmuEnable, Stored.SmmuEnable);
  }
}

int
main (
  void
  )
{
  const struct CMUnitTest  Tests[] = {
    cmocka_unit_test (PlatformSetupMatrix),
    cmocka_unit_test (NetworkStackMatrix),
    cmocka_unit_test (SystemTableMatrix),
    cmocka_unit_test (TpmBackendIsPinned),
  };

  return cmocka_run_group_tests (Tests, NULL, NULL);
}
