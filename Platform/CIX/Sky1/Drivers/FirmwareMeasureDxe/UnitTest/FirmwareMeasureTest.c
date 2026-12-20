/** @file
  PCR0 firmware-volume measurement: production driver, real HOB walk and real
  event-record library; only the TCG2 transport, the revoke protocol and the
  console are mocked.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <cmocka.h>

#include "../FirmwareMeasureDxe.c"

#include <Library/TpmMeasurementLib.h>
#include <Protocol/Tcg2Protocol.h>
#include <Protocol/Tpm2Revoke.h>
#include <IndustryStandard/UefiTcgPlatform.h>

EFI_SYSTEM_TABLE   *gST;
EFI_BOOT_SERVICES  *gBS;
EFI_GUID           gEfiHobListGuid;
EFI_GUID           gEfiTcg2ProtocolGuid         = EFI_TCG2_PROTOCOL_GUID;
EFI_GUID           gEdkiiTpm2RevokeProtocolGuid = EDKII_TPM2_REVOKE_PROTOCOL_GUID;
extern VOID        *mHobList;

#define FV_SIZE  4096
#define MAX_LOG  4

STATIC CONST EFI_GUID  mFvMainName = {
  0x9a15aa37, 0xd555, 0x4a4e, { 0xb5, 0x41, 0x86, 0x39, 0x1f, 0xf6, 0x81, 0x64 }
};
STATIC CONST EFI_GUID  mOtherName = {
  0x1b6c3e0d, 0x52a4, 0x4d8b, { 0x9f, 0x10, 0x2e, 0x77, 0x41, 0x0c, 0x5a, 0x3d }
};

typedef struct {
  UINT32  PcrIndex;
  UINT32  EventType;
  UINT8   Event[sizeof (PLATFORM_FIRMWARE_BLOB2_STRUCT)];
  UINT32  EventSize;
  VOID    *Data;
  UINT64  DataSize;
} MEASUREMENT;

STATIC UINT64       mFd[FV_SIZE / sizeof (UINT64)];
STATIC UINT64       mFvMain[FV_SIZE / sizeof (UINT64)];
STATIC UINT64       mOther[FV_SIZE / sizeof (UINT64)];
STATIC UINT64       mHobs[64];
STATIC MEASUREMENT  mLog[MAX_LOG];
STATIC UINTN        mMeasurements;
STATIC EFI_STATUS   mMeasureStatus;
STATIC CHAR8        mSerial[512];

// Tcg2 as Tcg2Dxe reports it, and the platform's revoke protocol.
STATIC BOOLEAN      mTpmPresent;
STATIC BOOLEAN      mFailureRevokesInTcg2;
STATIC EFI_STATUS   mCapabilityStatus;
STATIC BOOLEAN      mRevokeInstalled;
STATIC EFI_STATUS   mRevokeStatus;
STATIC UINTN        mRevokes;
STATIC CONST CHAR8  *mRevokeReason;
STATIC EFI_STATUS   mRevokeFailure;
STATIC jmp_buf      mStop;
STATIC BOOLEAN      mStopped;

STATIC
EFI_STATUS
EFIAPI
Tcg2GetCapability (
  IN     EFI_TCG2_PROTOCOL                 *This,
  IN OUT EFI_TCG2_BOOT_SERVICE_CAPABILITY  *Capability
  )
{
  assert_int_equal (Capability->Size, sizeof (*Capability));
  memset ((UINT8 *)Capability + 1, 0, sizeof (*Capability) - 1);
  Capability->TPMPresentFlag = mTpmPresent;
  return mCapabilityStatus;
}

STATIC
EFI_STATUS
EFIAPI
RevokeForBoot (
  IN CONST CHAR8  *Reason,
  IN EFI_STATUS   Status
  )
{
  mRevokes++;
  mRevokeReason  = Reason;
  mRevokeFailure = Status;
  if (!EFI_ERROR (mRevokeStatus)) {
    mTpmPresent = FALSE;
  }

  return mRevokeStatus;
}

STATIC EFI_TCG2_PROTOCOL           mTcg2   = { Tcg2GetCapability };
STATIC EDKII_TPM2_REVOKE_PROTOCOL  mRevoke = { RevokeForBoot };

STATIC
EFI_STATUS
EFIAPI
LocateProtocol (
  IN  EFI_GUID  *Protocol,
  IN  VOID      *Registration,
  OUT VOID      **Interface
  )
{
  if (Protocol == &gEfiTcg2ProtocolGuid) {
    *Interface = &mTcg2;
    return EFI_SUCCESS;
  }

  assert_ptr_equal (Protocol, &gEdkiiTpm2RevokeProtocolGuid);
  if (!mRevokeInstalled) {
    return EFI_NOT_FOUND;
  }

  *Interface = &mRevoke;
  return EFI_SUCCESS;
}

STATIC EFI_BOOT_SERVICES  mBootServices = { .LocateProtocol = LocateProtocol };

VOID
EFIAPI
CpuDeadLoop (
  VOID
  )
{
  mStopped = TRUE;
  longjmp (mStop, 1);
}

EFI_STATUS
EFIAPI
TpmMeasureAndLogData (
  IN UINT32  PcrIndex,
  IN UINT32  EventType,
  IN VOID    *EventLog,
  IN UINT32  LogLen,
  IN VOID    *HashData,
  IN UINT64  HashDataLen
  )
{
  MEASUREMENT  *Entry;

  assert_true (mMeasurements < MAX_LOG);
  assert_true (LogLen <= sizeof (Entry->Event));
  Entry            = &mLog[mMeasurements++];
  Entry->PcrIndex  = PcrIndex;
  Entry->EventType = EventType;
  Entry->EventSize = LogLen;
  Entry->Data      = HashData;
  Entry->DataSize  = HashDataLen;
  memcpy (Entry->Event, EventLog, LogLen);
  if (EFI_ERROR (mMeasureStatus) && mFailureRevokesInTcg2) {
    mTpmPresent = FALSE;
  }

  return mMeasureStatus;
}

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  size_t  Used = strlen (mSerial);

  assert_true (Used + NumberOfBytes < sizeof (mSerial));
  memcpy (mSerial + Used, Buffer, NumberOfBytes);
  mSerial[Used + NumberOfBytes] = 0;
  return NumberOfBytes;
}

UINTN
EFIAPI
Print (
  IN CONST CHAR16  *Format,
  ...
  )
{
  fail_msg ("no console exists during DXE dispatch in these tests");
  return 0;
}

EFI_STATUS
EFIAPI
EfiGetSystemConfigurationTable (
  IN  EFI_GUID  *TableGuid,
  OUT VOID      **Table
  )
{
  fail_msg ("the HOB list is installed directly");
  return EFI_NOT_FOUND;
}

/** A minimal volume whose extension header names it, as GenFv emits. **/
STATIC
EFI_PHYSICAL_ADDRESS
MakeVolume (
  OUT UINT64          *Buffer,
  IN  CONST EFI_GUID  *Name
  )
{
  EFI_FIRMWARE_VOLUME_HEADER      *Header;
  EFI_FIRMWARE_VOLUME_EXT_HEADER  *Ext;

  memset (Buffer, 0xA5, FV_SIZE);
  Header                  = (EFI_FIRMWARE_VOLUME_HEADER *)Buffer;
  Header->Signature       = EFI_FVH_SIGNATURE;
  Header->FvLength        = FV_SIZE;
  Header->HeaderLength    = sizeof (*Header);
  Header->ExtHeaderOffset = sizeof (*Header);
  Ext                     = (EFI_FIRMWARE_VOLUME_EXT_HEADER *)((UINT8 *)Buffer + Header->ExtHeaderOffset);
  Ext->FvName             = *Name;
  Ext->ExtHeaderSize      = sizeof (*Ext);
  return (EFI_PHYSICAL_ADDRESS)(UINTN)Buffer;
}

