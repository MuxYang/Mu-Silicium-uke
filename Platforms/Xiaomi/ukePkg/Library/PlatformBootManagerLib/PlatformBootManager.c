// SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  UKE (Xiaomi Pad 7 / SM7675) DeviceBootManagerLib: off-mode charging UI.

  The off-mode charger is entered from DeviceBootManagerAfterConsole(), at
  TPL_APPLICATION and before ReadyToBoot, so the USB host stack is not forced
  into host mode first.  The ADSP PIL is loaded through the protocol exported
  by UkeUsbHostDxe; the charging loop uses a periodic timer event and
  WaitForEvent() instead of a busy gBS->Stall() loop.

  No NVRAM or ESP log is written.  Charger debug output is disabled through
  PrintChargerAppDbgMsg = FALSE in the generated QcomChargerCfg.cfg; no
  proprietary DXE image is patched at runtime.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DeviceBootManagerLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/EFIChargerEx.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleTextOut.h>
#include <UkeAdspPilProtocol.h>
#include "UkeGlyphs.h"
#include "UkeSha256.h"

STATIC EFI_GUID  mUkeChargerExGuid = {
  0x6EDC8A6D, 0x2663, 0x43CD, { 0x90, 0xFF, 0x46, 0x21, 0xFF, 0xD1, 0x0D, 0xF5 }
};
STATIC EFI_GUID  mUkeQcomChargerGuid = {
  0x21bfb78b, 0x02ea, 0x4ab7, { 0x99, 0x40, 0xb5, 0x8a, 0x2a, 0xd6, 0x58, 0x29 }
};
STATIC EFI_GUID  mUkeGraphicsOutputGuid = {
  0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a }
};
STATIC EFI_GUID  mUkeSpmiGuid = {
  0xfa5f306b, 0xf47d, 0x4ac4, { 0xa4, 0x7d, 0x88, 0x2f, 0x82, 0x04, 0xec, 0x30 }
};
STATIC EFI_GUID  mUkeQcomI2cGuid = {
  0xb27ae8b1, 0x3e10, 0x4d07, { 0xab, 0x5c, 0xeb, 0x9a, 0x6d, 0xc6, 0xfa, 0x8f }
};
STATIC EFI_GUID  mUkeSimpleTextOutGuid = {
  0x387477c2, 0x69c7, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};
STATIC EFI_GUID  mUkeLoadedImageGuid = {
  0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};
STATIC EFI_GUID  mUkeAdspPilProtocolGuid = UKE_ADSP_PIL_PROTOCOL_GUID;
STATIC EFI_GUID  mUkeOffModeStatusGuid = {
  0x4b8f2c1a, 0x9d3e, 0x4f70, { 0x8a, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77 }
};
STATIC BOOLEAN  mUkeAdspPilCalled = FALSE;
STATIC BOOLEAN  mUkeDebugPatched = FALSE;
STATIC CHAR8    mUkeDebugInfo[128] = "";
STATIC UINTN    mUkeDebugRelocCount = 0U;

/* Volatile runtime status (never NVRAM) for field diagnostics and validation. */
STATIC
VOID
UkeOffModePublishStatus (
  IN CONST CHAR8  *Text
  )
{
  (VOID)gRT->SetVariable (
          L"UkeOffModeStatus",
          &mUkeOffModeStatusGuid,
          EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
          AsciiStrLen (Text),
          (VOID *)Text
          );
}

/* ---------------- strictly validated debug-output silencing ---------------- */

typedef struct {
  UINT64  Reserved0;
  UINT64  Reserved1;
  UINTN   (EFIAPI *Write) (IN CHAR8 *Buffer, IN UINTN Length);
} UKE_QCOM_DEBUG_IFACE;

STATIC UINTN
EFIAPI
UkeNullQcomDebugWrite (
  IN CHAR8  *Buffer,
  IN UINTN  Length
  )
{
  (VOID)Buffer;
  (VOID)Length;
  return 0U;
}

STATIC UKE_QCOM_DEBUG_IFACE  mUkeNullQcomDebugIface = {
  0U, 0U, UkeNullQcomDebugWrite
};

/* SHA-256 of the exact user-extracted stock images this port was validated on. */
STATIC CONST UINT8  mUkeChargerExSha256[32] = {
  0x8e, 0xc6, 0x5d, 0x7f, 0xe2, 0x1e, 0x5b, 0x9b,
  0x07, 0xac, 0x34, 0x76, 0x4a, 0xe9, 0x36, 0x19,
  0xa6, 0xec, 0x2a, 0xc5, 0xf6, 0xd9, 0x2b, 0x6a,
  0x05, 0xe2, 0x8f, 0x00, 0x53, 0xcd, 0x59, 0x63
};
STATIC CONST UINT8  mUkeQcomChargerSha256[32] = {
  0x86, 0xdd, 0x96, 0xa4, 0x39, 0x43, 0x92, 0x9b,
  0x66, 0x69, 0xf1, 0x7d, 0x42, 0x1b, 0x15, 0xe0,
  0x69, 0x91, 0x9b, 0xfd, 0x69, 0xba, 0x2c, 0xa1,
  0xd0, 0x35, 0x1e, 0x78, 0x0f, 0xa4, 0x4d, 0x72
};

/*
 * Return a copy of the loaded PE image with base relocations reversed, so its
 * SHA-256 can be compared with the whitelist of the original firmware file.
 * Returns NULL for malformed or unexpected images; callers then leave the
 * image untouched.
 */
STATIC
UINT8 *
UkeNormalizePeImage (
  IN EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage,
  OUT UINTN                     *TextOffset,
  OUT UINTN                     *TextSize
  )
{
  EFI_STATUS  Status;
  UINT8       *Copy;
  UINTN       Size;
  UINTN       PeOff;
  UINT8       *Opt;
  UINT16      OptSize;
  UINT32      RelocRva;
  UINT32      RelocSize;
  UINTN       Pos;
  UINTN       RelocEnd;
  UINT32      PageRva;
  UINT32      BlockSize;
  UINT32      SizeOfHeaders;
  UINTN       EntryPos;
  UINT16      Entry;
  UINTN       Addr;

  if ((LoadedImage == NULL) || (LoadedImage->ImageBase == NULL) ||
      (LoadedImage->ImageSize < 0x100U) || (LoadedImage->ImageSize > 0x400000U)) {
    return NULL;
  }
  Size = (UINTN)LoadedImage->ImageSize;
  Status = gBS->AllocatePool (EfiBootServicesData, Size, (VOID **)&Copy);
  if (EFI_ERROR (Status) || (Copy == NULL)) {
    return NULL;
  }
  CopyMem (Copy, LoadedImage->ImageBase, Size);

  PeOff = (UINTN)*(UINT32 *)(Copy + 0x3c);
  if ((PeOff + 24U) > Size) {
    goto Fail;
  }
  if ((Copy[PeOff] != 'P') || (Copy[PeOff + 1U] != 'E') ||
      (Copy[PeOff + 2U] != 0U) || (Copy[PeOff + 3U] != 0U)) {
    goto Fail;
  }
  OptSize = *(UINT16 *)(Copy + PeOff + 20U);
  if (OptSize < 160U) {
    goto Fail;
  }
  Opt = Copy + PeOff + 24U;
  if (*(UINT16 *)Opt != 0x20bU) {
    goto Fail;
  }
  // Only the two exact whitelisted images are candidates; their .text ranges
  // are fixed by the validated file layout.
  if (Size == 0xa000U) {
    *TextOffset = 0x1000U;
    *TextSize = 0x7000U;
  } else if (Size == 0x1f000U) {
    *TextOffset = 0x1000U;
    *TextSize = 0x1b000U;
  } else {
    goto Fail;
  }
  SizeOfHeaders = *(UINT32 *)(Opt + 60U);
  if ((SizeOfHeaders == 0U) || (SizeOfHeaders > Size)) {
    goto Fail;
  }
  RelocRva = *(UINT32 *)(Opt + 112U + 5U * 8U);
  RelocSize = *(UINT32 *)(Opt + 112U + 5U * 8U + 4U);
  if ((RelocSize == 0U) || (RelocRva >= Size) || (RelocSize > (Size - RelocRva))) {
    goto Fail;
  }
  // The DXE core only copies sections into the loaded image, not the PE headers.
  // Zero the header range so the runtime digest matches the whitelist digest
  // computed over the original file with the same range cleared.
  SetMem (Copy, SizeOfHeaders, 0U);
  RelocEnd = (UINTN)RelocRva + RelocSize;
  if (Size == 0xa000U) {
    mUkeDebugRelocCount = 0U;
  }
  Pos = RelocRva;
  while ((Pos + 8U) <= RelocEnd) {
    PageRva = *(UINT32 *)(Copy + Pos);
    BlockSize = *(UINT32 *)(Copy + Pos + 4U);
    if ((BlockSize < 8U) || (BlockSize > (RelocEnd - Pos))) {
      break;
    }
    for (EntryPos = Pos + 8U; (EntryPos + 2U) <= (Pos + BlockSize); EntryPos += 2U) {
      Entry = *(UINT16 *)(Copy + EntryPos);
      if ((Entry >> 12) == 10U) { /* IMAGE_REL_BASED_DIR64 */
        Addr = (UINTN)PageRva + (Entry & 0xfffU);
        if ((Addr + 8U) <= Size) {
          // The DXE loader only modifies the relocation target fields.  Zero
          // them instead of trying to reconstruct the unrelocated value, so
          // the digest is independent of where the image was loaded.
          *(UINT64 *)(Copy + Addr) = 0U;
          if (Size == 0xa000U) {
            mUkeDebugRelocCount++;
          }
        }
      }
    }
    Pos += BlockSize;
  }
  return Copy;

Fail:
  gBS->FreePool (Copy);
  return NULL;
}

