#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/PrintLib.h>
#include <Library/DeviceBootManagerLib.h>
#include <Protocol/EFIChargerEx.h>
#include <Protocol/SimpleTextIn.h>
#include "UkeGlyphs.h"
#include <Protocol/SimpleTextOut.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/GraphicsOutput.h>

STATIC EFI_GUID  mUkeChargerTraceGuid = {
  0x7f0f4d2a, 0x3b6c, 0x4e9a, { 0x8f, 0x21, 0x6d, 0x5a, 0x9e, 0x01, 0x7c, 0x3b }
};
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
STATIC EFI_GUID  mUkeSimpleTextOutGuid = {
  0x387477c2, 0x69c7, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};
STATIC EFI_GUID  mUkeSimpleFileSystemGuid = {
  0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};
STATIC EFI_GUID  mUkeLoadedImageGuid = {
  0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};
STATIC EFI_GUID  mUkeQcomI2cGuid = {
  0xb27ae8b1, 0x3e10, 0x4d07, { 0xab, 0x5c, 0xeb, 0x9a, 0x6d, 0xc6, 0xfa, 0x8f }
};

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
STATIC EFI_GUID  mUkeOffModeHandlerGuid = {
  0xd3b5e7a1, 0x4c92, 0x4f88, { 0xb6, 0x2d, 0x9a, 0x11, 0x7e, 0x45, 0xc0, 0x3f }
};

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

typedef struct {
  UINT64    Revision;
  VOID      (EFIAPI *RunOffMode) (VOID);
} UKE_OFFMODE_HANDLER_PROTOCOL;

/* ---------------- trace helpers ---------------- */

STATIC
VOID
UkeChargerTraceAppend (
  IN CONST CHAR8  *Data,
  IN UINTN        DataLen
  )
{
  EFI_STATUS  Status;
  UINT32      Attributes = 0U;
  UINT8       Old[4096];
  UINTN       OldSize = sizeof (Old);
  CHAR8       Out[4096];
  UINTN       Total;
  UINTN       Index;

  if ((Data == NULL) || (DataLen == 0U) || (DataLen >= sizeof (Out))) {
    return;
  }
  Status = gRT->GetVariable (
                  L"UkeChargerTrace",
                  &mUkeChargerTraceGuid,
                  &Attributes,
                  &OldSize,
                  (VOID *)Old
                  );
  if (EFI_ERROR (Status) || (OldSize >= sizeof (Old))) {
    OldSize = 0U;
  }
  if ((OldSize + DataLen) > (sizeof (Out) - 1U)) {
    OldSize = 0U;
  }
  for (Index = 0U; Index < OldSize; Index++) {
    Out[Index] = (CHAR8)Old[Index];
  }
  for (Index = 0U; Index < DataLen; Index++) {
    Out[OldSize + Index] = Data[Index];
  }
  Total = OldSize + DataLen;
  (VOID)gRT->SetVariable (
          L"UkeChargerTrace",
          &mUkeChargerTraceGuid,
          EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
          Total,
          (VOID *)Out
          );
}

STATIC
VOID
UkeChargerTraceStatus (
  IN CONST CHAR8  *Tag,
  IN EFI_STATUS   StatusValue
  )
{
  CHAR8  Record[160];
  UINTN  RecordLen;

  RecordLen = AsciiSPrint (Record, sizeof (Record), "%a status=%r\r\n", Tag, StatusValue);
  if (RecordLen >= sizeof (Record)) {
    RecordLen = sizeof (Record) - 1U;
  }
  UkeChargerTraceAppend (Record, RecordLen);
}

