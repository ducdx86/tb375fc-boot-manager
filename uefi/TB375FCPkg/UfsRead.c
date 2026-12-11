// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Handoff.h"

#if TB375FC_UFS_READ
#include <IndustryStandard/UfsHci.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>

#define HCI_BASE          0x112B0000
#define MTK_XO_CONTROL    0x140
#define MTK_REF_CLOCK     0x144
#define MTK_HW_VERSION    0x2240
#define UFS_MEMORY_MODE   0x300
#define MTK_UFS_CONTROL   0xC2000276
#define MTK_DEVICE_RESET  BIT1
#define SLOT              BIT0
#define RX_INTERRUPT     BIT0
#define INTERRUPT_ERRORS (BIT7 | BIT11 | BIT16 | BIT17 | BIT18)
#define GPT_LUN          2
#define BLOCK_SIZE       4096
// The data LUN size is read with READ CAPACITY: 62480383 on 256 GB units, 31240191 on 128 GB units.
#define LAST_LBA         mLastLba
#define MIN_LAST_LBA     0x1000000
#define MAX_LAST_LBA     0x10000000
STATIC UINT64 mLastLba;
#define UCD_ADDRESS      (TB375FC_UFS_DMA_BASE + 0x1000)
#define DATA_ADDRESS     (TB375FC_UFS_DMA_BASE + 0x2000)
#define RESPONSE_OFFSET  0x80
#define PRDT_OFFSET      0x100
#define MAX_READ_BLOCKS  ((TB375FC_UFS_DMA_SIZE - (DATA_ADDRESS - TB375FC_UFS_DMA_BASE)) / BLOCK_SIZE)

STATIC volatile UTP_TRD *CONST mRequest = (volatile UTP_TRD *)(UINTN)TB375FC_UFS_DMA_BASE;
STATIC volatile UINT8 *CONST mResponse = (volatile UINT8 *)(UINTN)(UCD_ADDRESS + RESPONSE_OFFSET);
STATIC volatile UINT8 *CONST mData = (volatile UINT8 *)(UINTN)DATA_ADDRESS;

STATIC UINT32
HciRead (UINTN Offset)
{
  return MmioRead32 (HCI_BASE + Offset);
}

STATIC VOID
HciWrite (UINTN Offset, UINT32 Value)
{
  MmioWrite32 (HCI_BASE + Offset, Value);
}

STATIC BOOLEAN
WaitRegister (UINTN Offset, UINT32 Mask, UINT32 Expected, UINTN Attempts)
{
  for (; Attempts != 0; Attempts--) {
    if ((HciRead (Offset) & Mask) == Expected) {
      return TRUE;
    }
    MicroSecondDelay (100);
  }
  return FALSE;
}

STATIC BOOLEAN
DmaLayoutMatches (CONST VOID *Fdt)
{
  CONST UINT32 *Ranges;
  CONST UINT32 *Reg;
  INT32 Length;
  INT32 Soc = FdtPathOffset (Fdt, "/soc");
  INT32 Ufs = FdtPathOffset (Fdt, "/soc/ufshci@112b0000");

  if (Soc < 0 || Ufs < 0) {
    return FALSE;
  }
  Reg = FdtGetProp (Fdt, Ufs, "reg", &Length);
  if (Reg == NULL || Length != 4 * sizeof (*Reg) ||
      Reg[0] != 0 || Fdt32ToCpu (Reg[1]) != HCI_BASE ||
      Reg[2] != 0 || Fdt32ToCpu (Reg[3]) != 0x3000 ||
      FdtGetProp (Fdt, Ufs, "iommus", NULL) != NULL ||
      FdtGetProp (Fdt, Soc, "iommu-map", NULL) != NULL) {
    return FALSE;
  }
  Ranges = FdtGetProp (Fdt, Soc, "dma-ranges", &Length);
  return Ranges != NULL && Length == 6 * sizeof (*Ranges) &&
         Ranges[0] == 0 && Ranges[1] == 0 && Ranges[2] == 0 && Ranges[3] == 0 &&
         Fdt32ToCpu (Ranges[4]) == 16 && Ranges[5] == 0;
}