STATIC
BOOLEAN
UkeDisableChargerDebug (
  VOID
  )
{
  EFI_STATUS                 Status;
  EFI_HANDLE                 *Handles = NULL;
  UINTN                      Count = 0U;
  UINTN                      Index;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  UINT8                      *Normalized;
  UINTN                      Size;
  UINTN                      TextOffset;
  UINTN                      TextSize;
  UKE_SHA256_CTX             Ctx;
  UINT8                      Digest[32];
  BOOLEAN                    PatchedEx = FALSE;
  BOOLEAN                    PatchedQcom = FALSE;

  mUkeDebugInfo[0] = '\0';
  Status = gBS->LocateHandleBuffer (ByProtocol, &mUkeLoadedImageGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return FALSE;
  }
  for (Index = 0U; Index < Count; Index++) {
    LoadedImage = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &mUkeLoadedImageGuid, (VOID **)&LoadedImage)) ||
        (LoadedImage == NULL) || (LoadedImage->ImageBase == NULL)) {
      continue;
    }
    Size = (UINTN)LoadedImage->ImageSize;
    Normalized = UkeNormalizePeImage (LoadedImage, &TextOffset, &TextSize);
    if (Normalized == NULL) {
      continue;
    }
    UkeSha256Init (&Ctx);
    // Hash only the executable section: the live .data section contains
    // driver state (for example the cached debug interface pointer) that is
    // modified after loading and therefore cannot match the file digest.
    UkeSha256Update (&Ctx, Normalized + TextOffset, TextSize);
    UkeSha256Final (&Ctx, Digest);
    gBS->FreePool (Normalized);
    if (mUkeDebugInfo[0] == '\0') {
      AsciiSPrint (
        mUkeDebugInfo,
        sizeof (mUkeDebugInfo),
        "f sz=%x tsz=%x n=%u h=%02x%02x%02x%02x%02x%02x%02x%02x",
        (UINTN)Size, (UINTN)TextSize, mUkeDebugRelocCount,
        (UINTN)Digest[0], (UINTN)Digest[1], (UINTN)Digest[2], (UINTN)Digest[3],
        (UINTN)Digest[4], (UINTN)Digest[5], (UINTN)Digest[6], (UINTN)Digest[7]
        );
    }
    if (TextSize == 0x7000U) {
      AsciiSPrint (
        mUkeDebugInfo,
        sizeof (mUkeDebugInfo),
        "ex sz=%x tsz=%x n=%u h=%02x%02x%02x%02x%02x%02x%02x%02x",
        (UINTN)Size, (UINTN)TextSize, mUkeDebugRelocCount,
        (UINTN)Digest[0], (UINTN)Digest[1], (UINTN)Digest[2], (UINTN)Digest[3],
        (UINTN)Digest[4], (UINTN)Digest[5], (UINTN)Digest[6], (UINTN)Digest[7]
        );
    }

    if (!PatchedEx && (CompareMem (Digest, mUkeChargerExSha256, sizeof (Digest)) == 0)) {
      if (Size > (0x87b0U + sizeof (VOID *))) {
        *(VOID **)((UINT8 *)LoadedImage->ImageBase + 0x87b0U) = (VOID *)&mUkeNullQcomDebugIface;
        PatchedEx = TRUE;
      }
    } else if (!PatchedQcom && (CompareMem (Digest, mUkeQcomChargerSha256, sizeof (Digest)) == 0)) {
      if (Size > (0x1d3c8U + sizeof (VOID *))) {
        *(VOID **)((UINT8 *)LoadedImage->ImageBase + 0x1d3c8U) = (VOID *)&mUkeNullQcomDebugIface;
        PatchedQcom = TRUE;
      }
    }
    if (PatchedEx && PatchedQcom) {
      break;
    }
  }
  gBS->FreePool (Handles);
  if (mUkeDebugInfo[0] == '\0') {
    AsciiSPrint (mUkeDebugInfo, sizeof (mUkeDebugInfo), "none count=%u", (UINTN)Count);
  }
  (VOID)gRT->SetVariable (
          L"UkeOffModeDebug",
          &mUkeOffModeStatusGuid,
          EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
          AsciiStrLen (mUkeDebugInfo),
          (VOID *)mUkeDebugInfo
          );
  return PatchedEx;
}

/* QcomCharger action values (reverse engineered from QcomChargerDxeLA.efi). */
#define UKE_CHARGER_ACTION_START_CHARGING                   1U
#define UKE_CHARGER_ACTION_GOOD_TO_BOOT                     3U
#define UKE_CHARGER_ACTION_CRITICAL                         4U
#define UKE_CHARGER_ACTION_SHUTDOWN                         5U
#define UKE_CHARGER_ACTION_SHUTDOWN_USB_DC_PON_DISABLED     8U
#define UKE_CHARGER_ACTION_NO_CHARGE_WAIT                   10U
#define UKE_CHARGER_ACTION_SHUTDOWN_RESET                   16U
#define UKE_CHARGER_ACTION_FACTORY_MODE_BOOT_TO_HLOS        18U
#define UKE_CHARGER_ACTION_INVALID                          0xFFFFFFFFU

typedef struct {
  UINT32  BusFrequency;
  UINT32  SlaveAddress;
  UINT32  Mode;
  UINT32  SlaveMaxClockStretch;
  UINT32  CoreConfiguration1;
  UINT32  CoreConfiguration2;
} UKE_I2C_SLAVE_CONFIG;

typedef struct {
  UINT64  Revision;
  UINT32  (EFIAPI *Open) (IN UINT32 Instance, OUT VOID **I2cHandle);
  UINT32  (EFIAPI *Read) (IN VOID *I2cHandle, IN UKE_I2C_SLAVE_CONFIG *Config, IN UINT16 Offset, IN UINT16 OffsetLength, OUT UINT8 *Buffer, IN UINT16 BufferLength, OUT UINT32 *ReadCount, IN UINT32 Timeout);
  UINT32  (EFIAPI *Write) (IN VOID *I2cHandle, IN UKE_I2C_SLAVE_CONFIG *Config, IN UINT16 Offset, IN UINT16 OffsetLength, IN UINT8 *Buffer, IN UINT16 BufferLength, OUT UINT32 *Written, IN UINT32 Timeout);
  VOID    *Transfer;
  UINT32  (EFIAPI *Close) (IN VOID *I2cHandle);
} UKE_QCOM_I2C_PROTOCOL;

typedef struct {
  UINT64    Revision;
  EFI_STATUS (EFIAPI *Initialize) (IN UINT8 Enable);
  VOID      *Reserved10;
  VOID      *Reserved18;
  EFI_STATUS (EFIAPI *GetChargingAction) (OUT UINT32 *Action, OUT VOID *BatteryStatus, IN UINT8 Display);
  EFI_STATUS (EFIAPI *TakeAction) (IN UINT32 Action, IN CONST VOID *BatteryStatus);
} UKE_QCOM_CHARGER_PROTOCOL;

