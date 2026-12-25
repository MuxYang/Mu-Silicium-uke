/** @file
  Minimal SHA-256 implementation for the uke off-mode charger image whitelist.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include "UkeSha256.h"

STATIC CONST UINT32  mSha256K[64] = {
  0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
  0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
  0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
  0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
  0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
  0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
  0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
  0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
  0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
  0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
  0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
  0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
  0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
  0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
  0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
  0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

STATIC
VOID
UkeSha256Transform (
  IN OUT UKE_SHA256_CTX  *Ctx,
  IN CONST UINT8         *Block
  )
{
  UINT32  W[64];
  UINT32  A;
  UINT32  B;
  UINT32  C;
  UINT32  D;
  UINT32  E;
  UINT32  F;
  UINT32  G;
  UINT32  H;
  UINT32  T1;
  UINT32  T2;
  UINT32  S0;
  UINT32  S1;
  UINTN   Index;

  for (Index = 0U; Index < 16U; Index++) {
    W[Index] = ((UINT32)Block[Index * 4U] << 24) |
               ((UINT32)Block[Index * 4U + 1U] << 16) |
               ((UINT32)Block[Index * 4U + 2U] << 8) |
               (UINT32)Block[Index * 4U + 3U];
  }
  for (Index = 16U; Index < 64U; Index++) {
    S0 = RRotU32 (W[Index - 15U], 7U) ^ RRotU32 (W[Index - 15U], 18U) ^ (W[Index - 15U] >> 3);
    S1 = RRotU32 (W[Index - 2U], 17U) ^ RRotU32 (W[Index - 2U], 19U) ^ (W[Index - 2U] >> 10);
    W[Index] = W[Index - 16U] + S0 + W[Index - 7U] + S1;
  }

  A = Ctx->State[0];
  B = Ctx->State[1];
  C = Ctx->State[2];
  D = Ctx->State[3];
  E = Ctx->State[4];
  F = Ctx->State[5];
  G = Ctx->State[6];
  H = Ctx->State[7];

  for (Index = 0U; Index < 64U; Index++) {
    S1 = RRotU32 (E, 6U) ^ RRotU32 (E, 11U) ^ RRotU32 (E, 25U);
    T1 = H + S1 + ((E & F) ^ ((~E) & G)) + mSha256K[Index] + W[Index];
    S0 = RRotU32 (A, 2U) ^ RRotU32 (A, 13U) ^ RRotU32 (A, 22U);
    T2 = S0 + ((A & B) ^ (A & C) ^ (B & C));
    H = G;
    G = F;
    F = E;
    E = D + T1;
    D = C;
    C = B;
    B = A;
    A = T1 + T2;
  }

  Ctx->State[0] += A;
  Ctx->State[1] += B;
  Ctx->State[2] += C;
  Ctx->State[3] += D;
  Ctx->State[4] += E;
  Ctx->State[5] += F;
  Ctx->State[6] += G;
  Ctx->State[7] += H;
}

VOID
UkeSha256Init (
  OUT UKE_SHA256_CTX  *Ctx
  )
{
  Ctx->State[0] = 0x6a09e667U;
  Ctx->State[1] = 0xbb67ae85U;
  Ctx->State[2] = 0x3c6ef372U;
  Ctx->State[3] = 0xa54ff53aU;
  Ctx->State[4] = 0x510e527fU;
  Ctx->State[5] = 0x9b05688cU;
  Ctx->State[6] = 0x1f83d9abU;
  Ctx->State[7] = 0x5be0cd19U;
  Ctx->BitLength = 0U;
  Ctx->BufferSize = 0U;
}

VOID
UkeSha256Update (
  IN OUT UKE_SHA256_CTX  *Ctx,
  IN CONST VOID          *Data,
  IN UINTN               DataSize
  )
{
  CONST UINT8  *Bytes;
  UINTN        CopySize;

  Bytes = (CONST UINT8 *)Data;
  Ctx->BitLength += (UINT64)DataSize * 8U;
  while (DataSize > 0U) {
    CopySize = 64U - Ctx->BufferSize;
    if (CopySize > DataSize) {
      CopySize = DataSize;
    }
    CopyMem (Ctx->Buffer + Ctx->BufferSize, Bytes, CopySize);
    Ctx->BufferSize += CopySize;
    Bytes += CopySize;
    DataSize -= CopySize;
    if (Ctx->BufferSize == 64U) {
      UkeSha256Transform (Ctx, Ctx->Buffer);
      Ctx->BufferSize = 0U;
    }
  }
}

VOID
UkeSha256Final (
  IN OUT UKE_SHA256_CTX  *Ctx,
  OUT UINT8              Digest[32]
  )
{
  UINTN  Index;
  UINTN  PadSize;
  UINT8  Pad[64];
  UINT64 BitLength;

  BitLength = Ctx->BitLength;
  SetMem (Pad, sizeof (Pad), 0U);
  Pad[0] = 0x80U;
  PadSize = (Ctx->BufferSize < 56U) ? (56U - Ctx->BufferSize) : (120U - Ctx->BufferSize);
  UkeSha256Update (Ctx, Pad, PadSize);
  for (Index = 0U; Index < 8U; Index++) {
    Pad[Index] = (UINT8)(BitLength >> (56U - Index * 8U));
  }
  UkeSha256Update (Ctx, Pad, 8U);
  for (Index = 0U; Index < 8U; Index++) {
    Digest[Index * 4U] = (UINT8)(Ctx->State[Index] >> 24);
    Digest[Index * 4U + 1U] = (UINT8)(Ctx->State[Index] >> 16);
    Digest[Index * 4U + 2U] = (UINT8)(Ctx->State[Index] >> 8);
    Digest[Index * 4U + 3U] = (UINT8)Ctx->State[Index];
  }
}
