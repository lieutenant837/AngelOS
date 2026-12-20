# AngelOS
=========

AngelOS (AOS) is a custom x86-64 operating system written primarily in C, with Assembly used for low-level CPU operations and hardware initialization.

The project includes its own kernel, physical and virtual memory managers, interrupt handling, hardware drivers, filesystem, networking stack, and command-line environment. It uses Limine as its bootloader and is primarily developed and tested using QEMU.

AngelOS is built from scratch, with the goal of developing an independent operating system and its own native software ecosystem. Development is ongoing, and some subsystems are still experimental or incomplete.

## Quick Start
--------------

- **Get the source:** Clone the AngelOS repository.
- **Build AngelOS:** Run `./scripts/build.sh`.
- **Run AngelOS:** Boot `build/AngelOS.iso` using QEMU.
- **Explore the source:** Browse the `kernel/` directory.
- **Report a bug:** Open an issue with reproduction steps and relevant output.
- **Contribute:** Submit improvements, fixes, and new subsystem implementations.

### Building

AngelOS is developed in a Linux environment. The build process is handled by the project's build script.

```bash
git clone <REPOSITORY_URL>
cd AngelOS
chmod +x scripts/build.sh
./scripts/build.sh
```

The build script compiles the kernel and generates a bootable ISO in `build/`.

### Running

A basic QEMU configuration:

```bash
qemu-system-x86_64 \
    -machine pc \
    -m 512M \
    -cdrom build/AngelOS.iso \
    -boot d \
    -serial stdio
```

For networking and disk testing:

```bash
qemu-system-x86_64 \
    -machine pc \
    -m 512M \
    -cdrom build/AngelOS.iso \
    -boot d \
    -serial stdio \
    -netdev user,id=angelnet \
    -device rtl8139,netdev=angelnet \
    -drive file=build/angelos-disk.img,format=raw,if=ide,index=0,media=disk
```

## Current Development
----------------------

AngelOS is actively developed. The following components are implemented or being worked on.

### Kernel

- x86-64 kernel initialization
- Limine bootloader integration
- Physical memory management (PMM)
- Virtual memory management (VMM)
- Kernel heap allocation
- Interrupt handling
- Programmable interrupt controller
- Programmable interval timer
- Real-time clock support

### Hardware

- PCI device enumeration
- PS/2 keyboard input
- ATA disk access
- RTL8139 Ethernet support
- Intel E1000 Support

### Storage

- Initial persistent filesystem
- File and directory operations
- ATA-backed disk access

### Networking

- Ethernet frame transmission and reception
- Address Resolution Protocol (ARP)
- IPv4 packet handling
- Internet Control Message Protocol (ICMP)
- Echo Requests and Replies
- UDP implementation in development

### User Environment

- Interactive command-line shell
- Command parsing and argument handling
- Directory-aware shell prompt
- Filesystem integration
- Hardware and network diagnostic commands

Not all components are production-ready. Hardware support and protocol implementations are currently limited to the devices and configurations that have been tested.

## Essential Information
------------------------

Before working on AngelOS, it is useful to understand the following:

- **Architecture:** x86-64
- **Primary language:** C
- **Low-level language:** x86-64 Assembly
- **Bootloader:** Limine *i plan to implement a custom bootloader later in development :)*
- **Development environment:** Linux
- **Virtual machine:** QEMU
- **Build system:** Shell script
- **License:** GNU General Public License

The project uses a modular kernel design. Hardware drivers, memory management, networking, storage, and other subsystems are developed as separate components.

## Who Are You?
===============

Find the development area most relevant to your work:

- **Kernel Developer:** Work on kernel internals and core functionality.
- **Driver Developer:** Implement support for hardware devices.
- **Systems Programmer:** Work on memory management, interrupts, and low-level interfaces.
- **Networking Developer:** Improve the network stack and protocol implementations.
- **Filesystem Developer:** Work on storage, files, directories, and metadata.
- **Graphics Developer:** Work on display drivers and the graphical environment.
- **Application Developer:** Develop software for the AngelOS environment.
- **Researcher:** Explore operating system architecture and implementation.
- **Contributor:** Help with testing, debugging, documentation, and maintenance.
- **AI Coding Assistant:** Follow the project's contribution and licensing requirements when assisting with development.

## For Developers
=================

### Kernel Developer
--------------------

The kernel is responsible for system initialization, memory management, interrupts, and communication with hardware.

Areas of interest:

