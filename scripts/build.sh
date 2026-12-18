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

KERNEL_CFLAGS="-std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -m64 -mno-red-zone -mcmodel=kernel -mno-mmx -mno-sse -mno-sse2"

compile_kernel() {
    gcc $KERNEL_CFLAGS -c "$1" -o "$2"
}

echo "[1/46] Assembling kernel entry..."
nasm -f elf64 kernel/entry.asm -o build/entry.o

echo "[2/46] Compiling HaloRoot kernel..."
compile_kernel kernel/main.c build/main.o

echo "[3/46] Compiling physical memory manager..."
compile_kernel kernel/memory/pmm.c build/pmm.o

echo "[4/46] Compiling virtual memory manager..."
compile_kernel kernel/memory/vmm.c build/vmm.o

echo "[5/46] Compiling kernel heap manager..."
compile_kernel kernel/memory/heap.c build/heap.o

echo "[6/46] Compiling IDT..."
compile_kernel kernel/interrupts/idt.c build/idt.o

echo "[7/46] Compiling GDT and TSS..."
compile_kernel kernel/interrupts/gdt.c build/gdt.o

echo "[8/46] Assembling GDT loader..."
nasm -f elf64 kernel/interrupts/gdt.asm -o build/gdt_asm.o

echo "[9/46] Compiling interrupt handlers..."
compile_kernel kernel/interrupts/interrupts.c build/interrupts.o

echo "[10/46] Compiling Programmable Interrupt Controller..."
compile_kernel kernel/interrupts/pic.c build/pic.o

echo "[11/46] Compiling Programmable Interval Timer..."
compile_kernel kernel/drivers/pit.c build/pit.o

echo "[12/46] Compiling keyboard driver..."
compile_kernel kernel/drivers/keyboard.c build/keyboard.o

echo "[13/46] Compiling PS/2 mouse driver..."
compile_kernel kernel/drivers/mouse.c build/mouse.o

echo "[14/46] Compiling Real-Time Clock..."
compile_kernel kernel/drivers/rtc.c build/rtc.o

echo "[15/46] Compiling RAM filesystem..."
compile_kernel kernel/fs/fs.c build/fs.o

echo "[16/46] Compiling ATA disk driver..."
compile_kernel kernel/drivers/ata.c build/ata.o

echo "[17/46] Compiling PCI driver..."
compile_kernel kernel/drivers/pci.c build/pci.o

echo "[18/46] Compiling RTL8139 network driver..."
compile_kernel kernel/drivers/rtl8139.c build/rtl8139.o

echo "[19/46] Compiling Intel E1000 network driver..."
compile_kernel kernel/drivers/e1000.c build/e1000.o

echo "[20/46] Compiling network device manager..."
compile_kernel kernel/net/netdev.c build/netdev.o

echo "[21/46] Compiling Ethernet layer..."
compile_kernel kernel/net/ethernet.c build/ethernet.o

echo "[22/46] Compiling ARP protocol..."
compile_kernel kernel/net/arp.c build/arp.o

echo "[23/46] Compiling IPv4 protocol..."
compile_kernel kernel/net/ipv4.c build/ipv4.o

echo "[24/46] Compiling UDP protocol..."
compile_kernel kernel/net/udp.c build/udp.o

echo "[25/46] Compiling DNS resolver..."
compile_kernel kernel/net/dns.c build/dns.o

echo "[26/46] Compiling ICMP protocol..."
compile_kernel kernel/net/icmp.c build/icmp.o

echo "[27/46] Compiling TCP protocol..."
compile_kernel kernel/net/tcp.c build/tcp.o

echo "[28/46] Compiling DHCP client..."
compile_kernel kernel/net/dhcp.c build/dhcp.o

echo "[29/46] Compiling network manager..."
compile_kernel kernel/net/net.c build/net.o

echo "[30/46] Compiling network hardware discovery..."
compile_kernel kernel/net/discovery.c build/discovery.o

echo "[31/46] Compiling network driver manager..."
compile_kernel kernel/net/driver_manager.c build/driver_manager.o

echo "[32/46] Compiling graphics driver..."
compile_kernel kernel/drivers/graphics.c build/graphics.o

echo "[33/46] Compiling AEF/HLE executable format..."
compile_kernel kernel/binfmt/aos_format.c build/aos_format.o

