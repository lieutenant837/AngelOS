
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

echo "[1/39] Assembling kernel entry..."
nasm -f elf64 kernel/entry.asm -o build/entry.o

echo "[2/39] Compiling HaloRoot kernel..."
compile_kernel kernel/main.c build/main.o

echo "[3/39] Compiling physical memory manager..."
compile_kernel kernel/memory/pmm.c build/pmm.o

echo "[4/39] Compiling virtual memory manager..."
compile_kernel kernel/memory/vmm.c build/vmm.o

echo "[5/39] Compiling kernel heap manager..."
compile_kernel kernel/memory/heap.c build/heap.o

echo "[6/39] Compiling IDT..."
compile_kernel kernel/interrupts/idt.c build/idt.o

echo "[7/39] Compiling GDT and TSS..."
compile_kernel kernel/interrupts/gdt.c build/gdt.o

echo "[8/39] Assembling GDT loader..."
nasm -f elf64 kernel/interrupts/gdt.asm -o build/gdt_asm.o

echo "[9/39] Compiling interrupt handlers..."
compile_kernel kernel/interrupts/interrupts.c build/interrupts.o

echo "[10/39] Compiling Programmable Interrupt Controller..."
compile_kernel kernel/interrupts/pic.c build/pic.o

echo "[11/39] Compiling Programmable Interval Timer..."
compile_kernel kernel/drivers/pit.c build/pit.o

echo "[12/39] Compiling keyboard driver..."
compile_kernel kernel/drivers/keyboard.c build/keyboard.o

echo "[13/39] Compiling PS/2 mouse driver..."
compile_kernel kernel/drivers/mouse.c build/mouse.o

echo "[14/39] Compiling Real-Time Clock..."
compile_kernel kernel/drivers/rtc.c build/rtc.o

echo "[15/39] Compiling RAM filesystem..."
compile_kernel kernel/fs/fs.c build/fs.o

echo "[16/39] Compiling ATA disk driver..."
compile_kernel kernel/drivers/ata.c build/ata.o

echo "[17/39] Compiling PCI driver..."
compile_kernel kernel/drivers/pci.c build/pci.o

echo "[18/39] Compiling RTL8139 network driver..."
compile_kernel kernel/drivers/rtl8139.c build/rtl8139.o

echo "[19/39] Compiling network device manager..."
compile_kernel kernel/net/netdev.c build/netdev.o

echo "[20/39] Compiling Ethernet layer..."
compile_kernel kernel/net/ethernet.c build/ethernet.o

echo "[21/39] Compiling ARP protocol..."
compile_kernel kernel/net/arp.c build/arp.o

echo "[22/39] Compiling IPv4 protocol..."
compile_kernel kernel/net/ipv4.c build/ipv4.o

echo "[23/39] Compiling UDP protocol..."
compile_kernel kernel/net/udp.c build/udp.o

echo "[24/39] Compiling DNS resolver..."
compile_kernel kernel/net/dns.c build/dns.o

echo "[25/39] Compiling ICMP protocol..."
compile_kernel kernel/net/icmp.c build/icmp.o

echo "[26/39] Compiling network manager..."
compile_kernel kernel/net/net.c build/net.o

echo "[27/39] Compiling network hardware discovery..."
compile_kernel kernel/net/discovery.c build/discovery.o

echo "[28/39] Compiling network driver manager..."
compile_kernel kernel/net/driver_manager.c build/driver_manager.o

echo "[29/39] Compiling graphics driver..."
compile_kernel kernel/drivers/graphics.c build/graphics.o

echo "[30/39] Compiling AEF/HLE executable format..."
compile_kernel kernel/binfmt/aos_format.c build/aos_format.o

echo "[31/39] Compiling AOS executable loader..."
compile_kernel kernel/binfmt/aos_loader.c build/aos_loader.o

echo "[32/39] Compiling process manager..."
compile_kernel kernel/process/process.c build/process.o

echo "[33/39] Compiling scheduler..."
compile_kernel kernel/process/scheduler.c build/scheduler.o

echo "[34/39] Building AOS executable packer..."
gcc -std=c11 -Wall -Wextra -Werror tools/aos-pack.c kernel/binfmt/aos_format.c -o build/aos-pack

echo "[35/39] Building AOS executable verifier..."
gcc -std=c11 -Wall -Wextra -Werror tools/aos-verify.c kernel/binfmt/aos_format.c -o build/aos-verify

echo "[36/39] Assembling interrupt stubs..."
nasm -f elf64 kernel/interrupts/isr.asm -o build/isr.o

echo "[37/39] Linking kernel..."
ld -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 -T kernel/linker.ld -o build/haloroot.elf build/entry.o build/main.o build/pmm.o build/vmm.o build/heap.o build/process.o build/scheduler.o build/idt.o build/gdt.o build/gdt_asm.o build/interrupts.o build/pic.o build/pit.o build/keyboard.o build/mouse.o build/rtc.o build/fs.o build/ata.o build/pci.o build/rtl8139.o build/netdev.o build/ethernet.o build/arp.o build/ipv4.o build/udp.o build/icmp.o build/net.o build/discovery.o build/driver_manager.o build/graphics.o build/aos_format.o build/aos_loader.o build/isr.o build/dns.o

echo "[38/39] Preparing boot image..."
cp build/haloroot.elf iso_root/boot/haloroot.elf
cp boot/limine.conf iso_root/boot/limine/limine.conf
cp tools/limine-binary/limine-bios.sys iso_root/boot/limine/
cp tools/limine-binary/limine-bios-cd.bin iso_root/boot/limine/
cp tools/limine-binary/limine-uefi-cd.bin iso_root/boot/limine/
cp tools/limine-binary/BOOTX64.EFI iso_root/EFI/BOOT/

echo "[39/39] Creating bootable ISO..."
xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table -eltorito-alt-boot -e boot/limine/limine-uefi-cd.bin -no-emul-boot iso_root -o build/AngelOS.iso

echo "================================"
echo "       BUILD SUCCESSFUL"
echo "================================"
echo "Kernel:   build/haloroot.elf"
echo "ISO:      build/AngelOS.iso"
echo "Packer:   build/aos-pack"
echo "Verifier: build/aos-verify"