STATIC
VOID
UkeChargerTraceActionResult (
  IN UINT32      Action,
  IN EFI_STATUS  GetStatus,
  IN EFI_STATUS  TakeStatus
  )
{
  CHAR8  Record[192];
  UINTN  RecordLen;

  RecordLen = AsciiSPrint (
                Record,
                sizeof (Record),
                "OFFMODE_ACTION action=%u get=%r take=%r\r\n",
                (UINTN)Action,
                GetStatus,
                TakeStatus
                );
  if (RecordLen >= sizeof (Record)) {
    RecordLen = sizeof (Record) - 1U;
  }
  UkeChargerTraceAppend (Record, RecordLen);
}

STATIC
VOID
UkeChargerTrace (
  IN CONST CHAR8  *Tag
  )
{
  EFI_STATUS                LocStatus;
  EFI_STATUS                OffStatus = EFI_NOT_FOUND;
  EFI_STATUS                ChgStatus = EFI_NOT_FOUND;
  EFI_STATUS                BatStatus = EFI_NOT_FOUND;
  EFI_STATUS                VoltStatus = EFI_NOT_FOUND;
  EFI_CHARGER_EX_PROTOCOL   *Charger = NULL;
  BOOLEAN                   OffMode = FALSE;
  BOOLEAN                   ChargerPresent = FALSE;
  BOOLEAN                   BatteryPresent = FALSE;
  UINT32                    BatteryMv = 0U;
  EFI_TIME                  Time;
  CHAR8                     Record[256];
  UINTN                     RecordLen;

  Time.Year = 0U; Time.Month = 0U; Time.Day = 0U;
  Time.Hour = 0U; Time.Minute = 0U; Time.Second = 0U;
  (VOID)gRT->GetTime (&Time, NULL);

  LocStatus = gBS->LocateProtocol (&mUkeChargerExGuid, NULL, (VOID **)&Charger);
  if (!EFI_ERROR (LocStatus) && (Charger != NULL)) {
    OffStatus = Charger->IsOffModeCharging (&OffMode);
    ChgStatus = Charger->GetChargerPresence (&ChargerPresent);
    BatStatus = Charger->GetBatteryPresence (&BatteryPresent);
    VoltStatus = Charger->GetBatteryVoltage (&BatteryMv);
  }

  RecordLen = AsciiSPrint (
                Record,
                sizeof (Record),
                "%a %u-%u-%u %u:%u:%u loc=%r p=%d off=%d/%r chg=%d/%r bat=%d/%r mv=%u/%r\r\n",
                Tag,
                (UINTN)Time.Year, (UINTN)Time.Month, (UINTN)Time.Day,
                (UINTN)Time.Hour, (UINTN)Time.Minute, (UINTN)Time.Second,
                LocStatus,
                (UINTN)(Charger != NULL),
                (UINTN)OffMode, OffStatus,
                (UINTN)ChargerPresent, ChgStatus,
                (UINTN)BatteryPresent, BatStatus,
                (UINTN)BatteryMv, VoltStatus
                );
  if (RecordLen >= sizeof (Record)) {
    RecordLen = sizeof (Record) - 1U;
  }
  UkeChargerTraceAppend (Record, RecordLen);
}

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
}