echo "[34/46] Compiling AOS executable loader..."
compile_kernel kernel/binfmt/aos_loader.c build/aos_loader.o

echo "[35/46] Compiling process manager..."
compile_kernel kernel/process/process.c build/process.o

echo "[36/46] Compiling scheduler..."
compile_kernel kernel/process/scheduler.c build/scheduler.o

echo "[37/46] Compiling SHA-256..."
compile_kernel kernel/crypto/sha256.c build/sha256.o

echo "[37a/47] Compiling SHA-512..."
compile_kernel kernel/crypto/sha512.c build/sha512.o

echo "[37b/47] Compiling X25519..."
compile_kernel kernel/crypto/x25519.c build/x25519.o

echo "[37c/47] Compiling Ed25519..."
compile_kernel kernel/crypto/ed25519.c build/ed25519.o

echo "[37d/47] Compiling AngelOS certificates..."
compile_kernel kernel/crypto/cert.c build/cert.o

echo "[38/46] Compiling HMAC-SHA256..."
compile_kernel kernel/crypto/hmac.c build/hmac.o
echo "[39/46] Compiling HKDF-SHA256..."
compile_kernel kernel/crypto/hkdf.c build/hkdf.o

 echo "[40/47] Compiling ChaCha20..."
compile_kernel kernel/crypto/chacha20.c build/chacha20.o

echo "[40/47] Compiling Poly1305..."
compile_kernel kernel/crypto/poly1305.c build/poly1305.o
echo "[41/47] Compiling ChaCha20-Poly1305 AEAD..."
compile_kernel kernel/crypto/aead.c build/aead.o

echo "[40/46] Compiling HMAC-DRBG secure random generator..."
compile_kernel kernel/crypto/rng.c build/rng.o

echo "[41/46] Building AOS executable packer..."
gcc -std=c11 -Wall -Wextra -Werror tools/aos-pack.c kernel/binfmt/aos_format.c -o build/aos-pack

echo "[42/46] Building AOS executable verifier..."
gcc -std=c11 -Wall -Wextra -Werror tools/aos-verify.c kernel/binfmt/aos_format.c -o build/aos-verify

echo "[43/46] Assembling interrupt stubs..."
nasm -f elf64 kernel/interrupts/isr.asm -o build/isr.o

echo "[44/46] Linking kernel..."
ld -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 -T kernel/linker.ld -o build/haloroot.elf \
    build/entry.o \
    build/main.o \
    build/pmm.o \
    build/vmm.o \
    build/heap.o \
    build/sha256.o \
    build/sha512.o \
    build/x25519.o \
    build/ed25519.o \
    build/cert.o \
    build/hmac.o \
    build/hkdf.o \
    build/chacha20.o \
    build/poly1305.o \
    build/aead.o \
    build/rng.o \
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
    build/e1000.o \
    build/netdev.o \
    build/ethernet.o \
    build/arp.o \
    build/ipv4.o \
    build/udp.o \
    build/icmp.o \
    build/tcp.o \
    build/dns.o \
    build/dhcp.o \
    build/net.o \
    build/discovery.o \
    build/driver_manager.o \
    build/graphics.o \
    build/aos_format.o \
    build/aos_loader.o \
    build/isr.o

echo "[45/46] Preparing boot image..."
cp build/haloroot.elf iso_root/boot/haloroot.elf
cp boot/limine.conf iso_root/boot/limine/limine.conf
cp tools/limine-binary/limine-bios.sys iso_root/boot/limine/
cp tools/limine-binary/limine-bios-cd.bin iso_root/boot/limine/
cp tools/limine-binary/limine-uefi-cd.bin iso_root/boot/limine/
cp tools/limine-binary/BOOTX64.EFI iso_root/EFI/BOOT/

echo "[46/46] Creating bootable ISO..."
xorriso -as mkisofs -R -r -J \
    -b boot/limine/limine-bios-cd.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    -eltorito-alt-boot \
    -e boot/limine/limine-uefi-cd.bin \
    -no-emul-boot iso_root \
    -o build/AngelOS.iso

echo "================================"
echo "       BUILD SUCCESSFUL"
echo "================================"
echo "Kernel:   build/haloroot.elf"
echo "ISO:      build/AngelOS.iso"
echo "Packer:   build/aos-pack"
echo "Verifier: build/aos-verify"