STATIC BOOLEAN
ResetUfsDevice (VOID)
{
  ARM_SMC_ARGS Assert = { 0 };
  ARM_SMC_ARGS Release = { 0 };

  Assert.Arg0 = MTK_UFS_CONTROL;
  Assert.Arg1 = MTK_DEVICE_RESET;
  ArmCallSmc (&Assert);
  MicroSecondDelay (10);
  Release.Arg0 = MTK_UFS_CONTROL;
  Release.Arg1 = MTK_DEVICE_RESET;
  Release.Arg2 = 1;
  ArmCallSmc (&Release);
  MicroSecondDelay (10000);
  return Assert.Arg0 == 0 && Release.Arg0 == 0;
}

STATIC BOOLEAN
EstablishLink (VOID)
{
  HciWrite (UFS_HC_ENABLE_OFFSET, UFS_HC_HCE_EN);
  MicroSecondDelay (600);
  if (!WaitRegister (UFS_HC_ENABLE_OFFSET, UFS_HC_HCE_EN, UFS_HC_HCE_EN, 1000) ||
      !WaitRegister (UFS_HC_STATUS_OFFSET, UFS_HC_HCS_UCRDY, UFS_HC_HCS_UCRDY, 1000)) {
    return FALSE;
  }
  HciWrite (UFS_HC_IS_OFFSET, UFS_HC_IS_UCCS);
  if ((HciRead (UFS_HC_IS_OFFSET) & UFS_HC_IS_UCCS) != 0) {
    return FALSE;
  }
  HciWrite (UFS_HC_UCMD_ARG1_OFFSET, 0);
  HciWrite (UFS_HC_UCMD_ARG2_OFFSET, 0);
  HciWrite (UFS_HC_UCMD_ARG3_OFFSET, 0);
  HciWrite (UFS_HC_UIC_CMD_OFFSET, UfsUicDmeLinkStartup);
  if (!WaitRegister (UFS_HC_IS_OFFSET, UFS_HC_IS_UCCS, UFS_HC_IS_UCCS, 10000) ||
      (HciRead (UFS_HC_UCMD_ARG2_OFFSET) & 0xFF) != 0) {
    return FALSE;
  }
  HciWrite (UFS_HC_IS_OFFSET, UFS_HC_IS_UCCS);
  return WaitRegister (UFS_HC_STATUS_OFFSET, 0xF, 0xF, 1000);
}