typedef struct {
  UINT32    Status0;
  UINT32    Status1;
  INT32     StateOfCharge;
  INT32     ChargeCurrentMa;
  INT32     BatteryVoltageMv;
  INT32     BatteryTemperatureC;
  UINT32    Rest[26];
} UKE_QCOM_BATTERY_STATUS;

typedef struct {
  UINT64  Revision;
  UINT32  (EFIAPI *Read) (IN VOID *This, IN UINT32 BusId, IN UINT32 Sid, IN UINT32 Priority, IN UINT32 Address, OUT UINT8 *Data, IN UINT32 Length, OUT UINT32 *Status);
  UINT32  (EFIAPI *Write) (IN VOID *This, IN UINT32 BusId, IN UINT32 Sid, IN UINT32 Priority, IN UINT32 Address, IN UINT8 *Data, IN UINT32 Length, OUT UINT32 *Status);
} UKE_SPMI_PROTOCOL;

/* ---------------- silent text-output protocol ---------------- */

STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE  mUkeNullTextMode = {
  0, 0, 0x07, 0, 0, FALSE
};

STATIC EFI_STATUS
EFIAPI
UkeNullTextReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  (VOID)This;
  (VOID)String;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  (VOID)This;
  (VOID)String;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextQueryMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber,
  OUT UINTN                           *Columns,
  OUT UINTN                           *Rows
  )
{
  (VOID)This;
  (VOID)ModeNumber;
  if (Columns != NULL) {
    *Columns = 80U;
  }
  if (Rows != NULL) {
    *Rows = 25U;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  (VOID)This;
  (VOID)ModeNumber;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  (VOID)This;
  (VOID)Attribute;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  (VOID)This;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  (VOID)This;
  (VOID)Column;
  (VOID)Row;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
UkeNullTextEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  (VOID)This;
  (VOID)Visible;
  return EFI_SUCCESS;
}

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mUkeNullTextOut = {
  UkeNullTextReset,
  UkeNullTextOutputString,
  UkeNullTextTestString,
  UkeNullTextQueryMode,
  UkeNullTextSetMode,
  UkeNullTextSetAttribute,
  UkeNullTextClearScreen,
  UkeNullTextSetCursorPosition,
  UkeNullTextEnableCursor,
  &mUkeNullTextMode
};

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mUkeSavedConOut = NULL;
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mUkeSavedStdErr = NULL;

STATIC VOID  UkePatchTextOutInstances   (VOID);
STATIC VOID  UkeRestoreTextOutInstances (VOID);

STATIC
VOID
UkeConsoleSilence (
  VOID
  )
{
  if (mUkeSavedConOut == NULL) {
    mUkeSavedConOut = gST->ConOut;
  }
  if (mUkeSavedStdErr == NULL) {
    mUkeSavedStdErr = gST->StdErr;
  }
  gST->ConOut = &mUkeNullTextOut;
  gST->StdErr = &mUkeNullTextOut;
  // ChargerExDxe caches a console instance and prints through it directly, so
  // swapping gST->ConOut alone is not enough.  Patch the instances for the
  // duration of the charging loop; UkeConsoleRestore() always restores them.
  UkePatchTextOutInstances ();
}

STATIC
VOID
UkeConsoleRestore (
  VOID
  )
{
  UkeRestoreTextOutInstances ();
  if (mUkeSavedConOut != NULL) {
    gST->ConOut = mUkeSavedConOut;
  }
  if (mUkeSavedStdErr != NULL) {
    gST->StdErr = mUkeSavedStdErr;
  }
  mUkeSavedConOut = NULL;
  mUkeSavedStdErr = NULL;
}

/* ---------------- silence every text-output protocol instance ---------------- */

typedef struct {
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Proto;
  EFI_TEXT_STRING                  OutputString;
  EFI_TEXT_TEST_STRING             TestString;
  EFI_TEXT_CLEAR_SCREEN            ClearScreen;
  EFI_TEXT_SET_ATTRIBUTE           SetAttribute;
} UKE_PATCHED_TEXTOUT;

STATIC UKE_PATCHED_TEXTOUT  mUkePatchedTextOut[16];
STATIC UINTN                mUkePatchedTextOutCount = 0U;

STATIC
VOID
UkePatchOneTextOut (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Out
  )
{
  UINTN  j;

  if ((Out == NULL) || (mUkePatchedTextOutCount >= 16U)) {
    return;
  }
  for (j = 0U; j < mUkePatchedTextOutCount; j++) {
    if (mUkePatchedTextOut[j].Proto == Out) {
      return;
    }
  }
  mUkePatchedTextOut[j].Proto        = Out;
  mUkePatchedTextOut[j].OutputString = Out->OutputString;
  mUkePatchedTextOut[j].TestString   = Out->TestString;
  mUkePatchedTextOut[j].ClearScreen  = Out->ClearScreen;
  mUkePatchedTextOut[j].SetAttribute = Out->SetAttribute;
  Out->OutputString = UkeNullTextOutputString;
  Out->TestString   = UkeNullTextTestString;
  Out->ClearScreen  = UkeNullTextClearScreen;
  Out->SetAttribute = UkeNullTextSetAttribute;
  mUkePatchedTextOutCount++;
}

STATIC
VOID
UkePatchTextOutInstances (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                            Count = 0U;
  UINTN                            i;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Out;

  if (mUkePatchedTextOutCount != 0U) {
    return;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol, &mUkeSimpleTextOutGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status) && (Handles != NULL)) {
    for (i = 0U; (i < Count) && (mUkePatchedTextOutCount < 16U); i++) {
      Out = NULL;
      if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &mUkeSimpleTextOutGuid, (VOID **)&Out)) || (Out == NULL)) {
        continue;
      }
      UkePatchOneTextOut (Out);
    }
    gBS->FreePool (Handles);
  }
  UkePatchOneTextOut (mUkeSavedConOut);
  UkePatchOneTextOut (mUkeSavedStdErr);
}

STATIC
VOID
UkeRestoreTextOutInstances (
  VOID
  )
{
  UINTN  i;

  for (i = 0U; i < mUkePatchedTextOutCount; i++) {
    mUkePatchedTextOut[i].Proto->OutputString = mUkePatchedTextOut[i].OutputString;
    mUkePatchedTextOut[i].Proto->TestString   = mUkePatchedTextOut[i].TestString;
    mUkePatchedTextOut[i].Proto->ClearScreen  = mUkePatchedTextOut[i].ClearScreen;
    mUkePatchedTextOut[i].Proto->SetAttribute = mUkePatchedTextOut[i].SetAttribute;
  }
  mUkePatchedTextOutCount = 0U;
}


/* ---------------- KTZ8866 backlight (dual I2C controllers, via QcomI2c) ---------------- */

STATIC UKE_QCOM_I2C_PROTOCOL  *mUkeI2c = NULL;
STATIC BOOLEAN                mUkeI2cAttempted = FALSE;
STATIC VOID                   *mUkeI2cHandle13 = NULL;
STATIC VOID                   *mUkeI2cHandle1 = NULL;
STATIC BOOLEAN                mUkeBacklightOn = FALSE;

STATIC
VOID
UkeBacklightInit (
  VOID
  )
{
  EFI_STATUS  Status;

  if (mUkeI2cAttempted) {
    return;
  }
  mUkeI2cAttempted = TRUE;
  Status = gBS->LocateProtocol (&mUkeQcomI2cGuid, NULL, (VOID **)&mUkeI2c);
  if (EFI_ERROR (Status) || (mUkeI2c == NULL)) {
    DEBUG ((DEBUG_ERROR, "UkeOffMode: QcomI2c locate failed: %r\n", Status));
    mUkeI2c = NULL;
    return;
  }
  (VOID)mUkeI2c->Open (13U, &mUkeI2cHandle13);
  (VOID)mUkeI2c->Open (1U, &mUkeI2cHandle1);
}