STATIC
UINT8 *
AddHob (
  IN UINT8   *Cursor,
  IN UINT16  Type,
  IN UINT16  Length
  )
{
  EFI_HOB_GENERIC_HEADER  *Header = (EFI_HOB_GENERIC_HEADER *)Cursor;

  assert_true (Cursor + Length <= (UINT8 *)mHobs + sizeof (mHobs));
  memset (Cursor, 0, Length);
  Header->HobType   = Type;
  Header->HobLength = Length;
  return Cursor;
}

/** The FD's volume HOB, then one FV2 HOB per extracted volume. **/
STATIC
VOID
InstallHobs (
  IN UINTN  ExtractedVolumes
  )
{
  UINT8                      *Cursor = (UINT8 *)mHobs;
  EFI_HOB_FIRMWARE_VOLUME    *Fd;
  EFI_HOB_FIRMWARE_VOLUME2   *Fv2;
  UINT64                     *Buffers[] = { mFvMain, mOther };
  CONST EFI_GUID             *Names[]   = { &mFvMainName, &mOtherName };
  UINTN                      Index;

  Fd              = (EFI_HOB_FIRMWARE_VOLUME *)AddHob (Cursor, EFI_HOB_TYPE_FV, sizeof (*Fd));
  Fd->BaseAddress = MakeVolume (mFd, &mOtherName);
  Fd->Length      = FV_SIZE;
  Cursor         += sizeof (*Fd);
  for (Index = 0; Index < ExtractedVolumes; Index++) {
    Fv2              = (EFI_HOB_FIRMWARE_VOLUME2 *)AddHob (Cursor, EFI_HOB_TYPE_FV2, sizeof (*Fv2));
    Fv2->BaseAddress = MakeVolume (Buffers[Index], Names[Index]);
    Fv2->Length      = FV_SIZE;
    Fv2->FvName      = *Names[Index];
    Cursor          += sizeof (*Fv2);
  }

  AddHob (Cursor, EFI_HOB_TYPE_END_OF_HOB_LIST, sizeof (EFI_HOB_GENERIC_HEADER));
  mHobList = mHobs;
}

