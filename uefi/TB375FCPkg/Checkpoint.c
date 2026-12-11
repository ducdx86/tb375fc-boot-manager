// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Uefi.h>
#include <Base.h>
#include <Library/BaseLib.h>
#include <Library/PrintLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include <Library/IoLib.h>

#include "Handoff.h"

VOID
Report (CONST CHAR8 *Message, BOOLEAN Ramoops)
{
#if !TB375FC_QEMU
  // Slot A recovery has no ftrace zone and uses a console ring without ECC.
  if (Ramoops) {
    volatile UINT32 *Header = (volatile UINT32 *)TB375FC_A_RAMOOPS_CONSOLE;
    volatile UINT8 *Data = (volatile UINT8 *)(Header + 3);
    CONST UINT32 Capacity = TB375FC_A_RAMOOPS_SIZE - 3 * sizeof (*Header);
    CONST UINT32 Signature = 0x43474244;
    UINT32 Start = Header[1];
    UINT32 Used = Header[2];
    UINT32 Index, Length = (UINT32)AsciiStrLen (Message);

    if ((Header[0] == Signature || (Header[0] == 0 && Start == 0 && Used == 0)) &&
        Start < Capacity && Used <= Capacity && (Used == Capacity || Start == Used)) {
      for (Index = 0; Index < Length; Index++) {
        Data[(Start + Index) % Capacity] = Message[Index];
      }

      __asm__ volatile ("dsb sy" ::: "memory");
      Header[1] = (Start + Length) % Capacity;
      Header[2] = Used + Length < Capacity ? Used + Length : Capacity;
      Header[0] = Signature;
      __asm__ volatile ("dsb sy" ::: "memory");
    }
  }
  ScreenLog (Message);
#endif
  SerialPortWrite ((UINT8 *)Message, AsciiStrLen (Message));
}


STATIC BOOLEAN
CheckBootServices (EFI_BOOT_SERVICES *Services)
{
  EFI_PHYSICAL_ADDRESS Page;
  EFI_MEMORY_DESCRIPTOR *Map;
  EFI_MEMORY_DESCRIPTOR *Entry;
  UINTN Size = 0, Key, DescriptorSize, Position;
  UINT32 Version;
  EFI_STATUS Status;
  BOOLEAN Passed;

  if (Services->AllocatePages (AllocateAnyPages, EfiBootServicesData, 1, &Page) != EFI_SUCCESS) {
    return FALSE;
  }

  Passed = Page >= TB375FC_HEAP_BASE && Page <= TB375FC_HEAP_END - EFI_PAGE_SIZE;
  if (Passed) {
    volatile UINT32 *Word = (volatile UINT32 *)(UINTN)Page;
    *Word = 0x54424458;
    Passed = *Word == 0x54424458;
  }

  if (Services->FreePages (Page, 1) != EFI_SUCCESS || !Passed) {
    return FALSE;
  }

  Status = Services->GetMemoryMap (&Size, NULL, &Key, &DescriptorSize, &Version);
  if (Status != EFI_BUFFER_TOO_SMALL || Size > SIZE_64KB - EFI_PAGE_SIZE) {
    return FALSE;
  }

  Size += EFI_PAGE_SIZE; // Allow the map to grow when its buffer is allocated.
  if (Services->AllocatePool (EfiBootServicesData, Size, (VOID **)&Map) != EFI_SUCCESS) {
    return FALSE;
  }

  Status = Services->GetMemoryMap (&Size, Map, &Key, &DescriptorSize, &Version);
  Passed = Status == EFI_SUCCESS && DescriptorSize >= sizeof (*Entry) &&
           Size % DescriptorSize == 0;
  for (Position = 0; Passed && Position < Size; Position += DescriptorSize) {
    Entry = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Position);
    if (Entry->Type == EfiConventionalMemory) {
      Passed = Entry->PhysicalStart >= TB375FC_HEAP_BASE &&
               Entry->PhysicalStart < TB375FC_HEAP_END &&
               Entry->NumberOfPages <= EFI_SIZE_TO_PAGES (TB375FC_HEAP_END - Entry->PhysicalStart);
    }
  }

  return Services->FreePool (Map) == EFI_SUCCESS && Passed;
}

EFI_STATUS EFIAPI
CheckpointEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_BOOT_SERVICES *Services = SystemTable->BootServices;
  LK_HANDOFF Handoff;
  UINT32 Before, After;
  BOOLEAN Passed;
  BOOLEAN Framebuffer;

#if !TB375FC_QEMU
  // Green: SEC, PEI and the DXE core ran and started this application.
  ScreenFill (0xFF10A040);
  Report ("TB375FC: DXE APPLICATION START\r\n", FALSE);