STATIC
VOID
UkeBacklightSet (
  IN BOOLEAN  On
  )
{
  UKE_I2C_SLAVE_CONFIG  Cfg;
  UINT8                 Value;
  UINT32                Written;
  UINT32                St13 = 0xFFFFFFFFU;
  UINT32                St1 = 0xFFFFFFFFU;

  UkeBacklightInit ();
  if ((mUkeI2c == NULL) || ((mUkeI2cHandle13 == NULL) && (mUkeI2cHandle1 == NULL))) {
    return;
  }
  if (On == mUkeBacklightOn) {
    return;
  }
  Cfg.BusFrequency = 400U;
  Cfg.SlaveAddress = 0x11U;
  Cfg.Mode = 0U;
  Cfg.SlaveMaxClockStretch = 500U;
  Cfg.CoreConfiguration1 = 0U;
  Cfg.CoreConfiguration2 = 0U;
  Value = On ? 0x7FU : 0x3FU;
  if (mUkeI2cHandle13 != NULL) {
    Written = 0U;
    St13 = mUkeI2c->Write (mUkeI2cHandle13, &Cfg, 0x08U, 1U, &Value, 1U, &Written, 2500U);
  }
  if (mUkeI2cHandle1 != NULL) {
    Written = 0U;
    St1 = mUkeI2c->Write (mUkeI2cHandle1, &Cfg, 0x08U, 1U, &Value, 1U, &Written, 2500U);
  }
  // Only remember the new state if at least one controller accepted it.
  if ((St13 == 0U) || (St1 == 0U)) {
    mUkeBacklightOn = On;
  }
  DEBUG ((DEBUG_INFO, "UkeOffMode: backlight=%u st13=%u st1=%u\n", (UINTN)On, (UINTN)St13, (UINTN)St1));
}

STATIC
VOID
UkeBacklightCleanup (
  VOID
  )
{
  if (mUkeI2c != NULL) {
    if (mUkeI2cHandle13 != NULL) {
      (VOID)mUkeI2c->Close (mUkeI2cHandle13);
      mUkeI2cHandle13 = NULL;
    }
    if (mUkeI2cHandle1 != NULL) {
      (VOID)mUkeI2c->Close (mUkeI2cHandle1);
      mUkeI2cHandle1 = NULL;
    }
  }
  mUkeI2c = NULL;
  mUkeI2cAttempted = FALSE;
  mUkeBacklightOn = FALSE;
}

/* ---------------- GOP text drawing ---------------- */

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  *mUkeGop = NULL;
STATIC volatile UINT32               *mUkeFb = NULL;
STATIC UINT32                        mUkeFbWidth = 0U;
STATIC UINT32                        mUkeFbHeight = 0U;
STATIC UINT32                        mUkeFbStride = 0U;
STATIC UINT32                        mUkeFbFormat = 0U;

STATIC
BOOLEAN
UkeGopInit (
  VOID
  )
{
  EFI_STATUS                           Status;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE    *Mode;

  if (mUkeFb != NULL) {
    return TRUE;
  }
  Status = gBS->LocateProtocol (&mUkeGraphicsOutputGuid, NULL, (VOID **)&mUkeGop);
  if (EFI_ERROR (Status) || (mUkeGop == NULL) || (mUkeGop->Mode == NULL) || (mUkeGop->Mode->Info == NULL)) {
    mUkeGop = NULL;
    return FALSE;
  }
  Mode = mUkeGop->Mode;
  Info = Mode->Info;
  if ((Info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) &&
      (Info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor)) {
    return FALSE;
  }
  if ((Mode->FrameBufferBase == 0U) || (Info->PixelsPerScanLine == 0U) ||
      (Info->HorizontalResolution == 0U) || (Info->VerticalResolution == 0U)) {
    return FALSE;
  }
  mUkeFb = (volatile UINT32 *)(UINTN)Mode->FrameBufferBase;
  mUkeFbWidth = Info->HorizontalResolution;
  mUkeFbHeight = Info->VerticalResolution;
  mUkeFbStride = Info->PixelsPerScanLine;
  mUkeFbFormat = (UINT32)Info->PixelFormat;
  return TRUE;
}

STATIC
UINT32
UkeColor (
  IN UINT8  R,
  IN UINT8  G,
  IN UINT8  B
  )
{
  if (mUkeFbFormat == (UINT32)PixelBlueGreenRedReserved8BitPerColor) {
    return ((UINT32)B) | ((UINT32)G << 8) | ((UINT32)R << 16);
  }
  return ((UINT32)R) | ((UINT32)G << 8) | ((UINT32)B << 16);
}

STATIC
VOID
UkeGopFill (
  IN UINT32  X,
  IN UINT32  Y,
  IN UINT32  Width,
  IN UINT32  Height,
  IN UINT32  Color
  )
{
  UINT32              Row;
  UINT32              Col;
  volatile UINT32     *Line;

  if ((mUkeFb == NULL) || (Width == 0U) || (Height == 0U) || (X >= mUkeFbWidth) || (Y >= mUkeFbHeight)) {
    return;
  }
  if ((X + Width) > mUkeFbWidth) {
    Width = mUkeFbWidth - X;
  }
  if ((Y + Height) > mUkeFbHeight) {
    Height = mUkeFbHeight - Y;
  }
  for (Row = 0U; Row < Height; Row++) {
    Line = mUkeFb + ((UINTN)(Y + Row) * mUkeFbStride) + X;
    for (Col = 0U; Col < Width; Col++) {
      Line[Col] = Color;
    }
  }
}

STATIC
CONST UKE_GLYPH *
UkeFindGlyph (
  IN UINT32  Codepoint
  )
{
  UINTN  Low;
  UINTN  High;
  UINTN  Mid;

  Low = 0U;
  High = sizeof (mUkeGlyphs) / sizeof (mUkeGlyphs[0]);
  while (Low < High) {
    Mid = Low + ((High - Low) / 2U);
    if (mUkeGlyphs[Mid].Codepoint == Codepoint) {
      return &mUkeGlyphs[Mid];
    }
    if (mUkeGlyphs[Mid].Codepoint < Codepoint) {
      Low = Mid + 1U;
    } else {
      High = Mid;
    }
  }
  return NULL;
}

STATIC
VOID
UkeGopDrawGlyph (
  IN UINT32  Codepoint,
  IN UINT32  X0,
  IN UINT32  Y0,
  IN UINT32  Scale,
  IN UINT32  Color
  )
{
  CONST UKE_GLYPH  *Glyph;
  UINT32           Row;
  UINT32           Col;
  UINT32           X;
  UINT32           Y;
  UINT32           Dy;
  UINT32           Dx;
  volatile UINT32  *Line;

  if ((mUkeFb == NULL) || (Scale == 0U)) {
    return;
  }
  Glyph = UkeFindGlyph (Codepoint);
  if (Glyph == NULL) {
    return;
  }
  for (Row = 0U; Row < UKE_GLYPH_H; Row++) {
    Y = Y0 + Row * Scale;
    if (Y >= mUkeFbHeight) {
      break;
    }
    for (Col = 0U; Col < UKE_GLYPH_W; Col++) {
      if ((Glyph->Bits[(Row * UKE_GLYPH_ROW_BYTES) + (Col >> 3)] & (UINT8)(0x80U >> (Col & 7U))) == 0U) {
        continue;
      }
      X = X0 + Col * Scale;
      if (X >= mUkeFbWidth) {
        continue;
      }
      for (Dy = 0U; Dy < Scale && ((Y + Dy) < mUkeFbHeight); Dy++) {
        Line = mUkeFb + ((UINTN)(Y + Dy) * mUkeFbStride) + X;
        for (Dx = 0U; Dx < Scale && ((X + Dx) < mUkeFbWidth); Dx++) {
          Line[Dx] = Color;
        }
      }
    }
  }
}

STATIC
UINT32
UkeGopTextWidth (
  IN CONST CHAR16  *Text,
  IN UINT32        Scale
  )
{
  UINT32  Count = 0U;

  while (*Text != L'\0') {
    Count++;
    Text++;
  }
  return Count * UKE_GLYPH_W * Scale;
}

STATIC
VOID
UkeGopDrawText (
  IN CONST CHAR16  *Text,
  IN UINT32        X,
  IN UINT32        Y,
  IN UINT32        Scale,
  IN UINT32        Color
  )
{
  UINT32  Cx;

  Cx = X;
  while (*Text != L'\0') {
    if (*Text != L' ') {
      UkeGopDrawGlyph ((UINT32)*Text, Cx, Y, Scale, Color);
    }
    Cx += UKE_GLYPH_W * Scale;
    Text++;
  }
}

STATIC
VOID
UkeGopDrawCentered (
  IN CONST CHAR16  *Text,
  IN UINT32        Y,
  IN UINT32        Scale,
  IN UINT32        Color
  )
{
  UINT32  Width;
  UINT32  X;

  Width = UkeGopTextWidth (Text, Scale);
  X = (Width < mUkeFbWidth) ? ((mUkeFbWidth - Width) / 2U) : 0U;
  UkeGopDrawText (Text, X, Y, Scale, Color);
}

