// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Handoff.h"

#if TB375FC_ARCH_BOOT
#include <Guid/EventGroup.h>
#include <Guid/Fdt.h>
#include <Library/BaseLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/ResetSystemLib.h>
#include <Protocol/Cpu.h>

#define EFI_ARCH_RAM_BASE 0x50000000ULL
#define EFI_ARCH_RAM_END  0x60000000ULL

STATIC UINT64
CellPair (CONST UINT32 *Cells)
{
  return ((UINT64)Fdt32ToCpu (Cells[0]) << 32) | Fdt32ToCpu (Cells[1]);
}

STATIC BOOLEAN
ValidateAdditionalRam (CONST VOID *Fdt, UINT64 RamBase, UINT64 RamEnd)
{
  INT32 Memory = FdtPathOffset (Fdt, "/memory");
  INT32 Reserved = FdtPathOffset (Fdt, "/reserved-memory");
  CONST UINT32 *Reg;
  CONST UINT32 *ReserveMap;
  UINT32 ReserveOffset = FdtOffsetMemRsvmap (Fdt);
  INT32 Node, Length, Index;
  UINT64 Base, Size;

  // A future /memreserve entry must be accounted for in both the EFI and
  // native Linux maps. The verified LK handoff has an empty reserve map.
  if (Memory < 0 || Reserved < 0 || ReserveOffset + 16 > FdtOffsetDtStruct (Fdt)) {
    return FALSE;
  }
  ReserveMap = (CONST UINT32 *)((CONST UINT8 *)Fdt + ReserveOffset);
  if (CellPair (ReserveMap) != 0 || CellPair (ReserveMap + 2) != 0) {
    return FALSE;
  }
  Reg = FdtGetProp (Fdt, Memory, "reg", &Length);
  // One bank at 0x40000000: 8 GiB (0x200000000) or 12 GiB (0x300000000) units.
  if (Reg == NULL || Length != 16 || CellPair (Reg) != 0x40000000 ||
      (CellPair (Reg + 2) != 0x200000000ULL && CellPair (Reg + 2) != 0x300000000ULL) ||
      RamEnd > 0x40000000ULL + CellPair (Reg + 2)) {
    return FALSE;
  }

  FdtForEachSubnode (Node, Fdt, Reserved) {
    Reg = FdtGetProp (Fdt, Node, "reg", &Length);
    if (Reg == NULL) {
      if (Length != -FDT_ERR_NOTFOUND) {
        return FALSE;
      }
      continue;
    }
    if (Length <= 0 || Length % 16 != 0) {
      return FALSE;
    }
    for (Index = 0; Index < Length / 4; Index += 4) {
      Base = CellPair (Reg + Index);
      Size = CellPair (Reg + Index + 2);
      if (Size != 0 && (Size > MAX_UINT64 - Base ||
          (Base < RamEnd && Base + Size > RamBase))) {
        return FALSE;
      }
    }
  }
  return Node == -FDT_ERR_NOTFOUND;
}

STATIC VOID EFIAPI
ArchExitBootServices (EFI_EVENT Event, VOID *Context)
{
  CONST LK_HANDOFF *Handoff = Context;

  if (EFI_ERROR (QuiesceUfsDisk ())) {
    Report ("TB375FC: EFI EXIT UFS STOP FAILED\r\n", Handoff->Ramoops);
    ResetWarm ();
    CpuDeadLoop ();
  }
  Report ("TB375FC: EFI EXIT BOOT SERVICES; UFS QUIESCED\r\n", Handoff->Ramoops);
}

STATIC EFI_STATUS
AddRam (EFI_CPU_ARCH_PROTOCOL *Cpu, UINT64 Base, UINT64 End)
{
  EFI_STATUS Status;

  Status = Cpu->SetMemoryAttributes (Cpu, Base, End - Base, EFI_MEMORY_WB);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, Base, End - Base, EFI_MEMORY_WB);
}


EFI_STATUS
PrepareArchBoot (CONST LK_HANDOFF *Handoff, EFI_BOOT_SERVICES *Boot)
{
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  EFI_EVENT ExitEvent;
  EFI_STATUS Status;
  VOID *Fdt;
  INT32 Chosen;
  UINTN FdtCapacity = Handoff->Size + SIZE_4KB;
#if TB375FC_DIRECT
  UINT64 HighEnd;
#endif

  if (!ValidateAdditionalRam (Handoff->Fdt, EFI_ARCH_RAM_BASE, EFI_ARCH_RAM_END)) {
    return EFI_UNSUPPORTED;
  }
  Status = Boot->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = AddRam (Cpu, EFI_ARCH_RAM_BASE, EFI_ARCH_RAM_END);
  if (EFI_ERROR (Status)) {
    return Status;
  }
#if TB375FC_DIRECT
  // These two ranges were checked against the fixed reservations of
  // LineageOS A, LK B and the native Arch DT. Leave all other gaps alone.
  // The 8 GiB unit keeps its secure/TEE reservations at 0x23BC00000 and
  // above, so its high window stops at 0x230000000.
  HighEnd = ValidateAdditionalRam (Handoff->Fdt, 0x1C0000000ULL, 0x2C0000000ULL) ?
            0x2C0000000ULL : 0x230000000ULL;
  if (!ValidateAdditionalRam (Handoff->Fdt, EFI_ARCH_RAM_END, 0x6D000000) ||
      !ValidateAdditionalRam (Handoff->Fdt, 0x1C0000000ULL, HighEnd)) {
    return EFI_UNSUPPORTED;
  }
  Status = AddRam (Cpu, EFI_ARCH_RAM_END, 0x6D000000);
  if (!EFI_ERROR (Status)) {
    Status = AddRam (Cpu, 0x1C0000000ULL, HighEnd);
  }
  if (EFI_ERROR (Status)) {
    return Status;
  }
#endif
  Status = Boot->AllocatePool (EfiLoaderData, FdtCapacity, &Fdt);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (FdtOpenInto (Handoff->Fdt, Fdt, (INT32)FdtCapacity) != 0) {
    Boot->FreePool (Fdt);
    return EFI_COMPROMISED_DATA;
  }
  Chosen = FdtPathOffset (Fdt, "/chosen");
  if (Chosen < 0 || FdtSetPropEmpty (Fdt, Chosen, "tb375fc,uefi-trial") != 0) {
    Boot->FreePool (Fdt);
    return EFI_COMPROMISED_DATA;
  }
  // The native kernel already contains its initramfs. LK's Android initrd is stale.
  FdtDelProp (Fdt, Chosen, "linux,initrd-start");
  FdtDelProp (Fdt, Chosen, "linux,initrd-end");
  Status = Boot->CreateEventEx (
                   EVT_NOTIFY_SIGNAL, TPL_NOTIFY, ArchExitBootServices, Handoff,
                   &gEfiEventExitBootServicesGuid, &ExitEvent
                   );
  if (!EFI_ERROR (Status)) {
    Status = Boot->InstallConfigurationTable (&gFdtTableGuid, Fdt);
    if (EFI_ERROR (Status)) {
      Boot->CloseEvent (ExitEvent);
    }
  }
  if (EFI_ERROR (Status)) {
    Boot->FreePool (Fdt);
  }
  return Status;
}
#endif