STATIC
VOID
UkeConsoleRestore (
  VOID
  )
{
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
STATIC EFI_STATUS           mUkePatchLocateStatus = EFI_NOT_READY;
STATIC UINTN                mUkePatchHandleCount = 0U;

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
  mUkePatchLocateStatus = Status;
  mUkePatchHandleCount = Count;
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

/* ---------------- ESP debug log ---------------- */

STATIC
VOID
UkeEspLog (
  IN CONST CHAR8  *Text
  )
{
  EFI_STATUS                        Status;
  EFI_HANDLE                        *Handles = NULL;
  UINTN                             Count = 0U;
  UINTN                             i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL   *Fs;
  EFI_FILE_PROTOCOL                 *Root;
  EFI_FILE_PROTOCOL                 *Probe;
  EFI_FILE_PROTOCOL                 *File;
  CHAR8                             Line[320];
  UINTN                             Len = 0U;
  UINTN                             Pos;

  Len = AsciiSPrint (Line, sizeof (Line), "%a\r\n", Text);
  if ((Len == 0U) || (Len >= sizeof (Line))) {
    return;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol, &mUkeSimpleFileSystemGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return;
  }
  for (i = 0U; i < Count; i++) {
    Fs = NULL;
    Root = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &mUkeSimpleFileSystemGuid, (VOID **)&Fs)) || (Fs == NULL)) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || (Root == NULL)) {
      continue;
    }
    Probe = NULL;
    if (EFI_ERROR (Root->Open (Root, &Probe, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", EFI_FILE_MODE_READ, 0U)) ||
        (Probe == NULL)) {
      (VOID)Root->Close (Root);
      continue;
    }
    (VOID)Probe->Close (Probe);
    File = NULL;
    Status = Root->Open (
                     Root,
                     &File,
                     L"\\UKECHG.LOG",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     0U
                     );
    if (!EFI_ERROR (Status) && (File != NULL)) {
      (VOID)File->SetPosition (File, (UINT64)-1);
      Pos = Len;
      (VOID)File->Write (File, &Pos, Line);
      (VOID)File->Flush (File);
      (VOID)File->Close (File);
      (VOID)Root->Close (Root);
      break;
    }
    (VOID)Root->Close (Root);
  }
  gBS->FreePool (Handles);
}

/* ---------------- QcomChargerDxe debug output disable ---------------- */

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

STATIC
BOOLEAN
UkeImageContains (
  IN CONST UINT8  *Image,
  IN UINTN        ImageSize,
  IN CONST CHAR8  *Marker,
  IN UINTN        MarkerLen
  )
{
  UINTN  Pos;

  if ((Image == NULL) || (Marker == NULL) || (MarkerLen == 0U) || (ImageSize < MarkerLen)) {
    return FALSE;
  }
  for (Pos = 0U; (Pos + MarkerLen) <= ImageSize; Pos++) {
    if (Image[Pos] == (UINT8)Marker[0]) {
      UINTN  k;
      for (k = 1U; k < MarkerLen; k++) {
        if (Image[Pos + k] != (UINT8)Marker[k]) {
          break;
        }
      }
      if (k == MarkerLen) {
        return TRUE;
      }
    }
  }
  return FALSE;
}