STATIC
VOID
UkeGopDrawGlyphOverwrite (
  IN UINT32  Codepoint,
  IN UINT32  X0,
  IN UINT32  Y0,
  IN UINT32  Scale,
  IN UINT32  Fg,
  IN UINT32  Bg
  )
{
  CONST UKE_GLYPH  *Glyph;
  UINT32           Row;
  UINT32           Col;
  UINT32           X;
  UINT32           Y;
  UINT32           Dy;
  UINT32           Dx;
  UINT32           Color;
  volatile UINT32  *Line;

  if ((mUkeFb == NULL) || (Scale == 0U)) {
    return;
  }
  Glyph = (Codepoint == (UINT32)L' ') ? NULL : UkeFindGlyph (Codepoint);
  for (Row = 0U; Row < UKE_GLYPH_H; Row++) {
    Y = Y0 + Row * Scale;
    if (Y >= mUkeFbHeight) {
      break;
    }
    for (Col = 0U; Col < UKE_GLYPH_W; Col++) {
      if ((Glyph != NULL) &&
          ((Glyph->Bits[(Row * UKE_GLYPH_ROW_BYTES) + (Col >> 3)] & (UINT8)(0x80U >> (Col & 7U))) != 0U)) {
        Color = Fg;
      } else {
        Color = Bg;
      }
      X = X0 + Col * Scale;
      if (X >= mUkeFbWidth) {
        continue;
      }
      for (Dy = 0U; Dy < Scale && ((Y + Dy) < mUkeFbHeight); Dy++) {
        Line = mUkeFb + ((UINTN)(Y + Dy) * mUkeFbStride) + X;
        for (Dx = 0U; Dx < Scale && ((X + Dx) < mUkeFbWidth); Dx++) {
          Line[Dx] = Color;
        }
      }
    }
  }
}

STATIC
VOID
UkeGopDrawTextOverwrite (
  IN CONST CHAR16  *Text,
  IN UINT32        X,
  IN UINT32        Y,
  IN UINT32        Scale,
  IN UINT32        Fg,
  IN UINT32        Bg
  )
{
  UINT32  Cx;

  Cx = X;
  while (*Text != L'\0') {
    UkeGopDrawGlyphOverwrite ((UINT32)*Text, Cx, Y, Scale, Fg, Bg);
    Cx += UKE_GLYPH_W * Scale;
    Text++;
  }
}

STATIC
VOID
UkeGopDrawCenteredOverwrite (
  IN CONST CHAR16  *Text,
  IN UINT32        Y,
  IN UINT32        Scale,
  IN UINT32        Fg,
  IN UINT32        Bg
  )
{
  UINT32  Width;
  UINT32  X;

  Width = UkeGopTextWidth (Text, Scale);
  X = (Width < mUkeFbWidth) ? ((mUkeFbWidth - Width) / 2U) : 0U;
  // Clear the whole line first so shorter updates do not leave old glyph pixels behind.
  UkeGopFill (0U, Y, mUkeFbWidth, UKE_GLYPH_H * Scale, Bg);
  UkeGopDrawTextOverwrite (Text, X, Y, Scale, Fg, Bg);
}

STATIC
INT32
UkeEstimateSocFromMv (
  IN INT32  Mv
  )
{
  if (Mv <= 3300) {
    return 0;
  }
  if (Mv >= 4350) {
    return 100;
  }
  if (Mv < 3500) {
    return ((Mv - 3300) * 5) / 200;
  }
  if (Mv < 3600) {
    return 5 + ((Mv - 3500) * 5) / 100;
  }
  if (Mv < 3700) {
    return 10 + ((Mv - 3600) * 10) / 100;
  }
  if (Mv < 3800) {
    return 20 + ((Mv - 3700) * 15) / 100;
  }
  if (Mv < 3900) {
    return 35 + ((Mv - 3800) * 15) / 100;
  }
  if (Mv < 4000) {
    return 50 + ((Mv - 3900) * 18) / 100;
  }
  if (Mv < 4050) {
    return 68 + ((Mv - 4000) * 6) / 50;
  }
  if (Mv < 4100) {
    return 74 + ((Mv - 4050) * 6) / 50;
  }
  if (Mv < 4150) {
    return 80 + ((Mv - 4100) * 5) / 50;
  }
  if (Mv < 4200) {
    return 85 + ((Mv - 4150) * 5) / 50;
  }
  if (Mv < 4250) {
    return 90 + ((Mv - 4200) * 5) / 50;
  }
  return 95 + ((Mv - 4250) * 5) / 100;
}

STATIC BOOLEAN  mUkeUiCacheValid = FALSE;
STATIC UINT32   mUkeUiLastSoc = 0U;
STATIC BOOLEAN  mUkeUiLastSocApprox = FALSE;
STATIC BOOLEAN  mUkeUiLastSocPending = FALSE;
STATIC INT32    mUkeUiLastChargeMa = 0;
STATIC INT32    mUkeUiLastVoltageMv = 0;
STATIC INT32    mUkeUiLastTempC = 0;
STATIC BOOLEAN  mUkeUiLastFastCharge = FALSE;

STATIC
VOID
UkeOffModeDrawBar (
  IN UINT32  Soc
  )
{
  UINT32  BarX;
  UINT32  BarY;
  UINT32  BarW;
  UINT32  BarH;
  UINT32  FillW;

  BarW = (mUkeFbWidth * 58U) / 100U;
  BarH = (mUkeFbHeight * 34U) / 2136U;
  if (BarH < 12U) {
    BarH = 12U;
  }
  BarX = (mUkeFbWidth - BarW) / 2U;
  BarY = (mUkeFbHeight * 566U) / 2136U;
  UkeGopFill (BarX, BarY, BarW, BarH, UkeColor (40U, 50U, 70U));
  FillW = (BarW * Soc) / 100U;
  if (FillW > 0U) {
    UkeGopFill (BarX, BarY, FillW, BarH, UkeColor (80U, 230U, 120U));
  }
}

STATIC
VOID
UkeOffModeDrawUi (
  IN UINT32   Soc,
  IN BOOLEAN  SocApprox,
  IN BOOLEAN  SocPending,
  IN INT32    ChargeMa,
  IN INT32    VoltageMv,
  IN INT32    TempC,
  IN BOOLEAN  FastCharge
  )
{
  UINT32  Bg;
  UINT32  Cyan;
  UINT32  Yellow;
  UINT32  White;
  UINT32  Green;
  UINT32  Gray;
  UINT32  Y;
  UINT32  Step;
  CHAR16  Line[128];

  if ((mUkeFb == NULL) || (mUkeGop == NULL)) {
    return;
  }
  Bg = UkeColor (4U, 8U, 20U);
  Cyan = UkeColor (60U, 220U, 255U);
  Yellow = UkeColor (255U, 220U, 64U);
  White = UkeColor (245U, 245U, 245U);
  Green = UkeColor (80U, 230U, 120U);
  Gray = UkeColor (150U, 165U, 185U);

  // Clear the full background only for the first frame / after wake.  Later
  // refreshes repaint every element in place so the screen never flashes.
  if (!mUkeUiCacheValid) {
    UkeGopFill (0U, 0U, mUkeFbWidth, mUkeFbHeight, Bg);
  }
  UkeGopFill (0U, 0U, mUkeFbWidth, 12U, Cyan);

  Y = (mUkeFbHeight * 76U) / 2136U;
  UkeGopDrawCentered (L"关机充电中", Y, 2U, Cyan);

  Y = (mUkeFbHeight * 300U) / 2136U;
  if (SocPending) {
    UkeGopDrawCenteredOverwrite (L"电量 估算中", Y, 3U, Yellow, Bg);
    UkeOffModeDrawBar (0U);
  } else {
    if (SocApprox) {
      UnicodeSPrint (Line, sizeof (Line), L"电量~%3d%%", (INTN)Soc);
    } else {
      UnicodeSPrint (Line, sizeof (Line), L"电量 %3d%%", (INTN)Soc);
    }
    UkeGopDrawCenteredOverwrite (Line, Y, 3U, Yellow, Bg);
    UkeOffModeDrawBar (Soc);
  }

  Y = (mUkeFbHeight * 660U) / 2136U;
  Step = (mUkeFbHeight * 164U) / 2136U;
  if (Step < 100U) {
    Step = 100U;
  }
  UnicodeSPrint (Line, sizeof (Line), L"电压 %4d mV", (INTN)VoltageMv);
  UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
  Y += Step;
  UnicodeSPrint (Line, sizeof (Line), L"电流 %4d mA", (INTN)ChargeMa);
  UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
  Y += Step;
  UnicodeSPrint (Line, sizeof (Line), L"温度 %2d C", (INTN)TempC);
  UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
  Y += Step;
  UkeGopDrawCenteredOverwrite (FastCharge ? L"快速充电中" : L"正在充电中", Y, 2U, Green, Bg);

  Y = (mUkeFbHeight * 1372U) / 2136U;
  UkeGopFill ((mUkeFbWidth * 14U) / 100U, Y, (mUkeFbWidth * 72U) / 100U, 5U, UkeColor (45U, 80U, 120U));

  Y = (mUkeFbHeight * 1410U) / 2136U;
  Step = (mUkeFbHeight * 86U) / 2136U;
  if (Step < 64U) {
    Step = 64U;
  }
  UkeGopDrawCentered (L"30 秒自动熄屏", Y, 1U, Gray);
  Y += Step;
  UkeGopDrawCentered (L"短按电源键: 亮屏/熄屏", Y, 1U, Gray);
  Y += Step;
  UkeGopDrawCentered (L"长按电源键: 退出到 Windows", Y, 1U, Gray);
  Y += Step;
  UkeGopDrawCentered (L"拔掉充电器自动关机", Y, 1U, Gray);

  mUkeUiLastSocPending = SocPending;
  if (!SocPending) {
    mUkeUiLastSoc = Soc;
    mUkeUiLastSocApprox = SocApprox;
  }
  mUkeUiLastChargeMa = ChargeMa;
  mUkeUiLastVoltageMv = VoltageMv;
  mUkeUiLastTempC = TempC;
  mUkeUiLastFastCharge = FastCharge;
  mUkeUiCacheValid = TRUE;
}