STATIC
int
Reset (
  void  **State
  )
{
  memset (mLog, 0, sizeof (mLog));
  mMeasurements         = 0;
  mMeasureStatus        = EFI_SUCCESS;
  mSerial[0]            = 0;
  gST                   = NULL;
  gBS                   = &mBootServices;
  mTpmPresent           = TRUE;
  mFailureRevokesInTcg2 = FALSE;
  mCapabilityStatus     = EFI_SUCCESS;
  mRevokeInstalled      = TRUE;
  mRevokeStatus         = EFI_SUCCESS;
  mRevokes              = 0;
  mRevokeReason         = NULL;
  mRevokeFailure        = EFI_SUCCESS;
  mStopped              = FALSE;
  return 0;
}

/** One revoke for Failure, its reason on the console, and boot continues. **/
STATIC
VOID
AssertRevokedOnce (
  IN EFI_STATUS  Failure
  )
{
  assert_false (mStopped);
  assert_int_equal (mRevokes, 1);
  assert_int_equal (mRevokeFailure, Failure);
  assert_non_null (mRevokeReason);
  assert_non_null (strstr (mSerial, mRevokeReason));
  assert_non_null (strstr (mSerial, "TPM revoked for this boot, continuing"));
  assert_false (mTpmPresent);
}

STATIC
VOID
AssertBlob2 (
  IN CONST MEASUREMENT     *Entry,
  IN CONST UINT64          *Volume,
  IN CONST CHAR8           *Description
  )
{
  CONST PLATFORM_FIRMWARE_BLOB2_STRUCT  *Blob = (CONST PLATFORM_FIRMWARE_BLOB2_STRUCT *)Entry->Event;

  assert_int_equal (Entry->PcrIndex, 0);
  assert_int_equal (Entry->EventType, EV_EFI_PLATFORM_FIRMWARE_BLOB2);
  assert_int_equal (Entry->EventSize, sizeof (*Blob));
  assert_int_equal (strcasecmp ((CONST char *)Blob->BlobDescription, Description), 0);
  assert_int_equal (Blob->BlobBase, (UINTN)Volume);
  assert_int_equal (Blob->BlobLength, FV_SIZE);
  // PCR0 receives the digest of the whole volume, as built.
  assert_ptr_equal (Entry->Data, Volume);
  assert_int_equal (Entry->DataSize, FV_SIZE);
}

STATIC
void
ExtractedVolumesOnly (
  void  **State
  )
{
  InstallHobs (2);
  assert_int_equal (FirmwareMeasureDxeEntryPoint (NULL, NULL), EFI_SUCCESS);
  // The FD stays out: PrePi runs in place there and writes its globals.
  assert_int_equal (mMeasurements, 2);
  AssertBlob2 (&mLog[0], mFvMain, "Fv(9a15aa37-d555-4a4e-b541-86391ff68164)");
  AssertBlob2 (&mLog[1], mOther, "Fv(1b6c3e0d-52a4-4d8b-9f10-2e77410c5a3d)");
  assert_string_equal (mSerial, "");
  assert_int_equal (mRevokes, 0);
  assert_true (mTpmPresent);
}

