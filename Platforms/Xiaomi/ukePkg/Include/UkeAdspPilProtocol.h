/** @file
  UKE ADSP PIL loader protocol shared between UkeUsbHostDxe and the
  off-mode charging boot manager library.
**/

#ifndef UKE_ADSP_PIL_PROTOCOL_H_
#define UKE_ADSP_PIL_PROTOCOL_H_

#include <Uefi.h>

#define UKE_ADSP_PIL_PROTOCOL_GUID \
  { 0x9e3f1c2a, 0x6d7b, 0x4f10, { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x07, 0x18 } }

typedef struct {
  UINT64    Revision;
  VOID      (EFIAPI *EnsureAdspLoaded) (VOID);
} UKE_ADSP_PIL_PROTOCOL;

#endif