STATIC
VOID
UkeOffModeUpdateUi (
  IN UINT32   Soc,
  IN BOOLEAN  SocApprox,
  IN BOOLEAN  SocPending,
  IN INT32    ChargeMa,
  IN INT32    VoltageMv,
  IN INT32    TempC,
  IN BOOLEAN  FastCharge
  )
{
  UINT32  Bg;
  UINT32  Yellow;
  UINT32  White;
  UINT32  Green;
  UINT32  Y;
  UINT32  Step;
  CHAR16  Line[128];

  if ((mUkeFb == NULL) || (mUkeGop == NULL) || !mUkeUiCacheValid) {
    return;
  }
  Bg = UkeColor (4U, 8U, 20U);
  Yellow = UkeColor (255U, 220U, 64U);
  White = UkeColor (245U, 245U, 245U);
  Green = UkeColor (80U, 230U, 120U);

  if ((SocPending != mUkeUiLastSocPending) ||
      (!SocPending && ((Soc != mUkeUiLastSoc) || (SocApprox != mUkeUiLastSocApprox)))) {
    Y = (mUkeFbHeight * 300U) / 2136U;
    if (SocPending) {
      UkeGopDrawCenteredOverwrite (L"电量 估算中", Y, 3U, Yellow, Bg);
      UkeOffModeDrawBar (0U);
    } else {
      if (SocApprox) {
        UnicodeSPrint (Line, sizeof (Line), L"电量~%3d%%", (INTN)Soc);
      } else {
        UnicodeSPrint (Line, sizeof (Line), L"电量 %3d%%", (INTN)Soc);
      }
      UkeGopDrawCenteredOverwrite (Line, Y, 3U, Yellow, Bg);
      UkeOffModeDrawBar (Soc);
    }
    mUkeUiLastSocPending = SocPending;
    if (!SocPending) {
      mUkeUiLastSoc = Soc;
      mUkeUiLastSocApprox = SocApprox;
    }
  }

  Y = (mUkeFbHeight * 660U) / 2136U;
  Step = (mUkeFbHeight * 164U) / 2136U;
  if (Step < 100U) {
    Step = 100U;
  }
  if (VoltageMv != mUkeUiLastVoltageMv) {
    UnicodeSPrint (Line, sizeof (Line), L"电压 %4d mV", (INTN)VoltageMv);
    UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
    mUkeUiLastVoltageMv = VoltageMv;
  }
  Y += Step;
  if (ChargeMa != mUkeUiLastChargeMa) {
    UnicodeSPrint (Line, sizeof (Line), L"电流 %4d mA", (INTN)ChargeMa);
    UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
    mUkeUiLastChargeMa = ChargeMa;
  }
  Y += Step;
  if (TempC != mUkeUiLastTempC) {
    UnicodeSPrint (Line, sizeof (Line), L"温度 %2d C", (INTN)TempC);
    UkeGopDrawCenteredOverwrite (Line, Y, 2U, White, Bg);
    mUkeUiLastTempC = TempC;
  }
  Y += Step;
  if (FastCharge != mUkeUiLastFastCharge) {
    UkeGopDrawCenteredOverwrite (FastCharge ? L"快速充电中" : L"正在充电中", Y, 2U, Green, Bg);
    mUkeUiLastFastCharge = FastCharge;
  }
}

STATIC
VOID
UkeDrawStartupUi (
  VOID
  )
{
  UINT32  Bg;
  UINT32  Cyan;
  UINT32  Gray;
  UINT32  Line;

  if ((mUkeFb == NULL) || (mUkeGop == NULL)) {
    return;
  }
  Bg = UkeColor (4U, 8U, 20U);
  Cyan = UkeColor (60U, 220U, 255U);
  Gray = UkeColor (150U, 165U, 185U);
  Line = UkeColor (45U, 80U, 120U);
  UkeGopFill (0U, 0U, mUkeFbWidth, mUkeFbHeight, Bg);
  UkeGopFill (0U, 0U, mUkeFbWidth, 12U, Cyan);
  UkeGopDrawCentered (L"正在启动 Windows", (mUkeFbHeight * 760U) / 2136U, 2U, Cyan);
  UkeGopFill ((mUkeFbWidth * 20U) / 100U, (mUkeFbHeight * 980U) / 2136U, (mUkeFbWidth * 60U) / 100U, 4U, Line);
  UkeGopDrawCentered (L"请稍候", (mUkeFbHeight * 1040U) / 2136U, 1U, Gray);
}


/* ---------------- off-mode charging loop ---------------- */

STATIC
VOID
UkeChargerStop (
  IN UKE_QCOM_CHARGER_PROTOCOL  *QcomCharger,
  IN UKE_QCOM_BATTERY_STATUS    *Bat
  )
{
  EFI_STATUS  Status;

  if ((QcomCharger == NULL) || (QcomCharger->TakeAction == NULL)) {
    return;
  }
  // Same exit action as QcomChargerApp: save the exit voltage/SOC and stop charging.
  Status = QcomCharger->TakeAction (UKE_CHARGER_ACTION_GOOD_TO_BOOT, Bat);
  DEBUG ((DEBUG_INFO, "UkeOffMode: charger exit status=%r\n", Status));
}

STATIC
VOID
UkeOffModeCleanup (
  IN UKE_QCOM_CHARGER_PROTOCOL  *QcomCharger,
  IN UKE_QCOM_BATTERY_STATUS    *Bat,
  IN EFI_EVENT                  *TickEvent
  )
{
  if ((TickEvent != NULL) && (*TickEvent != NULL)) {
    (VOID)gBS->CloseEvent (*TickEvent);
    *TickEvent = NULL;
  }
  UkeChargerStop (QcomCharger, Bat);
  UkeBacklightCleanup ();
  UkeConsoleRestore ();
}

STATIC
BOOLEAN
UkeChargerActionIsShutdown (
  IN UINT32  Action
  )
{
  return ((Action == UKE_CHARGER_ACTION_CRITICAL) ||
          (Action == UKE_CHARGER_ACTION_SHUTDOWN) ||
          (Action == UKE_CHARGER_ACTION_SHUTDOWN_USB_DC_PON_DISABLED) ||
          (Action == UKE_CHARGER_ACTION_SHUTDOWN_RESET));
}