STATIC
VOID
UkeDisableChargerDebug (
  VOID
  )
{
  EFI_STATUS                 Status;
  EFI_HANDLE                 *Handles = NULL;
  UINTN                      Count = 0U;
  UINTN                      Index;
  UINTN                      ImageSize;
  UINT8                      *Image;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  BOOLEAN                    FoundQcom = FALSE;
  BOOLEAN                    FoundEx = FALSE;
  CHAR8                      Log[192];
  CONST CHAR8                MarkerQcom[] = "ChargerPlatform_CheckIfOkToBoot";
  CONST CHAR8                MarkerEx[] = "EFI_ChargerExIsOffModeCharging";

  Status = gBS->LocateHandleBuffer (ByProtocol, &mUkeLoadedImageGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    AsciiSPrint (Log, sizeof (Log), "DBGPATCH locate=%r", Status);
    UkeEspLog (Log);
    return;
  }
  for (Index = 0U; Index < Count; Index++) {
    LoadedImage = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &mUkeLoadedImageGuid, (VOID **)&LoadedImage)) ||
        (LoadedImage == NULL) || (LoadedImage->ImageBase == NULL)) {
      continue;
    }
    Image = (UINT8 *)LoadedImage->ImageBase;
    ImageSize = (UINTN)LoadedImage->ImageSize;

    if (!FoundQcom && (ImageSize >= 0x18000U) && (ImageSize <= 0x28000U) &&
        UkeImageContains (Image, ImageSize, MarkerQcom, sizeof (MarkerQcom) - 1U)) {
      if ((0x1D3C8U + sizeof (VOID *)) <= ImageSize) {
        *(VOID **)(Image + 0x1D3C8U) = (VOID *)&mUkeNullQcomDebugIface;
        FoundQcom = TRUE;
        AsciiSPrint (Log, sizeof (Log), "DBGPATCH qcom=1 base=%x size=%x off=1d3c8", (UINTN)LoadedImage->ImageBase, (UINTN)ImageSize);
        UkeEspLog (Log);
      } else {
        AsciiSPrint (Log, sizeof (Log), "DBGPATCH qcom=1 base=%x size=%x BADOFF", (UINTN)LoadedImage->ImageBase, (UINTN)ImageSize);
        UkeEspLog (Log);
      }
    }
    if (!FoundEx && (ImageSize >= 0x8000U) && (ImageSize <= 0xC000U) &&
        UkeImageContains (Image, ImageSize, MarkerEx, sizeof (MarkerEx) - 1U)) {
      if ((0x87B0U + sizeof (VOID *)) <= ImageSize) {
        *(VOID **)(Image + 0x87B0U) = (VOID *)&mUkeNullQcomDebugIface;
        FoundEx = TRUE;
        AsciiSPrint (Log, sizeof (Log), "DBGPATCH ex=1 base=%x size=%x off=87b0", (UINTN)LoadedImage->ImageBase, (UINTN)ImageSize);
        UkeEspLog (Log);
      } else {
        AsciiSPrint (Log, sizeof (Log), "DBGPATCH ex=1 base=%x size=%x BADOFF", (UINTN)LoadedImage->ImageBase, (UINTN)ImageSize);
        UkeEspLog (Log);
      }
    }
    if (FoundQcom && FoundEx) {
      break;
    }
  }
  if (!FoundQcom) {
    UkeEspLog ("DBGPATCH qcom=0");
  }
  if (!FoundEx) {
    UkeEspLog ("DBGPATCH ex=0");
  }
  gBS->FreePool (Handles);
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
  UINT32      St13;
  UINT32      St1;
  UINT32      StLocate;
  CHAR8       Log[192];

  if (mUkeI2cAttempted) {
    return;
  }
  mUkeI2cAttempted = TRUE;
  Status = gBS->LocateProtocol (&mUkeQcomI2cGuid, NULL, (VOID **)&mUkeI2c);
  if (EFI_ERROR (Status) || (mUkeI2c == NULL)) {
    AsciiSPrint (Log, sizeof (Log), "BKL locate=%r proto=%u", Status, (UINTN)(mUkeI2c != NULL));
    UkeEspLog (Log);
    mUkeI2c = NULL;
    return;
  }
  StLocate = 0U;
  St13 = mUkeI2c->Open (13U, &mUkeI2cHandle13);
  St1 = mUkeI2c->Open (1U, &mUkeI2cHandle1);
  AsciiSPrint (
    Log,
    sizeof (Log),
    "BKL open13=%u h13=%u open1=%u h1=%u",
    (UINTN)St13,
    (UINTN)(mUkeI2cHandle13 != NULL),
    (UINTN)St1,
    (UINTN)(mUkeI2cHandle1 != NULL)
    );
  UkeEspLog (Log);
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
  CHAR8                 Log[192];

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
  AsciiSPrint (
    Log,
    sizeof (Log),
    "BKL set=%u val=%02x st13=%u st1=%u",
    (UINTN)On,
    (UINTN)Value,
    (UINTN)St13,
    (UINTN)St1
    );
  UkeEspLog (Log);
  mUkeBacklightOn = On;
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

  UkeGopFill (0U, 0U, mUkeFbWidth, mUkeFbHeight, Bg);
  UkeGopFill (0U, 0U, mUkeFbWidth, 12U, Cyan);

  Y = (mUkeFbHeight * 76U) / 2136U;
  UkeGopDrawCentered (L"关机充电中", Y, 2U, Cyan);

  Y = (mUkeFbHeight * 300U) / 2136U;
  if (SocPending) {
    UkeGopDrawCentered (L"电量 估算中", Y, 3U, Yellow);
    UkeOffModeDrawBar (0U);
  } else {
    if (SocApprox) {
      UnicodeSPrint (Line, sizeof (Line), L"电量~%3d%%", (INTN)Soc);
    } else {
      UnicodeSPrint (Line, sizeof (Line), L"电量 %3d%%", (INTN)Soc);
    }
    UkeGopDrawCentered (Line, Y, 3U, Yellow);
    UkeOffModeDrawBar (Soc);
  }

  Y = (mUkeFbHeight * 660U) / 2136U;
  Step = (mUkeFbHeight * 164U) / 2136U;
  if (Step < 100U) {
    Step = 100U;
  }
  UnicodeSPrint (Line, sizeof (Line), L"电压 %4d mV", (INTN)VoltageMv);
  UkeGopDrawCentered (Line, Y, 2U, White);
  Y += Step;
  UnicodeSPrint (Line, sizeof (Line), L"电流 %4d mA", (INTN)ChargeMa);
  UkeGopDrawCentered (Line, Y, 2U, White);
  Y += Step;
  UnicodeSPrint (Line, sizeof (Line), L"温度 %2d C", (INTN)TempC);
  UkeGopDrawCentered (Line, Y, 2U, White);
  Y += Step;
  UkeGopDrawCentered (FastCharge ? L"快速充电中" : L"正在充电中", Y, 2U, Green);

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