STATIC BOOLEAN
Submit (CONST UINT8 Packet[32], UINT32 Bytes, CONST VOID *WriteBuffer)
{
  volatile UINT32 *Prdt = (volatile UINT32 *)(UINTN)(UCD_ADDRESS + PRDT_OFFSET);
  UINTN Attempt;
  UINT32 Doorbell = SLOT, Interrupt = 0;

  if (HciRead (UFS_HC_UTRLDBR_OFFSET) != 0 || HciRead (UFS_HC_UTRLRSR_OFFSET) != 0) {
    return FALSE;
  }
  ZeroMem ((VOID *)(UINTN)TB375FC_UFS_DMA_BASE, sizeof (*mRequest));
  ZeroMem ((VOID *)(UINTN)UCD_ADDRESS, PRDT_OFFSET + 16);
  if (Bytes != 0) {
    if (WriteBuffer == NULL) {
      ZeroMem ((VOID *)(UINTN)DATA_ADDRESS, Bytes);
    } else {
      CopyMem ((VOID *)(UINTN)DATA_ADDRESS, WriteBuffer, Bytes);
    }
    Prdt[0] = DATA_ADDRESS;
    Prdt[3] = Bytes - 1;
    mRequest->PrdtL = 1;
    mRequest->PrdtO = PRDT_OFFSET / sizeof (UINT32);
    mRequest->Dd = WriteBuffer == NULL ? 2 : 1;
  }
  CopyMem ((VOID *)(UINTN)UCD_ADDRESS, Packet, 32);
  mRequest->Int = 1;
  mRequest->Ct = 1;
  mRequest->Ocs = UFS_HC_TRD_OCS_INIT_VALUE;
  mRequest->UcdBa = UCD_ADDRESS >> 7;
  mRequest->RuO = RESPONSE_OFFSET / sizeof (UINT32);
  mRequest->RuL = (PRDT_OFFSET - RESPONSE_OFFSET) / sizeof (UINT32);

  HciWrite (UFS_HC_IS_OFFSET, RX_INTERRUPT);
  HciWrite (UFS_HC_UTRLRSR_OFFSET, UFS_HC_UTRLRSR);
  if ((HciRead (UFS_HC_UTRLRSR_OFFSET) & SLOT) == 0) {
    return FALSE;
  }
  __asm__ volatile ("dsb sy" ::: "memory");
  HciWrite (UFS_HC_UTRLDBR_OFFSET, SLOT);
  for (Attempt = 0; Attempt < 10000; Attempt++) {
    Doorbell = HciRead (UFS_HC_UTRLDBR_OFFSET);
    Interrupt = HciRead (UFS_HC_IS_OFFSET);
    if ((Doorbell & SLOT) == 0 || (Interrupt & INTERRUPT_ERRORS) != 0) {
      break;
    }
    MicroSecondDelay (100);
  }
  __asm__ volatile ("dsb sy" ::: "memory");
  HciWrite (UFS_HC_UTRLRSR_OFFSET, 0);
  return WaitRegister (UFS_HC_UTRLRSR_OFFSET, SLOT, 0, 1000) &&
         Doorbell == 0 && (Interrupt & INTERRUPT_ERRORS) == 0 &&
         mRequest->Ocs == 0 && mResponse[3] == Packet[3];
}

STATIC BOOLEAN
DeviceInit (VOID)
{
  UINT8 Packet[32] = { 0 };
  UINTN Attempt;

  Packet[3] = 0x5A;
  if (!Submit (Packet, 0, NULL) || mResponse[0] != 0x20 || mResponse[6] != 0) {
    return FALSE;
  }

  // fDeviceInit is the volatile flag used by the standard UFS initialization.
  Packet[0] = 0x16;
  Packet[5] = 0x81;
  Packet[12] = 6;
  Packet[13] = 1;
  for (Attempt = 0; Attempt <= 20; Attempt++) {
    Packet[3]++;
    if (!Submit (Packet, 0, NULL) || mResponse[0] != 0x36 || mResponse[5] != Packet[5] ||
        mResponse[6] != 0 || mResponse[12] != Packet[12] || mResponse[13] != Packet[13]) {
      return FALSE;
    }
    if (Packet[12] == 5 && mResponse[23] == 0) {
      return TRUE;
    }
    Packet[5] = 1;
    Packet[12] = 5;
    MicroSecondDelay (10000);
  }
  return FALSE;
}

STATIC UINT64
ReadBigEndian (volatile CONST UINT8 *Bytes, UINTN Length)
{
  UINT64 Value = 0;
  while (Length-- != 0) {
    Value = (Value << 8) | *Bytes++;
  }
  return Value;
}

STATIC BOOLEAN
ReadCapacity (VOID)
{
  UINT8 Packet[32] = { 0x01, 0x40, GPT_LUN, 0x80 };
  UINTN Attempt;

  Packet[15] = 32;
  Packet[16] = 0x9E; // READ CAPACITY(16)
  Packet[17] = 0x10;
  Packet[29] = 32;
  for (Attempt = 0; Attempt < 3; Attempt++) {
    Packet[3]++;
    if (!Submit (Packet, 32, NULL) || mResponse[0] != 0x21 || mResponse[2] != GPT_LUN) {
      return FALSE;
    }
    if (mResponse[6] == 0 && mResponse[7] == 0) {
      if ((mResponse[1] & 0x60) != 0 || ReadBigEndian (mResponse + 12, 4) != 0 ||
          ReadBigEndian (mData + 8, 4) != BLOCK_SIZE) {
        return FALSE;
      }
      mLastLba = ReadBigEndian (mData, 8);
      return mLastLba >= MIN_LAST_LBA && mLastLba <= MAX_LAST_LBA;
    }
    // Retry only a power-on Unit Attention with well-formed SCSI sense data.
    if (mResponse[7] != 2 || ReadBigEndian (mResponse + 32, 2) < 3 ||
        !(((mResponse[34] & 0x7E) == 0x70 && (mResponse[36] & 0xF) == 6) ||
          ((mResponse[34] & 0x7E) == 0x72 && (mResponse[35] & 0xF) == 6))) {
      return FALSE;
    }
  }
  return FALSE;
}