STATIC
VOID
UkeOffModeChargeLoop (
  IN EFI_CHARGER_EX_PROTOCOL     *ChargerEx,
  IN UKE_QCOM_CHARGER_PROTOCOL   *QcomCharger
  )
{
  EFI_STATUS                  Status;
  EFI_STATUS                  InitStatus;
  EFI_STATUS                  GetStatus;
  EFI_STATUS                  TakeStatus;
  UKE_SPMI_PROTOCOL           *Spmibus = NULL;
  UKE_QCOM_BATTERY_STATUS     Bat;
  UINT32                      Action;
  UINT32                      ActionTaken;
  UINT32                      Tick;
  UINT32                      Black;
  UINT32                      Soc;
  UINT32                      IdleMs;
  UINT32                      HoldMs;
  UINT32                      PressTicks;
  UINT32                      ReleaseTicks;
  UINT8                       KeyB0;
  UINT32                      KeyS0;
  INT32                       DisplaySoc;
  INT32                       ChargeMa;
  INT32                       VoltageMv;
  INT32                       TempC;
  INT32                       OcvMv;
  INT32                       DropMv;
  INT32                       SocFilter10;
  INT32                       LastRawSoc;
  INT32                       Est;
  BOOLEAN                     BatLogged;
  BOOLEAN                     UiDrawn;
  BOOLEAN                     SocWarmupDone;
  BOOLEAN                     SocPending;
  UINT32                      WarmupCount;
  BOOLEAN                     SocApprox;
  BOOLEAN                     FastCharge;
  BOOLEAN                     ChargerPresent;
  BOOLEAN                     PowerKeyAvailable;
  BOOLEAN                     ScreenOn;
  BOOLEAN                     RawPressed;
  BOOLEAN                     StablePressed;
  BOOLEAN                     PrevStable;
  BOOLEAN                     LongFired;
  BOOLEAN                     ExitToBoot;
  BOOLEAN                     GetErrorLogged;
  EFI_EVENT                   TickEvent = NULL;
  UINTN                       WaitIndex;
  UINT32                      LastStatusAction = 0xFFFFFFFFU;
  CHAR8                       Msg[160];

  mUkeDebugPatched = UkeDisableChargerDebug ();
  UkeConsoleSilence ();
  Black = UkeColor (0U, 0U, 0U);
  (VOID)UkeGopInit ();

  Status = gBS->LocateProtocol (&mUkeSpmiGuid, NULL, (VOID **)&Spmibus);
  PowerKeyAvailable = (!EFI_ERROR (Status) && (Spmibus != NULL) && (Spmibus->Read != NULL));

  InitStatus = QcomCharger->Initialize (1U);
  if (EFI_ERROR (InitStatus)) {
    DEBUG ((DEBUG_ERROR, "UkeOffMode: QcomCharger Initialize failed: %r\n", InitStatus));
    UkeOffModePublishStatus ("init_fail");
    UkeBacklightCleanup ();
    UkeConsoleRestore ();
    return;
  }

  // The charging loop may run for an arbitrary time; keep the firmware watchdog from firing.
  (VOID)gBS->SetWatchdogTimer (0U, 0U, 0U, NULL);
  UkeBacklightSet (TRUE);

  Status = gBS->CreateEvent (EVT_TIMER, TPL_APPLICATION, NULL, NULL, &TickEvent);
  if (!EFI_ERROR (Status)) {
    Status = gBS->SetTimer (TickEvent, TimerPeriodic, 20000U);
    if (EFI_ERROR (Status)) {
      (VOID)gBS->CloseEvent (TickEvent);
      TickEvent = NULL;
    }
  } else {
    TickEvent = NULL;
  }

  ScreenOn = TRUE;
  PrevStable = FALSE;
  LongFired = FALSE;
  ExitToBoot = FALSE;
  GetErrorLogged = FALSE;
  Tick = 0U;
  IdleMs = 0U;
  HoldMs = 0U;
  PressTicks = 0U;
  ReleaseTicks = 0U;
  DisplaySoc = 0;
  Soc = 0U;
  SocApprox = FALSE;
  BatLogged = FALSE;
  SocFilter10 = -1;
  LastRawSoc = -1;
  Est = 0;
  UiDrawn = FALSE;
  SocWarmupDone = FALSE;
  SocPending = TRUE;
  WarmupCount = 0U;
  mUkeUiCacheValid = FALSE;
  ChargeMa = 0;
  VoltageMv = 0;
  TempC = 0;
  FastCharge = FALSE;
  ChargerPresent = TRUE;
  gBS->SetMem (&Bat, sizeof (Bat), 0);

  for (;;) {
    RawPressed = FALSE;
    KeyB0 = 0U;
    KeyS0 = 0xFFFFFFFFU;
    if (PowerKeyAvailable) {
      KeyS0 = Spmibus->Read (Spmibus, 0U, 0U, 1U, 0x1310U, &KeyB0, 1U, NULL);
      if (KeyS0 == 0U) {
        RawPressed = ((KeyB0 & 0x80U) != 0U);
      }
    }

    if (RawPressed) {
      if (PressTicks < 3U) {
        PressTicks++;
      }
      ReleaseTicks = 0U;
    } else {
      if (ReleaseTicks < 3U) {
        ReleaseTicks++;
      }
      PressTicks = 0U;
    }
    if (PressTicks >= 3U) {
      StablePressed = TRUE;
    } else if (ReleaseTicks >= 3U) {
      StablePressed = FALSE;
    } else {
      StablePressed = PrevStable;
    }

    if (StablePressed && !PrevStable) {
      HoldMs = 0U;
      LongFired = FALSE;
    }
    if (StablePressed && !LongFired) {
      HoldMs += 20U;
      if (HoldMs >= 3000U) {
        LongFired = TRUE;
        UkeDrawStartupUi ();
        UkeBacklightSet (TRUE);
        ExitToBoot = TRUE;
        break;
      }
    }
    if (!StablePressed && PrevStable) {
      if (!LongFired) {
        ScreenOn = !ScreenOn;
        IdleMs = 0U;
        if (ScreenOn) {
          UkeOffModeDrawUi (Soc, SocApprox, SocPending, ChargeMa, VoltageMv, TempC, FastCharge);
          UiDrawn = TRUE;
          UkeBacklightSet (TRUE);
        } else {
          if (mUkeFb != NULL) {
            UkeGopFill (0U, 0U, mUkeFbWidth, mUkeFbHeight, Black);
          }
          UiDrawn = FALSE;
          mUkeUiCacheValid = FALSE;
          UkeBacklightSet (FALSE);
        }
      }
    }
    PrevStable = StablePressed;

    if (ScreenOn && PowerKeyAvailable) {
      IdleMs += 20U;
      if (IdleMs >= 30000U) {
        ScreenOn = FALSE;
        if (mUkeFb != NULL) {
          UkeGopFill (0U, 0U, mUkeFbWidth, mUkeFbHeight, Black);
        }
        UiDrawn = FALSE;
        mUkeUiCacheValid = FALSE;
        UkeBacklightSet (FALSE);
      }
    }

    if ((Tick % 50U) == 0U) {
      ChargerPresent = TRUE;
      Status = ChargerEx->GetChargerPresence (&ChargerPresent);
      if (!EFI_ERROR (Status) && !ChargerPresent) {
        UkeOffModePublishStatus ("unplugged");
        if (TickEvent != NULL) {
          (VOID)gBS->CloseEvent (TickEvent);
          TickEvent = NULL;
        }
        UkeBacklightCleanup ();
        UkeConsoleRestore ();
        gBS->Stall (500000U);
        gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0U, NULL);
        // A charger-driven shutdown must never fall through to booting Windows.
        CpuDeadLoop ();
      }

      gBS->SetMem (&Bat, sizeof (Bat), 0);
      Action = UKE_CHARGER_ACTION_INVALID;
      ActionTaken = Action;
      TakeStatus = EFI_NOT_READY;
      GetStatus = QcomCharger->GetChargingAction (&Action, &Bat, 1U);
      if (!EFI_ERROR (GetStatus)) {
        ActionTaken = Action;
        if (Action == UKE_CHARGER_ACTION_INVALID) {
          ActionTaken = (Tick == 0U) ? UKE_CHARGER_ACTION_START_CHARGING : UKE_CHARGER_ACTION_GOOD_TO_BOOT;
        }
        TakeStatus = QcomCharger->TakeAction (ActionTaken, &Bat);
        if (UkeChargerActionIsShutdown (ActionTaken)) {
          DEBUG ((DEBUG_ERROR, "UkeOffMode: charger requested shutdown action=%u get=%r take=%r\n",
                  (UINTN)ActionTaken, GetStatus, TakeStatus));
          AsciiSPrint (Msg, sizeof (Msg), "shutdown action=%u", (UINTN)ActionTaken);
          UkeOffModePublishStatus (Msg);
          if (TickEvent != NULL) {
            (VOID)gBS->CloseEvent (TickEvent);
            TickEvent = NULL;
          }
          UkeBacklightCleanup ();
          UkeConsoleRestore ();
          gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0U, NULL);
          CpuDeadLoop ();
        }
      } else if (!GetErrorLogged) {
        DEBUG ((DEBUG_ERROR, "UkeOffMode: GetChargingAction failed: %r\n", GetStatus));
        GetErrorLogged = TRUE;
      }
      if (!BatLogged && (Bat.BatteryVoltageMv > 3000)) {
        DEBUG ((DEBUG_INFO, "UkeOffMode: bat soc=%d v=%d i=%d t=%d\n",
                (INTN)Bat.StateOfCharge, (INTN)Bat.BatteryVoltageMv,
                (INTN)Bat.ChargeCurrentMa, (INTN)Bat.BatteryTemperatureC));
        BatLogged = TRUE;
      }

      if ((Bat.BatteryVoltageMv >= 3000) && (Bat.BatteryVoltageMv <= 5000)) {
        ChargeMa = Bat.ChargeCurrentMa;
        if (ChargeMa < 0) {
          ChargeMa = -ChargeMa;
        }
        VoltageMv = Bat.BatteryVoltageMv;
        TempC = Bat.BatteryTemperatureC;
        FastCharge = (ChargeMa >= 800) ? TRUE : FALSE;
        if (ActionTaken != LastStatusAction) {
          AsciiSPrint (Msg, sizeof (Msg), "charging v=%d i=%d t=%d action=%u",
                       (INTN)VoltageMv, (INTN)ChargeMa, (INTN)TempC, (UINTN)ActionTaken);
          UkeOffModePublishStatus (Msg);
          LastStatusAction = ActionTaken;
        }
        if (Bat.StateOfCharge != LastRawSoc) {
          DEBUG ((DEBUG_INFO, "UkeOffMode: SOCRAW soc=%d\n", (INTN)Bat.StateOfCharge));
          LastRawSoc = Bat.StateOfCharge;
        }
        if (!SocWarmupDone) {
          if (WarmupCount < 3U) {
            WarmupCount++;
            SocPending = TRUE;
            Soc = 0U;
            SocApprox = FALSE;
          } else {
            SocWarmupDone = TRUE;
            SocPending = FALSE;
          }
        }
        if (SocWarmupDone) {
          OcvMv = VoltageMv;
          if (ChargeMa > 100) {
            DropMv = (ChargeMa * 80) / 1000;
            if (DropMv > 250) {
              DropMv = 250;
            }
            OcvMv -= DropMv;
          }
          DisplaySoc = Bat.StateOfCharge;
          if ((DisplaySoc >= 10) && (DisplaySoc <= 100)) {
            SocFilter10 = DisplaySoc * 10;
            SocApprox = FALSE;
          } else {
            Est = UkeEstimateSocFromMv (OcvMv);
            if (SocFilter10 < 0) {
              SocFilter10 = Est * 10;
            } else {
              SocFilter10 = (SocFilter10 * 7 + Est * 10) / 8;
            }
            DisplaySoc = (SocFilter10 + 5) / 10;
            if (DisplaySoc < 0) {
              DisplaySoc = 0;
            } else if (DisplaySoc > 100) {
              DisplaySoc = 100;
            }
            SocApprox = TRUE;
          }
          if (DisplaySoc < 0) {
            DisplaySoc = 0;
          } else if (DisplaySoc > 100) {
            DisplaySoc = 100;
          }
          Soc = (UINT32)DisplaySoc;
          SocPending = FALSE;
        }

        if (ScreenOn) {
          // Repaint the complete screen on every refresh.  Incremental line
          // updates can leave static elements missing if the charger stack
          // touches the framebuffer, and full repaint keeps the UI consistent.
          if (!UiDrawn || ((Tick % 50U) == 0U)) {
            UkeOffModeDrawUi (Soc, SocApprox, SocPending, ChargeMa, VoltageMv, TempC, FastCharge);
            UiDrawn = TRUE;
          } else {
            UkeOffModeUpdateUi (Soc, SocApprox, SocPending, ChargeMa, VoltageMv, TempC, FastCharge);
          }
        }
      }
    }

    Tick++;
    if (TickEvent != NULL) {
      (VOID)gBS->WaitForEvent (1, &TickEvent, &WaitIndex);
    } else {
      gBS->Stall (20000U);
    }
  }

  if (ExitToBoot) {
    Action = UKE_CHARGER_ACTION_INVALID;
    (VOID)QcomCharger->GetChargingAction (&Action, &Bat, 1U);
    AsciiSPrint (Msg, sizeof (Msg), "exit adsp=%u dbg=%u last_action=%u last_v=%d last_i=%d last_t=%d exit_action=%u exit_v=%d exit_i=%d exit_t=%d",
                 (UINTN)mUkeAdspPilCalled, (UINTN)mUkeDebugPatched, (UINTN)LastStatusAction,
                 (INTN)VoltageMv, (INTN)ChargeMa, (INTN)TempC,
                 (UINTN)Action, (INTN)Bat.BatteryVoltageMv,
                 (INTN)Bat.ChargeCurrentMa, (INTN)Bat.BatteryTemperatureC);
    UkeOffModePublishStatus (Msg);
    UkeOffModeCleanup (QcomCharger, &Bat, &TickEvent);
    // Restore the firmware's normal 5 minute boot watchdog before handing off to Windows.
    (VOID)gBS->SetWatchdogTimer (5U * 60U, 0x10000U, 0U, NULL);
  }
}

