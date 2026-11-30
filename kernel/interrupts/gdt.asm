
bits 64
default rel

section .text

global gdt_load

gdt_load:
    ; RDI contains the GDT pointer.

    lgdt [rdi]

    ; Reload kernel data segments.

    mov ax, 0x10

    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    ; Reload CS using a far return.

    push qword 0x08

    lea rax, [rel .reload_cs]
    push rax

    retfq

.reload_cs:

    ; Load the Task State Segment.

    mov ax, 0x28
    ltr ax

    ret
