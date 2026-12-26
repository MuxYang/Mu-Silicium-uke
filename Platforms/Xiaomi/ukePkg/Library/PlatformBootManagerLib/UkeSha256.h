/** @file
  Minimal SHA-256 implementation for the uke off-mode charger image whitelist.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef UKE_SHA256_H_
#define UKE_SHA256_H_

#include <Uefi.h>

typedef struct {
  UINT32    State[8];
  UINT64    BitLength;
  UINT8     Buffer[64];
  UINTN     BufferSize;
} UKE_SHA256_CTX;

VOID
UkeSha256Init (
  OUT UKE_SHA256_CTX  *Ctx
  );

VOID
UkeSha256Update (
  IN OUT UKE_SHA256_CTX  *Ctx,
  IN CONST VOID          *Data,
  IN UINTN               DataSize
  );

VOID
UkeSha256Final (
  IN OUT UKE_SHA256_CTX  *Ctx,
  OUT UINT8              Digest[32]
  );

#endif