STATIC
void
NoExtractedVolumeRevokes (
  void  **State
  )
{
  InstallHobs (0);
  assert_int_equal (FirmwareMeasureDxeEntryPoint (NULL, NULL), EFI_NOT_FOUND);
  assert_int_equal (mMeasurements, 0);
  AssertRevokedOnce (EFI_NOT_FOUND);
  assert_non_null (strstr (mRevokeReason, "no extracted firmware volume"));
}

STATIC
void
MeasurementFailureRevokes (
  void  **State
  )
{
  // Tcg2 still reports the TPM, or cannot say: PCR0 is unproven either way.
  CONST EFI_STATUS  CapabilityStatus[] = { EFI_SUCCESS, EFI_DEVICE_ERROR };
  UINTN             Row;

  for (Row = 0; Row < ARRAY_SIZE (CapabilityStatus); Row++) {
    Reset (State);
    InstallHobs (2);
    mMeasureStatus    = EFI_DEVICE_ERROR;
    mCapabilityStatus = CapabilityStatus[Row];
    assert_int_equal (FirmwareMeasureDxeEntryPoint (NULL, NULL), EFI_DEVICE_ERROR);
    // The first failure ends the walk: later extends would be refused.
    assert_int_equal (mMeasurements, 1);
    AssertRevokedOnce (EFI_DEVICE_ERROR);
    assert_non_null (strstr (mRevokeReason, "measurement failed"));
  }
}

STATIC
void
MeasurementFailureAlreadyRevoked (
  void  **State
  )
{
  // Tcg2Dxe revoked the TPM inside the failed extend and reports it absent.
  InstallHobs (2);
  mMeasureStatus        = EFI_DEVICE_ERROR;
  mFailureRevokesInTcg2 = TRUE;
  assert_int_equal (FirmwareMeasureDxeEntryPoint (NULL, NULL), EFI_DEVICE_ERROR);
  assert_int_equal (mMeasurements, 1);
  assert_false (mStopped);
  assert_int_equal (mRevokes, 0);
  assert_non_null (strstr (mSerial, "TPM revoked for this boot, continuing"));
}

STATIC
void
UnrevokableTpmStops (
  void  **State
  )
{
  // Rows: no FV with the protocol missing or refusing, then the same for a
  // failed extend.
  CONST struct {
    UINTN         Volumes;
    BOOLEAN       Installed;
    EFI_STATUS    RevokeStatus;
  }      Rows[] = {
    { 0, FALSE, EFI_SUCCESS       },
    { 0, TRUE,  EFI_ACCESS_DENIED },
    { 2, FALSE, EFI_SUCCESS       },
    { 2, TRUE,  EFI_ACCESS_DENIED },
  };
  UINTN  Row;

  for (Row = 0; Row < ARRAY_SIZE (Rows); Row++) {
    Reset (State);
    InstallHobs (Rows[Row].Volumes);
    mMeasureStatus   = EFI_DEVICE_ERROR;
    mRevokeInstalled = Rows[Row].Installed;
    mRevokeStatus    = Rows[Row].RevokeStatus;
    if (setjmp (mStop) == 0) {
      FirmwareMeasureDxeEntryPoint (NULL, NULL);
    }

    assert_true (mStopped);
    assert_int_equal (mRevokes, Rows[Row].Installed ? 1 : 0);
    assert_non_null (strstr (mSerial, "stopping"));
    assert_null (strstr (mSerial, "continuing"));
  }
}

int
main (
  void
  )
{
  const struct CMUnitTest  Tests[] = {
    cmocka_unit_test_setup (ExtractedVolumesOnly,             Reset),
    cmocka_unit_test_setup (NoExtractedVolumeRevokes,         Reset),
    cmocka_unit_test_setup (MeasurementFailureRevokes,        Reset),
    cmocka_unit_test_setup (MeasurementFailureAlreadyRevoked, Reset),
    cmocka_unit_test_setup (UnrevokableTpmStops,              Reset),
  };

  return cmocka_run_group_tests (Tests, NULL, NULL);
}