STATIC BOOLEAN
ReadDisk (UINT32 Lba, UINT8 BlockCount, VOID *Buffer)
{
  UINT8 Packet[32] = { 0x01, 0x40, GPT_LUN, 0xA0 };
  UINT32 Bytes = BlockCount * BLOCK_SIZE;

  Packet[13] = (UINT8)(Bytes >> 16);
  Packet[14] = (UINT8)(Bytes >> 8);
  Packet[16] = 0x28; // READ(10)
  Packet[18] = (UINT8)(Lba >> 24);
  Packet[19] = (UINT8)(Lba >> 16);
  Packet[20] = (UINT8)(Lba >> 8);
  Packet[21] = (UINT8)Lba;
  Packet[24] = BlockCount;
  if (!Submit (Packet, Bytes, NULL) || mResponse[0] != 0x21 || mResponse[2] != GPT_LUN ||
      mResponse[6] != 0 || mResponse[7] != 0 || (mResponse[1] & 0x60) != 0 ||
      ReadBigEndian (mResponse + 12, 4) != 0) {
    return FALSE;
  }
  CopyMem (Buffer, (CONST VOID *)(UINTN)DATA_ADDRESS, Bytes);
  return TRUE;
}

STATIC BOOLEAN
ReadPrimaryGpt (UINT32 *SectorCrc)
{
  UINT8 Sector[BLOCK_SIZE];
  UINT32 HeaderSize, HeaderCrc;

  if (!ReadDisk (1, 1, Sector)) {
    return FALSE;
  }
  HeaderSize = ReadUnaligned32 ((CONST UINT32 *)(Sector + 12));
  if (CompareMem (Sector, "EFI PART", 8) != 0 || HeaderSize < 92 || HeaderSize > sizeof (Sector) ||
      ReadUnaligned64 ((CONST UINT64 *)(Sector + 24)) != 1 ||
      ReadUnaligned64 ((CONST UINT64 *)(Sector + 32)) != LAST_LBA) {
    return FALSE;
  }
  *SectorCrc = CalculateCrc32 (Sector, sizeof (Sector));
  HeaderCrc = ReadUnaligned32 ((CONST UINT32 *)(Sector + 16));
  ZeroMem (Sector + 16, sizeof (HeaderCrc));
  return CalculateCrc32 (Sector, HeaderSize) == HeaderCrc;
}

STATIC struct {
  UINT32 Clock;
  UINT32 ListBase;
  UINT32 ListBaseUpper;
  BOOLEAN Owned;
} mController;

STATIC EFI_STATUS
StopController (VOID)
{
  if (!mController.Owned) {
    return EFI_SUCCESS;
  }
  HciWrite (UFS_HC_ENABLE_OFFSET, 0);
  if (!WaitRegister (UFS_HC_ENABLE_OFFSET, UFS_HC_HCE_EN, 0, 1000)) {
    return EFI_DEVICE_ERROR;
  }
  HciWrite (UFS_HC_UTRLBA_OFFSET, mController.ListBase);
  HciWrite (UFS_HC_UTRLBAU_OFFSET, mController.ListBaseUpper);
  HciWrite (MTK_XO_CONTROL, mController.Clock);
  mController.Owned = FALSE;
  return EFI_SUCCESS;
}