#endif
  if (ReadLkHandoff (&Handoff)) {
    Before = CalculateCrc32 ((VOID *)Handoff.Fdt, Handoff.Size);
    Passed = CheckBootServices (Services);
    After = CalculateCrc32 ((VOID *)Handoff.Fdt, Handoff.Size);
    Passed = Passed && Before == After;
#if TB375FC_DIRECT
    Framebuffer = Handoff.Framebuffer && ProbeFramebuffer ();
#else
    Framebuffer = Handoff.Framebuffer && DrawCheckpoint (Passed);
#endif
    Report (Passed ? "TB375FC: DXE BOOT SERVICES OK; LK DTB CRC UNCHANGED\r\n" :
                     "TB375FC: DXE BOOT SERVICES OR LK DTB CHECK FAILED\r\n", Handoff.Ramoops);
    Report (Framebuffer ? "TB375FC: LK FRAMEBUFFER WRITE/READ OK\r\n" :
                          "TB375FC: LK FRAMEBUFFER NOT CONFIRMED\r\n", Handoff.Ramoops);
#if TB375FC_ARCH_BOOT
    if (Passed && Framebuffer) {
      Passed = !EFI_ERROR (PrepareArchBoot (&Handoff, Services));
      Report (Passed ? "TB375FC: EFI ARCH HANDOFF READY\r\n" :
                       "TB375FC: EFI ARCH HANDOFF REJECTED\r\n", Handoff.Ramoops);
    }
#endif
#if TB375FC_UFS_SNAPSHOT
    CONST CHAR8 *UfsStatus = NULL;
    if (Passed && Framebuffer) {
      CHAR8 Snapshot[256];
      UfsStatus = UfsLinkStatus (&Handoff, Snapshot, sizeof (Snapshot));
      Report (Snapshot, Handoff.Ramoops);
#if TB375FC_UFS_BLOCK
      UfsStatus = ExposeUfsDisk (&Handoff, Services, Snapshot, sizeof (Snapshot));
      Report (Snapshot, Handoff.Ramoops);
#elif TB375FC_UFS_READ
      UfsStatus = ReadUfsGpt (&Handoff, Snapshot, sizeof (Snapshot));
      Report (Snapshot, Handoff.Ramoops);
#endif
      Report (UfsStatus, Handoff.Ramoops);
      Report ("\r\n", Handoff.Ramoops);
    }
#endif
#if TB375FC_GRUB
    if (Passed && Framebuffer) {
      GRUB_RESULT Result;
      EFI_STATUS Grub;

      Report ("TB375FC: GRUB STAGE ONE BEGIN\r\n", Handoff.Ramoops);
      Grub = RunEmbeddedGrub (ImageHandle, SystemTable, Handoff.Ramoops, &Result);
#if TB375FC_BUTTONS
      StopButtons ();
#endif
      if (Result.MenuPainted) {
        Report ("TB375FC: GRUB MENU PAINTED\r\n", Handoff.Ramoops);
      }
      Report (EFI_ERROR (Grub) ? "TB375FC: GRUB STAGE ONE FAILED\r\n" :
                                "TB375FC: GRUB STAGE ONE RETURNED\r\n", Handoff.Ramoops);
      if (EFI_ERROR (Grub)) {
        CHAR8 GrubStatus[64];
        AsciiSPrint (GrubStatus, sizeof (GrubStatus), "TB375FC: GRUB STATUS %r\r\n", Grub);
        Report (GrubStatus, Handoff.Ramoops);
      }
#if TB375FC_UFS_BLOCK
#if TB375FC_ARCH_BOOT
      Report (Result.KernelLoaded ? "TB375FC: GRUB KERNEL RETURNED\r\n" :
                                    "TB375FC: GRUB KERNEL LOAD FAIL\r\n", Handoff.Ramoops);
#elif TB375FC_KERNEL_LOAD
      Report (Result.KernelLoaded ? "TB375FC: GRUB KERNEL LOAD OK\r\n" :
                                    "TB375FC: GRUB KERNEL LOAD FAIL\r\n", Handoff.Ramoops);
      Report (Result.InitrdRead ? "TB375FC: GRUB INITRD READ OK\r\n" :
                                  "TB375FC: GRUB INITRD READ FAIL\r\n", Handoff.Ramoops);
#else
      Report (Result.ArchRead ? "TB375FC: GRUB ARCH READ OK\r\n" :
                               "TB375FC: GRUB ARCH READ FAIL\r\n", Handoff.Ramoops);
#endif
      if (EFI_ERROR (CloseUfsDisk (Services))) {
        UfsStatus = "UFS STOP FAIL";
        Report ("TB375FC: UFS STOP FAIL\r\n", Handoff.Ramoops);
      }
#endif
    }
#endif
#if TB375FC_UFS_SNAPSHOT && !TB375FC_DIRECT
    if (UfsStatus != NULL) {
      DrawProbeStatus (UfsStatus);
    }
#endif
#if TB375FC_UART_LOOPBACK
    if (Passed && Framebuffer) {
      RETURN_STATUS UartStatus = IsLkUart0 (&Handoff) ? Uart0Loopback () : RETURN_NOT_READY;
      CONST CHAR8 *Status = UartStatus == RETURN_SUCCESS ? "UART LOOP OK" :
                           UartStatus == RETURN_NOT_READY ? "UART LOOP SKIP" : "UART LOOP FAIL";
      DrawProbeStatus (Status);
      Report ("TB375FC: ", Handoff.Ramoops);
      Report (Status, Handoff.Ramoops);
      Report ("\r\n", Handoff.Ramoops);
    }
#endif
    Report ("TB375FC: PSCI RESET REQUEST\r\n", Handoff.Ramoops);
  } else {
    Report ("TB375FC: LK HANDOFF REJECTED\r\n", FALSE);
  }

#if !TB375FC_QEMU && !TB375FC_KERNEL_LOAD && !TB375FC_BUTTONS
  MicroSecondDelay (10000000);
#elif !TB375FC_QEMU && TB375FC_BUTTONS
  {
    // Keep the screen log readable for 30 s before the reset (LK watchdog fed).
    UINTN Second;
    Report ("TB375FC: RESET IN 30 S\r\n", FALSE);
    for (Second = 0; Second < 30; Second++) {
      MmioWrite32 (0x1C00A008, 0x1971);
      MicroSecondDelay (1000000);
    }
  }
#endif
  ResetWarm ();
  ResetCold ();
  Report ("TB375FC: PSCI RESET RETURNED; LK WATCHDOG FALLBACK\r\n", FALSE);
  CpuDeadLoop ();
  return EFI_DEVICE_ERROR;
}