- Kernel entry and initialization
- CPU and interrupt management
- Physical memory manager
- Virtual memory manager
- Kernel heap
- System calls
- Process and thread management
- Scheduling and synchronization

### Driver Developer
-------------------

AngelOS communicates with hardware through dedicated drivers.

Current driver development includes:

- PCI device discovery
- PS/2 keyboard
- ATA storage
- RTL8139 Ethernet

Future work includes:

- AHCI and NVMe storage
- USB controllers and devices
- Additional network adapters
- Graphics adapters
- Audio controllers
- Camera devices

Drivers should validate device input, handle hardware errors, and avoid blocking the kernel unnecessarily.

### Networking Developer
------------------------

The networking subsystem is being developed as a collection of separate protocol implementations.

Current areas include:

- Ethernet
- ARP
- IPv4
- ICMP
- UDP

Planned work:

- DHCP
- DNS
- TCP
- Socket interfaces
- Network configuration
- Network diagnostics

The current development environment uses QEMU user-mode networking with a virtual RTL8139 adapter.

### Filesystem Developer
-----------------------

The filesystem provides persistent storage through the ATA driver.

Development areas include:

- File allocation
- Directory management
- Metadata
- Disk access
- Filesystem consistency
- Error handling
- Permissions
- Recovery mechanisms

The filesystem is still under development, so changes to its internal format and interfaces may occur.

### Graphics Developer
---------------------

A graphical environment is planned for AngelOS.

Areas of development include:

- Framebuffer support
- Display initialization
- Graphics rendering
- Font handling
- Window management
- Input integration
- Desktop environment

The long-term goal is to support a native graphical interface and applications without depending on an external desktop environment.

### Application Developer
------------------------

AngelOS is planned to support its own native executable formats.

**AEF — AOS Executable File**

Extension: `.aef`

Intended for native applications and user-facing programs.

**HLE — Halo Executable**

Extension: `.hle`

Intended for system executables and privileged operating system components.

Both formats require their own specifications, loaders, and execution infrastructure.

## Development Guidelines
========================

A few things to keep in mind when contributing:

- Keep subsystem implementations modular.
- Prefer existing kernel interfaces where possible.
- Keep hardware-specific code inside the appropriate drivers.
- Validate external and hardware-provided data.
- Handle errors rather than silently ignoring them.
- Avoid unnecessary dependencies.
- Keep the build script updated when adding source files.
- Test changes in QEMU whenever possible.
- Document new interfaces and non-obvious implementation details.

AngelOS is still evolving, so interfaces and internal structures may change.

## Roadmap
=========

The following are planned development areas, not promises of completed functionality.

- [ ] Complete UDP implementation
- [ ] DHCP and automatic network configuration
- [ ] DNS resolution
- [ ] TCP and socket interfaces
- [ ] Improved filesystem reliability
- [ ] AHCI and NVMe support
- [ ] USB support
- [ ] Process and thread management
- [ ] User-mode execution
- [ ] User profiles and permissions
- [ ] AEF executable format and loader
- [ ] HLE executable format and loader
- [ ] Graphics drivers
- [ ] Window manager and desktop environment
- [ ] Audio support
- [ ] Camera support
- [ ] Built-in applications

## Reporting Issues
===================

When reporting a bug, include as much relevant information as possible:

- AngelOS commit or build version
- QEMU configuration or physical hardware details
- Steps needed to reproduce the issue
- Expected behavior
- Actual behavior
- Serial output or error messages

For hardware-related issues, include PCI device information when available.

Bug reports should focus on reproducible problems rather than general feature requests.

## Contributing
===============

Contributions are welcome.

You can contribute by:

- Fixing bugs
- Improving existing subsystems
- Writing hardware drivers
- Implementing new protocols
- Improving the filesystem
- Developing native applications
- Writing documentation
- Testing on different QEMU configurations and physical hardware

Keep pull requests focused and include a description of what changed and why.

For larger architectural changes, discussing the approach before implementation is recommended.

## Communication and Support
============================

- **Source Code:** AngelOS Git repository
- **Issues:** GitHub Issues
- **Contributions:** GitHub Pull Requests
- **Documentation:** Project documentation and source comments
- **Development:** Project discussions and issue tracking

## License
==========

AngelOS is free and open-source software distributed under the **GNU General Public License (GPL)**.

You are free to study, modify, and redistribute the source code under the terms of the applicable GPL version.

See the `LICENSE` file for the complete license text.
For more inquiries or a possible collaborative offer, [contact me](mailto:837@memeware.net)