STATIC EFI_EVENT  mUkeStartupTimer = NULL;

STATIC
VOID
EFIAPI
UkeStartupTimerNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  StartY;

  (VOID)Event;
  (VOID)Context;
  if ((mUkeFb == NULL) || (mUkeGop == NULL)) {
    return;
  }
  StartY = (mUkeFbHeight * 54U) / 100U;
  UkeGopFill (0U, StartY, mUkeFbWidth, mUkeFbHeight - StartY, UkeColor (4U, 8U, 20U));
}

STATIC
VOID
UkeStartStartupOverlay (
  VOID
  )
{
  if (mUkeStartupTimer != NULL) {
    return;
  }
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, UkeStartupTimerNotify, NULL, &mUkeStartupTimer))) {
    mUkeStartupTimer = NULL;
    return;
  }
  if (EFI_ERROR (gBS->SetTimer (mUkeStartupTimer, TimerPeriodic, 1000000U))) {
    gBS->CloseEvent (mUkeStartupTimer);
    mUkeStartupTimer = NULL;
  }
}

/* ---------------- off-mode charging loop ---------------- */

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
  UINTN                       Index;
  UINT8                       *Raw;
  UINT8                       KeyB0;
  UINT8                       LastKeyB0;
  UINT32                      KeyS0;
  UINT32                      LastKeyS0;
  CHAR8                       EspLog[256];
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
  BOOLEAN                     FirstReport;

  UkeConsoleSilence ();
  UkePatchTextOutInstances ();
  AsciiSPrint (
    EspLog,
    sizeof (EspLog),
    "PATCH locate=%r handles=%u patched=%u",
    mUkePatchLocateStatus,
    mUkePatchHandleCount,
    mUkePatchedTextOutCount
    );
  UkeEspLog (EspLog);
  UkeDisableChargerDebug ();
  UkeEspLog ("OFFMODE_ENTER");
  UkeChargerTrace ("OFFMODE_ENTER");
  Black = UkeColor (0U, 0U, 0U);
  (VOID)UkeGopInit ();

  UkeBacklightSet (TRUE);
  Status = gBS->LocateProtocol (&mUkeSpmiGuid, NULL, (VOID **)&Spmibus);
  PowerKeyAvailable = (!EFI_ERROR (Status) && (Spmibus != NULL) && (Spmibus->Read != NULL));
  AsciiSPrint (
    EspLog,
    sizeof (EspLog),
    "SPMI locate=%r has=%d use=%u",
    Status,
    (UINTN)(Spmibus != NULL),
    (UINTN)PowerKeyAvailable
    );
  UkeEspLog (EspLog);
  LastKeyB0 = 0xFFU;
  LastKeyS0 = 0xFFFFFFFFU;
  if (PowerKeyAvailable) {
    KeyB0 = 0U;
    KeyS0 = Spmibus->Read (Spmibus, 0U, 0U, 1U, 0x1310U, &KeyB0, 1U, NULL);
    AsciiSPrint (
      EspLog,
      sizeof (EspLog),
      "SPMI init st=%u b0=%02x",
      KeyS0,
      (UINTN)KeyB0
      );
    UkeEspLog (EspLog);
  }

  InitStatus = QcomCharger->Initialize (1U);
  ScreenOn = TRUE;
  PrevStable = FALSE;
  LongFired = FALSE;
  FirstReport = TRUE;
  Tick = 0U;
  IdleMs = 0U;
  HoldMs = 0U;
  PressTicks = 0U;
  ReleaseTicks = 0U;
  DisplaySoc = 0;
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

  for (;;) {
    RawPressed = FALSE;
    KeyB0 = 0U;
    KeyS0 = 0xFFFFFFFFU;
    if (PowerKeyAvailable) {
      KeyS0 = Spmibus->Read (Spmibus, 0U, 0U, 1U, 0x1310U, &KeyB0, 1U, NULL);
      if (KeyS0 == 0U) {
        RawPressed = ((KeyB0 & 0x80U) != 0U);
      }
      if ((KeyB0 != LastKeyB0) || (KeyS0 != LastKeyS0)) {
        AsciiSPrint (
          EspLog,
          sizeof (EspLog),
          "KEY tick=%u st=%u b0=%02x raw=%u",
          Tick,
          KeyS0,
          (UINTN)KeyB0,
          (UINTN)RawPressed
          );
        UkeEspLog (EspLog);
        LastKeyB0 = KeyB0;
        LastKeyS0 = KeyS0;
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
      AsciiSPrint (EspLog, sizeof (EspLog), "KEYDOWN tick=%u b0=%02x", Tick, (UINTN)KeyB0);
      UkeEspLog (EspLog);
    }
    if (StablePressed && !LongFired) {
      HoldMs += 20U;
      if (HoldMs >= 3000U) {
        LongFired = TRUE;
        UkeEspLog ("KEY LONG EXIT");
        UkeChargerTraceStatus ("OFFMODE_LONG_EXIT", EFI_SUCCESS);
        UkeDrawStartupUi ();
        UkeStartStartupOverlay ();
        UkeBacklightSet (TRUE);
        return;
      }
    }
    if (!StablePressed && PrevStable) {
      if (!LongFired) {
        ScreenOn = !ScreenOn;
        IdleMs = 0U;
        AsciiSPrint (EspLog, sizeof (EspLog), "KEY SHORT toggle screen=%u", (UINTN)ScreenOn);
        UkeEspLog (EspLog);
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
        UkeEspLog ("AUTO OFF");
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
        UkeChargerTraceStatus ("OFFMODE_UNPLUGGED", EFI_SUCCESS);
        UkeEspLog ("UNPLUGGED");
        UkeRestoreTextOutInstances ();
        UkeConsoleRestore ();
        gBS->Stall (500000U);
        gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0U, NULL);
        return;
      }

      Raw = (UINT8 *)&Bat;
      for (Index = 0U; Index < sizeof (Bat); Index++) {
        Raw[Index] = 0U;
      }
      Action = 0xFFFFFFFFU;
      ActionTaken = Action;
      TakeStatus = EFI_NOT_READY;
      GetStatus = QcomCharger->GetChargingAction (&Action, &Bat, 1U);
      if (!EFI_ERROR (GetStatus)) {
        ActionTaken = Action;
        if (Action == 0xFFFFFFFFU) {
          ActionTaken = (Tick == 0U) ? 1U : 3U;
        }
        TakeStatus = QcomCharger->TakeAction (ActionTaken, &Bat);
      }
      if (FirstReport) {
        UkeChargerTraceActionResult (Action, GetStatus, TakeStatus);
        FirstReport = FALSE;
      }
      if (!BatLogged && (Bat.BatteryVoltageMv > 3000)) {
        AsciiSPrint (
          EspLog,
          sizeof (EspLog),
          "BAT soc=%d v=%d i=%d t=%d",
          (INTN)Bat.StateOfCharge,
          (INTN)Bat.BatteryVoltageMv,
          (INTN)Bat.ChargeCurrentMa,
          (INTN)Bat.BatteryTemperatureC
          );
        UkeEspLog (EspLog);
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
        if (Bat.StateOfCharge != LastRawSoc) {
          AsciiSPrint (EspLog, sizeof (EspLog), "SOCRAW soc=%d", (INTN)Bat.StateOfCharge);
          UkeEspLog (EspLog);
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
          if (!UiDrawn) {
            UkeOffModeDrawUi (Soc, SocApprox, SocPending, ChargeMa, VoltageMv, TempC, FastCharge);
            UiDrawn = TRUE;
          } else {
            UkeOffModeUpdateUi (Soc, SocApprox, SocPending, ChargeMa, VoltageMv, TempC, FastCharge);
          }
        }
      }
    }

    Tick++;
    gBS->Stall (20000U);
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
  BOOLEAN                       OffMode = FALSE;

  Status = gBS->LocateProtocol (&mUkeChargerExGuid, NULL, (VOID **)&Charger);
  if (EFI_ERROR (Status) || (Charger == NULL)) {
    return;
  }
  Status = Charger->IsOffModeCharging (&OffMode);
  if (EFI_ERROR (Status) || !OffMode) {
    return;
  }
  Status = gBS->LocateProtocol (&mUkeQcomChargerGuid, NULL, (VOID **)&QcomCharger);
  if (EFI_ERROR (Status) || (QcomCharger == NULL)) {
    UkeChargerTraceStatus ("OFFMODE_NO_QCOM_PROTOCOL", Status);
    return;
  }
  UkeOffModeChargeLoop (Charger, QcomCharger);
}