STATIC CONST CHAR8 *
StartController (CONST LK_HANDOFF *Handoff, CHAR8 *Evidence, UINTN EvidenceSize, BOOLEAN *Verified)
{
  CONST CHAR8 *Status = "UFS GUARD FAIL";
  UINT32 SectorCrc = 0;

  *Verified = FALSE;
  Evidence[0] = '\0';
  // Match the Xiaomi MT6897 reset path only with an idle, unclaimed Lenovo HCI
  // and the identity DMA range observed in the LK DTB.
  if (!DmaLayoutMatches (Handoff->Fdt) || HciRead (UFS_HC_VER_OFFSET) != 0x400 ||
      HciRead (MTK_HW_VERSION) != 0x01440000 || (HciRead (MTK_REF_CLOCK) & 3) != 3 ||
      HciRead (UFS_HC_ENABLE_OFFSET) != 0 || HciRead (UFS_HC_IE_OFFSET) != 0 ||
      (HciRead (UFS_MEMORY_MODE) & BIT0) != 0 ||
      HciRead (UFS_HC_UTRLRSR_OFFSET) != 0 || HciRead (UFS_HC_UTMRLRSR_OFFSET) != 0 ||
      HciRead (UFS_HC_UTRLDBR_OFFSET) != 0 || HciRead (UFS_HC_UTMRLDBR_OFFSET) != 0) {
    return Status;
  }
  mController.ListBase = HciRead (UFS_HC_UTRLBA_OFFSET);
  mController.ListBaseUpper = HciRead (UFS_HC_UTRLBAU_OFFSET);
  if (!ResetUfsDevice ()) {
    return "UFS RESET FAIL";
  }

  mController.Clock = HciRead (MTK_XO_CONTROL);
  mController.Owned = TRUE;
  HciWrite (MTK_XO_CONTROL, mController.Clock | BIT7);
  if (HciRead (MTK_XO_CONTROL) != (mController.Clock | BIT7) || !EstablishLink ()) {
    Status = "UFS LINK FAIL";
  } else {
    HciWrite (UFS_HC_UTRLBA_OFFSET, TB375FC_UFS_DMA_BASE);
    HciWrite (UFS_HC_UTRLBAU_OFFSET, 0);
    Status = "UFS DEVICE INIT FAIL";
    if (HciRead (UFS_HC_UTRLBA_OFFSET) == TB375FC_UFS_DMA_BASE &&
        HciRead (UFS_HC_UTRLBAU_OFFSET) == 0 && DeviceInit ()) {
      Status = "UFS CAPACITY FAIL";
      if (ReadCapacity ()) {
        *Verified = ReadPrimaryGpt (&SectorCrc);
        Status = *Verified ? "UFS GPT READ OK" : "UFS GPT READ FAIL";
      }
    }
  }

  AsciiSPrint (Evidence, EvidenceSize, "TB375FC: %a HCS=%08x IS=%08x LUN=2 LBA=1 CRC=%08x\r\n",
               Status, HciRead (UFS_HC_STATUS_OFFSET), HciRead (UFS_HC_IS_OFFSET), SectorCrc);
  return Status;
}

CONST CHAR8 *
ReadUfsGpt (CONST LK_HANDOFF *Handoff, CHAR8 *Evidence, UINTN EvidenceSize)
{
  BOOLEAN Verified;
  CONST CHAR8 *Status = StartController (Handoff, Evidence, EvidenceSize, &Verified);
  return EFI_ERROR (StopController ()) ? "UFS STOP FAIL" : Status;
}


