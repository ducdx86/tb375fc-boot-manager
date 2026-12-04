#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Boot the same RAM layout under QEMU with a synthetic LK-provided FDT.
set -euo pipefail
fixture=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/qemu-lk.dts
dtb=${2:+$(realpath "$2")}
expected=${3:-pass}
cd -- "${1:?output directory of pack-qemu.sh qemu}"
test -s Image
if [[ -n $dtb ]]; then
    cp -- "$dtb" lk.dtb
else
    dtc -q -I dts -O dtb -S 131072 -o lk.dtb "$fixture"
fi
cat > image.S <<'ASM'
.section .image,"ax"
.incbin "Image"
.section .dtb,"a"
.incbin "lk.dtb"
.section .text,"ax"
.global _start
_start:
    mov x0, #0x47c80000
    mov x1, #0x40000000
    br x1
ASM
cat > qemu.ld <<'LINK'
ENTRY(_start)
SECTIONS {
  .image 0x40000000 : { *(.image) }
  .text  0x44400000 : { *(.text) }
  .dtb   0x47c80000 : { *(.dtb) }
}
LINK
clang --target=aarch64-none-elf -c image.S -o image.o
ld.lld -T qemu.ld --build-id=none image.o -o image.elf
timeout "${QEMU_TIMEOUT:-12}" qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a57 -m 3G \
    -display none -serial stdio -monitor none -no-reboot -kernel image.elf > qemu.log 2>&1
case "$expected" in
    pass|grub)
        grep -F 'TB375FC: DXE BOOT SERVICES OK; LK DTB CRC UNCHANGED' qemu.log
        grep -F 'TB375FC: LK FRAMEBUFFER WRITE/READ OK' qemu.log
        grep -F 'TB375FC: PSCI RESET REQUEST' qemu.log ;;
    reject)
        grep -F 'TB375FC: LK HANDOFF REJECTED' qemu.log
        ! grep -F 'TB375FC: LK FRAMEBUFFER WRITE/READ OK' qemu.log ;;
    *) exit 2 ;;
esac
if [[ $expected == grub ]]; then
    grep -F 'TB375FC: GRUB STAGE ONE BEGIN' qemu.log
    grep -F 'TB375FC: GRUB MENU PAINTED' qemu.log
    grep -F 'TB375FC: GRUB STAGE ONE RETURNED' qemu.log
    ! grep -F 'TB375FC: GRUB STAGE ONE FAILED' qemu.log
fi
! grep -F 'TB375FC: PSCI RESET RETURNED' qemu.log
