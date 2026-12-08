; DevKitApi_NativeStubs.asm - entry relays of the "engine spy" (2026-11-22). Assembled by ml64.
;
; A spied C++ function is redirected (Detours) to ONE of the 1024 relays below. Each relay is 10 bytes:
;     push <number>          (68 id)
;     jmp  nspy_common       (E9 rel32)
; nspy_common saves ALL volatile registers (rax rcx rdx r8 r9 r10 r11 + xmm0..xmm5), calls NSpyEnter(number, registers,
; address of the return address), restores everything exactly then jumps to the "trampoline" of the function (g_nspy_tramp[number]):
; the original function runs as if nothing had happened, with its arguments (registers AND stack) intact.
;
; Stack on entry of a relay: rsp = 8 (mod 16), [rsp] = return address of the caller. After the push: rsp = 0 (mod 16).
; nspy_common reserves 0C0h: 20h (shadow space of the call) + 40h (7 integer registers + 8 bytes of padding) + 60h (6 xmm, aligned).
;     [rsp+0C0h] = number pushed by the relay       [rsp+0C8h] = return address of the caller
; Unwind info (.allocstack 0C8h = our 0C0h + the 8 bytes of the push): RtlCaptureStackBackTrace called from NSpyEnter
; therefore walks back cleanly to the caller of the spied function.
; Exit: we write the trampoline address in place of the number then `ret` -> jump without damaging a single register.
; nspy_win_begin..nspy_win_end = window where the trampoline address is already read: on hook REMOVAL, no thread may
; be in it (the trampoline is erased by Detours); NativeSpyCore lets the threads inside it leave before removing.

EXTERN  NSpyEnter:PROC
EXTERN  g_nspy_tramp:QWORD

PUBLIC  nspy_common
PUBLIC  nspy_stubs
PUBLIC  nspy_win_begin
PUBLIC  nspy_win_end

_TEXT   SEGMENT

nspy_common PROC FRAME
        sub     rsp, 0C0h
        .allocstack 0C8h
        .endprolog
        mov     [rsp+20h], rax
        mov     [rsp+28h], rcx
        mov     [rsp+30h], rdx
        mov     [rsp+38h], r8
        mov     [rsp+40h], r9
        mov     [rsp+48h], r10
        mov     [rsp+50h], r11
        movaps  xmmword ptr [rsp+60h], xmm0
        movaps  xmmword ptr [rsp+70h], xmm1
        movaps  xmmword ptr [rsp+80h], xmm2
        movaps  xmmword ptr [rsp+90h], xmm3
        movaps  xmmword ptr [rsp+0A0h], xmm4
        movaps  xmmword ptr [rsp+0B0h], xmm5
        mov     rcx, [rsp+0C0h]                 ; relay number
        lea     rdx, [rsp+20h]                  ; saved registers
        lea     r8,  [rsp+0C8h]                 ; where the return address of the caller is
        call    NSpyEnter
        mov     rax, [rsp+0C0h]
        lea     r11, g_nspy_tramp
        mov     rax, [r11+rax*8]                ; trampoline (= the original function if the hook was just removed)
nspy_win_begin LABEL NEAR
        mov     [rsp+0C0h], rax                 ; in place of the number: the address to continue at
        movaps  xmm0, xmmword ptr [rsp+60h]
        movaps  xmm1, xmmword ptr [rsp+70h]
        movaps  xmm2, xmmword ptr [rsp+80h]
        movaps  xmm3, xmmword ptr [rsp+90h]
        movaps  xmm4, xmmword ptr [rsp+0A0h]
        movaps  xmm5, xmmword ptr [rsp+0B0h]
        mov     rax, [rsp+20h]
        mov     rcx, [rsp+28h]
        mov     rdx, [rsp+30h]
        mov     r8,  [rsp+38h]
        mov     r9,  [rsp+40h]
        mov     r10, [rsp+48h]
        mov     r11, [rsp+50h]
        add     rsp, 0C0h
        ret                                     ; "jumps" to the trampoline; rsp then points to the return address of the caller
nspy_win_end LABEL NEAR
nspy_common ENDP

; 1024 relays of 10 bytes, hand-encoded for a FIXED size (relay n = nspy_stubs + 10*n).
nspy_stubs PROC
        stubidx = 0
        REPEAT 1024
        DB      68h
        DD      stubidx
        DB      0E9h
        DD      nspy_common - ($ + 4)
        stubidx = stubidx + 1
        ENDM
nspy_stubs ENDP

_TEXT   ENDS
        END