#if TB375FC_UFS_BLOCK
STATIC EFI_BOOT_SERVICES *mBoot;
STATIC EFI_HANDLE mDisk;
STATIC EFI_BLOCK_IO_MEDIA mMedia = {
  .MediaId = 1,
  .MediaPresent = TRUE,
  .ReadOnly = TRUE,
  .BlockSize = BLOCK_SIZE,
  .IoAlign = 1,
  .LastBlock = 0
};
STATIC struct {
  UFS_DEVICE_PATH Ufs;
  EFI_DEVICE_PATH_PROTOCOL End;
} mDiskPath = {
  { { MESSAGING_DEVICE_PATH, MSG_UFS_DP, { sizeof (UFS_DEVICE_PATH), 0 } }, 0, GPT_LUN },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_STATUS EFIAPI
ResetBlockIo (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN ExtendedVerification)
{
  return mMedia.MediaPresent ? EFI_SUCCESS : EFI_NO_MEDIA;
}

STATIC EFI_STATUS EFIAPI
ReadBlocks (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN BufferSize, VOID *Buffer)
{
  UINTN Blocks, Count;
  UINT8 *Destination = Buffer;
  EFI_TPL Previous;
  BOOLEAN ReadOk;

  if (!mMedia.MediaPresent) {
    return EFI_NO_MEDIA;
  }
  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (BufferSize % BLOCK_SIZE != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  Blocks = BufferSize / BLOCK_SIZE;
  if (Lba > LAST_LBA || Blocks > LAST_LBA - Lba + 1) {
    return EFI_INVALID_PARAMETER;
  }
  for (; Blocks != 0; Blocks -= Count) {
    Count = MIN (Blocks, MAX_READ_BLOCKS);
    Previous = mBoot->RaiseTPL (TPL_NOTIFY);
    ReadOk = mMedia.MediaPresent && ReadDisk ((UINT32)Lba, (UINT8)Count, Destination);
    if (!ReadOk) {
      mMedia.MediaPresent = FALSE;
    }
    mBoot->RestoreTPL (Previous);
    if (!ReadOk) {
      return EFI_DEVICE_ERROR;
    }
    Lba += Count;
    Destination += Count * BLOCK_SIZE;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
WriteBlocks (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN BufferSize, VOID *Buffer)
{
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI
FlushBlocks (EFI_BLOCK_IO_PROTOCOL *This)
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, ResetBlockIo, ReadBlocks, WriteBlocks, FlushBlocks
};

#if TB375FC_ARCH_BOOT
EFI_STATUS
QuiesceUfsDisk (VOID)
{
  mMedia.MediaPresent = FALSE;
  return StopController ();
}
#endif

EFI_STATUS
CloseUfsDisk (EFI_BOOT_SERVICES *Boot)
{
  EFI_STATUS Status = EFI_SUCCESS;
  EFI_STATUS Stopped;

  mMedia.MediaPresent = FALSE;
  if (mDisk != NULL) {
    Boot->DisconnectController (mDisk, NULL, NULL);
    Status = Boot->UninstallMultipleProtocolInterfaces (
                     mDisk, &gEfiBlockIoProtocolGuid, &mBlockIo,
                     &gEfiDevicePathProtocolGuid, &mDiskPath, NULL
                     );
    if (!EFI_ERROR (Status)) {
      mDisk = NULL;
    }
  }
  Stopped = StopController ();
  return EFI_ERROR (Stopped) ? Stopped : Status;
}

CONST CHAR8 *
ExposeUfsDisk (CONST LK_HANDOFF *Handoff, EFI_BOOT_SERVICES *Boot, CHAR8 *Evidence, UINTN EvidenceSize)
{
  BOOLEAN Verified;
  CONST CHAR8 *Result = StartController (Handoff, Evidence, EvidenceSize, &Verified);
  EFI_STATUS Status;

  if (!Verified) {
    return EFI_ERROR (StopController ()) ? "UFS STOP FAIL" : Result;
  }
  mBoot = Boot;
  mMedia.MediaPresent = TRUE;
  mMedia.LastBlock = mLastLba;
  Status = Boot->InstallMultipleProtocolInterfaces (
                   &mDisk, &gEfiDevicePathProtocolGuid, &mDiskPath,
                   &gEfiBlockIoProtocolGuid, &mBlockIo, NULL
                   );
  if (!EFI_ERROR (Status)) {
    Status = Boot->ConnectController (mDisk, NULL, NULL, FALSE);
    if (!EFI_ERROR (Status) && mMedia.MediaPresent) {
      return "UFS BLOCK IO OK";
    }
  }
  return EFI_ERROR (CloseUfsDisk (Boot)) ? "UFS STOP FAIL" : "UFS BLOCK IO FAIL";
}
#endif
#endif