STATIC VOID
EFIAPI
UkeOffModeHandlerRun (
  VOID
  )
{
  UkeHandleOffModeCharging ();
}

STATIC UKE_OFFMODE_HANDLER_PROTOCOL  mUkeOffModeHandler = {
  1U,
  UkeOffModeHandlerRun
};
STATIC EFI_HANDLE  mUkeOffModeHandlerHandle = NULL;

STATIC
VOID
UkeRegisterOffModeHandler (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_CHARGER_EX_PROTOCOL   *Charger = NULL;
  BOOLEAN                   OffMode = FALSE;

  if (mUkeOffModeHandlerHandle != NULL) {
    return;
  }
  Status = gBS->LocateProtocol (&mUkeChargerExGuid, NULL, (VOID **)&Charger);
  if (EFI_ERROR (Status) || (Charger == NULL)) {
    return;
  }
  Status = Charger->IsOffModeCharging (&OffMode);
  if (EFI_ERROR (Status) || !OffMode) {
    return;
  }
  Status = gBS->InstallProtocolInterface (
                  &mUkeOffModeHandlerHandle,
                  &mUkeOffModeHandlerGuid,
                  EFI_NATIVE_INTERFACE,
                  &mUkeOffModeHandler
                  );
  UkeChargerTraceStatus ("OFFMODE_HANDLER_REGISTERED", Status);
}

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
  UkeChargerTrace ("AFTER_CONSOLE");
  UkeRegisterOffModeHandler ();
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
  UkeChargerTrace ("UNABLE_TO_BOOT");
  return;
}

VOID
EFIAPI
DeviceBootManagerBdsEntry ()
{
  UkeChargerTrace ("BDS_ENTRY");
  return;
}