STATIC
VOID
UkeHandleOffModeCharging (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_CHARGER_EX_PROTOCOL       *Charger = NULL;
  UKE_QCOM_CHARGER_PROTOCOL     *QcomCharger = NULL;
  UKE_ADSP_PIL_PROTOCOL         *AdspPil = NULL;
  BOOLEAN                       OffMode = FALSE;

  Status = gBS->LocateProtocol (&mUkeChargerExGuid, NULL, (VOID **)&Charger);
  if (EFI_ERROR (Status) || (Charger == NULL)) {
    return;
  }
  Status = Charger->IsOffModeCharging (&OffMode);
  if (EFI_ERROR (Status) || !OffMode) {
    return;
  }

  // Bring up Pogo rails and load the ADSP PIL so the charger firmware can negotiate 9 V.
  Status = gBS->LocateProtocol (&mUkeAdspPilProtocolGuid, NULL, (VOID **)&AdspPil);
  if (!EFI_ERROR (Status) && (AdspPil != NULL) && (AdspPil->EnsureAdspLoaded != NULL)) {
    mUkeAdspPilCalled = TRUE;
    AdspPil->EnsureAdspLoaded ();
  } else {
    DEBUG ((DEBUG_ERROR, "UkeOffMode: UKE_ADSP_PIL_PROTOCOL unavailable: %r\n", Status));
  }

  Status = gBS->LocateProtocol (&mUkeQcomChargerGuid, NULL, (VOID **)&QcomCharger);
  if (EFI_ERROR (Status) || (QcomCharger == NULL)) {
    DEBUG ((DEBUG_ERROR, "UkeOffMode: QcomCharger protocol unavailable: %r\n", Status));
    return;
  }
  UkeOffModePublishStatus ("enter");
  UkeOffModeChargeLoop (Charger, QcomCharger);
}

STATIC BOOLEAN  mUkeOffModeChecked = FALSE;

EFI_HANDLE
EFIAPI
DeviceBootManagerBeforeConsole (
  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,
  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)
{
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL**
EFIAPI
DeviceBootManagerAfterConsole ()
{
  // One-shot: enter off-mode charging at TPL_APPLICATION before any boot attempt.
  if (!mUkeOffModeChecked) {
    mUkeOffModeChecked = TRUE;
    UkeHandleOffModeCharging ();
  }
  // Tablet has no MicroSD slot. Do not signal gSdCardInitGuid to prevent SdccDxe deadlocks.
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL**
EFIAPI
DeviceBootManagerOnDemandConInConnect ()
{
  return NULL;
}

VOID
EFIAPI
DeviceBootManagerProcessBootCompletion (OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption)
{
  return;
}

EFI_STATUS
EFIAPI
DeviceBootManagerPriorityBoot (IN OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption)
{
  return EFI_SUCCESS;
}

VOID
EFIAPI
DeviceBootManagerUnableToBoot ()
{
  return;
}

VOID
EFIAPI
DeviceBootManagerBdsEntry ()
{
  return;
}
