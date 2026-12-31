; BIOS INT 13h from protected mode. Code is copied to 0x8000.
; in/out at 0x7000: ax, dx, si, carry
%define A(l) (0x8000 + (l - bios_thunk))
%macro PIC 2
%assign p 0x20
%rep 2
  mov al,0x11
  out p,al
  %if p = 0x20
    mov al,%1
    out 0x21,al
    mov al,4
    out 0x21,al
    mov al,1
    out 0x21,al
  %else
    mov al,%2
    out 0xA1,al
    mov al,2
    out 0xA1,al
    mov al,1
    out 0xA1,al
  %endif
  %assign p 0xA0
%endrep
%endmacro
section .text
global bios_thunk, bios_thunk_end
bits 32
bios_thunk:
  pushad
  pushfd
  cli
  mov [A(sp32)],esp
  sgdt [A(gdtr)]
  sidt [A(idtr)]
  in al,0x21
  mov [A(m1)],al
  in al,0xA1
  mov [A(m2)],al
  lgdt [A(tdesc)]
  jmp 0x08:A(pm16)
bits 16
pm16:
  mov ax,0x10
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov fs,ax
  mov gs,ax
  o32 lidt [A(ivt)]
  mov eax,cr0
  and al,0xFE
  mov cr0,eax
  jmp 0:A(real)
real:
  xor ax,ax
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0x7000
  PIC 0x08,0x70
  mov al,0xBA        ; keyboard and mouse stay masked
  out 0x21,al
  mov al,0x9F
  out 0xA1,al
  mov ax,[0x7000]
  mov dx,[0x7002]
  mov si,[0x7004]
  sti
  int 0x13
  cli
  setc al
  xor bx,bx
  mov ds,bx
  mov [0x7006],al
  PIC 0x20,0x28
  mov al,[A(m1)]
  out 0x21,al
  mov al,[A(m2)]
  out 0xA1,al
  o32 lgdt [A(tdesc)]
  mov eax,cr0
  or al,1
  mov cr0,eax
  jmp dword 0x18:A(pm32)
bits 32
pm32:
  mov ax,0x20
  mov ds,ax
  lgdt [A(gdtr)]
  lidt [A(idtr)]
  jmp 0x08:A(done)
done:
  mov ax,0x10
  mov ds,ax
  mov es,ax
  mov fs,ax
  mov gs,ax
  mov ss,ax
  mov esp,[A(sp32)]
  popfd
  popad
  ret
align 8
tgdt: dq 0, 0x00009A000000FFFF, 0x000092000000FFFF, 0x00CF9A000000FFFF, 0x00CF92000000FFFF
tdesc: dw 39
  dd A(tgdt)
ivt: dw 0x3FF
  dd 0
gdtr: dw 0,0,0
idtr: dw 0,0,0
sp32: dd 0
m1: db 0
m2: db 0
bios_thunk_end:
