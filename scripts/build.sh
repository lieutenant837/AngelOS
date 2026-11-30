#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

echo "================================"
echo "       Building AngelOS"
echo "       HaloRoot 1.3"
echo "================================"

mkdir -p build
mkdir -p iso_root/boot/limine
mkdir -p iso_root/EFI/BOOT
mkdir -p kernel/process

echo "[1/33] Assembling kernel entry..."

nasm -f elf64 kernel/entry.asm \
    -o build/entry.o

echo "[2/33] Compiling HaloRoot kernel..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/main.c \
    -o build/main.o

echo "[3/33] Compiling physical memory manager..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/memory/pmm.c \
    -o build/pmm.o

echo "[4/33] Compiling virtual memory manager..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/memory/vmm.c \
    -o build/vmm.o

echo "[5/33] Compiling kernel heap manager..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/memory/heap.c \
    -o build/heap.o

echo "[6/33] Compiling IDT..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/interrupts/idt.c \
    -o build/idt.o

echo "[7/33] Compiling GDT and TSS..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/interrupts/gdt.c \
    -o build/gdt.o

echo "[8/33] Assembling GDT loader..."

nasm -f elf64 kernel/interrupts/gdt.asm \
    -o build/gdt_asm.o

echo "[9/33] Compiling interrupt handlers..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/interrupts/interrupts.c \
    -o build/interrupts.o

echo "[10/33] Compiling Programmable Interrupt Controller..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/interrupts/pic.c \
    -o build/pic.o

echo "[11/33] Compiling Programmable Interval Timer..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/pit.c \
    -o build/pit.o

echo "[12/33] Compiling keyboard driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/keyboard.c \
    -o build/keyboard.o

echo "[13/33] Compiling PS/2 mouse driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/mouse.c \
    -o build/mouse.o

echo "[14/33] Compiling Real-Time Clock..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/rtc.c \
    -o build/rtc.o

echo "[15/33] Compiling RAM filesystem..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/fs/fs.c \
    -o build/fs.o

echo "[16/33] Compiling ATA disk driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/ata.c \
    -o build/ata.o

echo "[17/33] Compiling PCI driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/pci.c \
    -o build/pci.o

echo "[18/33] Compiling RTL8139 network driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/rtl8139.c \
    -o build/rtl8139.o

echo "[19/33] Compiling Ethernet layer..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/net/ethernet.c \
    -o build/ethernet.o

echo "[20/33] Compiling ARP protocol..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/net/arp.c \
    -o build/arp.o

echo "[21/33] Compiling network manager..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/net/net.c \
    -o build/net.o


echo "[22/33] Compiling graphics driver..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/drivers/graphics.c \
    -o build/graphics.o

echo "[23/33] Compiling AEF/HLE executable format..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/binfmt/aos_format.c \
    -o build/aos_format.o

echo "[24/33] Compiling AOS executable loader..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/binfmt/aos_loader.c \
    -o build/aos_loader.o

echo "[25/33] Compiling process manager..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/process/process.c \
    -o build/process.o

echo "[26/33] Compiling scheduler..."

gcc \
    -std=c11 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -ffreestanding \
    -fno-builtin \
    -fno-stack-protector \
    -fno-pic \
    -fno-pie \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -m64 \
    -mno-red-zone \
    -mcmodel=kernel \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -c kernel/process/scheduler.c \
    -o build/scheduler.o

echo "[27/33] Building AOS executable packer..."

gcc \
    -std=c11 \
    -Wall \
    -Wextra \
    -Werror \
    tools/aos-pack.c \
    kernel/binfmt/aos_format.c \
    -o build/aos-pack

echo "[28/33] Building AOS executable verifier..."

gcc \
    -std=c11 \
    -Wall \
    -Wextra \
    -Werror \
    tools/aos-verify.c \
    kernel/binfmt/aos_format.c \
    -o build/aos-verify

echo "[29/33] Assembling interrupt stubs..."

nasm -f elf64 kernel/interrupts/isr.asm \
    -o build/isr.o

echo "[30/33] Linking kernel..."

ld \
    -m elf_x86_64 \
    -nostdlib \
    -static \
    -z max-page-size=0x1000 \
    -T kernel/linker.ld \
    -o build/haloroot.elf \
    build/entry.o \
    build/main.o \
    build/pmm.o \
    build/vmm.o \
    build/heap.o \
    build/process.o \
    build/scheduler.o \
    build/idt.o \
    build/gdt.o \
    build/gdt_asm.o \
    build/interrupts.o \
    build/pic.o \
    build/pit.o \
    build/keyboard.o \
    build/mouse.o \
    build/rtc.o \
    build/fs.o \
    build/ata.o \
    build/pci.o \
    build/rtl8139.o \
    build/ethernet.o \
    build/arp.o \
    build/net.o \
    build/graphics.o \
    build/aos_format.o \
    build/aos_loader.o \
    build/isr.o

echo "[31/33] Preparing boot image..."

cp build/haloroot.elf iso_root/boot/haloroot.elf

cp boot/limine.conf iso_root/boot/limine/limine.conf

cp tools/limine-binary/limine-bios.sys \
    iso_root/boot/limine/

cp tools/limine-binary/limine-bios-cd.bin \
    iso_root/boot/limine/

cp tools/limine-binary/limine-uefi-cd.bin \
    iso_root/boot/limine/

cp tools/limine-binary/BOOTX64.EFI \
    iso_root/EFI/BOOT/

echo "[32/33] Creating bootable ISO..."

xorriso -as mkisofs -R -r -J \
    -b boot/limine/limine-bios-cd.bin \
    -no-emul-boot \
    -boot-load-size 4 \
    -boot-info-table \
    -eltorito-alt-boot \
    -e boot/limine/limine-uefi-cd.bin \
    -no-emul-boot \
    iso_root -o build/AngelOS.iso

echo "[33/33] BIOS installation skipped (temporary)."

# tools/limine-binary/limine bios-install build/AngelOS.iso

echo "================================"
echo "       BUILD SUCCESSFUL"
echo "================================"
echo "Kernel:   build/haloroot.elf"
echo "ISO:      build/AngelOS.iso"
echo "Packer:   build/aos-pack"
echo "Verifier: build/aos-verify"