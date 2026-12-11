// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <Uefi.h>

#define TB375FC_FRAMEBUFFER  0xFC16F000
#define TB375FC_WIDTH        2944
#define TB375FC_HEIGHT       1840
#define TB375FC_HEAP_BASE    0x40440000
#if TB375FC_KERNEL_LOAD
#define TB375FC_HEAP_END     0x47C00000
#elif TB375FC_GRUB
#define TB375FC_HEAP_END     0x44000000
#else
#define TB375FC_HEAP_END     0x41400000
#endif
#define TB375FC_A_RAMOOPS_CONSOLE  0x480B0000
#define TB375FC_A_RAMOOPS_SIZE     0x40000
#if TB375FC_UFS_READ
#define TB375FC_UFS_DMA_BASE      0x401E0000
#define TB375FC_UFS_DMA_SIZE      0x10000
#endif

typedef struct {
  CONST VOID *Fdt;
  UINTN Size;
  BOOLEAN Framebuffer;
  BOOLEAN Ramoops;
} LK_HANDOFF;

BOOLEAN ReadLkHandoff (OUT LK_HANDOFF *Handoff);
BOOLEAN ProbeFramebuffer (VOID);
BOOLEAN DrawCheckpoint (IN BOOLEAN Passed);
#if TB375FC_UFS_SNAPSHOT
CONST CHAR8 *UfsLinkStatus (IN CONST LK_HANDOFF *Handoff, OUT CHAR8 *Snapshot, IN UINTN SnapshotSize);
#endif
#if TB375FC_UFS_READ
CONST CHAR8 *ReadUfsGpt (IN CONST LK_HANDOFF *Handoff, OUT CHAR8 *Evidence, IN UINTN EvidenceSize);
#endif
#if TB375FC_UFS_BLOCK
CONST CHAR8 *ExposeUfsDisk (IN CONST LK_HANDOFF *Handoff, IN EFI_BOOT_SERVICES *Boot,
                            OUT CHAR8 *Evidence, IN UINTN EvidenceSize);
EFI_STATUS CloseUfsDisk (IN EFI_BOOT_SERVICES *Boot);
#endif
#if TB375FC_ARCH_BOOT
EFI_STATUS PrepareArchBoot (IN CONST LK_HANDOFF *Handoff, IN EFI_BOOT_SERVICES *Boot);
EFI_STATUS QuiesceUfsDisk (VOID);
#endif
VOID Report (IN CONST CHAR8 *Message, IN BOOLEAN Ramoops);
#if !TB375FC_QEMU
VOID ScreenLog (IN CONST CHAR8 *Text);
VOID ScreenFill (IN UINT32 Color);
#endif
#if TB375FC_BUTTONS
#include <Protocol/SimpleTextIn.h>
EFI_STATUS StartButtons (IN EFI_BOOT_SERVICES *Boot, IN BOOLEAN Ramoops, OUT EFI_SIMPLE_TEXT_INPUT_PROTOCOL **Input);
VOID StopButtons (VOID);
#endif
#if TB375FC_GRUB
typedef struct {
  BOOLEAN MenuPainted;
  BOOLEAN ArchRead;
  BOOLEAN KernelLoaded;
  BOOLEAN InitrdRead;
} GRUB_RESULT;

EFI_STATUS RunEmbeddedGrub (IN EFI_HANDLE Parent, IN EFI_SYSTEM_TABLE *System,
                            IN BOOLEAN Ramoops, OUT GRUB_RESULT *Result);
#endif
#if TB375FC_UART_LOOPBACK
BOOLEAN IsLkUart0 (IN CONST LK_HANDOFF *Handoff);
RETURN_STATUS Uart0Loopback (VOID);
#endif
#if TB375FC_UFS_SNAPSHOT || TB375FC_UART_LOOPBACK
VOID DrawProbeStatus (IN CONST CHAR8 *Status);
#endif
