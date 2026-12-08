; DevKitApi_NativeStubs.asm - relais d'entree de l'« espion du moteur » (2026-11-22). Assemble par ml64.
;
; Une fonction C++ espionnee est detournee (Detours) vers UN des 1024 relais ci-dessous. Chaque relais fait 10 octets :
;     push <numero>          (68 id)
;     jmp  nspy_common       (E9 rel32)
; nspy_common sauve TOUS les registres volatils (rax rcx rdx r8 r9 r10 r11 + xmm0..xmm5), appelle NSpyEnter(numero, registres,
; adresse de l'adresse de retour), remet tout a l'identique puis saute au « tremplin » de la fonction (g_nspy_tramp[numero]) :
; la fonction d'origine s'execute comme si de rien n'etait, avec ses arguments (registres ET pile) intacts.
;
; Pile a l'entree d'un relais : rsp = 8 (mod 16), [rsp] = adresse de retour de l'appelant. Apres le push : rsp = 0 (mod 16).
; nspy_common reserve 0C0h : 20h (zone d'ombre de l'appel) + 40h (7 registres entiers + 8 o de bourrage) + 60h (6 xmm, alignes).
;     [rsp+0C0h] = numero pousse par le relais       [rsp+0C8h] = adresse de retour de l'appelant
; Infos de deroulement (.allocstack 0C8h = nos 0C0h + les 8 o du push) : RtlCaptureStackBackTrace appele depuis NSpyEnter
; remonte donc proprement jusqu'a l'appelant de la fonction espionnee.
; Sortie : on ecrit l'adresse du tremplin a la place du numero puis `ret` -> saut sans abimer un seul registre.
; nspy_win_begin..nspy_win_end = fenetre ou l'adresse du tremplin est deja lue : au RETRAIT des hooks, aucun fil ne doit s'y
; trouver (le tremplin est efface par Detours) ; NativeSpyCore laisse sortir les fils qui y sont avant de retirer.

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
        mov     rcx, [rsp+0C0h]                 ; numero du relais
        lea     rdx, [rsp+20h]                  ; registres sauves
        lea     r8,  [rsp+0C8h]                 ; ou se trouve l'adresse de retour de l'appelant
        call    NSpyEnter
        mov     rax, [rsp+0C0h]
        lea     r11, g_nspy_tramp
        mov     rax, [r11+rax*8]                ; tremplin (= la fonction d'origine si le hook vient d'etre retire)
nspy_win_begin LABEL NEAR
        mov     [rsp+0C0h], rax                 ; a la place du numero : l'adresse ou continuer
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
        ret                                     ; « saute » au tremplin ; rsp pointe alors l'adresse de retour de l'appelant
nspy_win_end LABEL NEAR
nspy_common ENDP

; 1024 relais de 10 octets, encodes a la main pour une taille FIXE (relais n = nspy_stubs + 10*n).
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
