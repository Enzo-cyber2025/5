; =============================================================================
;  EnzoOS — apps/piano.asm: PIANO.ENZ — teclado musical (API tone HDA)
;
;  Teclas brancas: A S D F G H J K  (C4 D4 E4 F4 G4 A4 B4 C5)
;  Teclas pretas:  W E T Y U       (C#4 D#4 F#4 G#4 A#4)
;  Mouse também toca. Toca via api_tone (áudio HDA) e acende a tecla.
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_INVAL   12
%define API_TONE    36
%define API_BEEP    18

%define NW      8                    ; teclas brancas
%define WW      46                   ; largura branca
%define WH      120                  ; altura branca
%define BW      28                   ; largura preta
%define BH      72                   ; altura preta
%define PX0     14
%define PY0     70

%define COL_BG      0x0B1220
%define COL_WHITE   0xE8ECF2
%define COL_BLACK   0x171B26
%define COL_LIT     0x2D9CDB
%define COL_TXT     0xF2F5FA
%define COL_DIM     0x66809E

; nota (índice 0..12): 0=C4 .. 12=C5
app_entry:
        push rbx
        push rbp
        push r12
        push r13
        push r14
        push r15
        mov r12, rdi
        mov r13, rsi
        mov eax, [rsi]
        cmp eax, 1
        je ev_init
        cmp eax, 2
        je ev_paint
        cmp eax, 3
        je ev_mouse
        cmp eax, 4
        je ev_key
        cmp eax, 5
        je ev_tick
        jmp epilogue
epilogue:
        pop r15
        pop r14
        pop r13
        pop r12
        pop rbp
        pop rbx
        ret

ev_init:
        mov eax, [r13+16]
        mov [tw_], eax
        mov eax, [r13+24]
        mov [th_], eax
        lea rdx, [s_title]
        mov rax, [r12 + 8*API_TITLE]
        call rax
        jmp epilogue

ev_paint:
        call render
        jmp epilogue

ev_mouse:
        mov eax, [r13+16]              ; x
        mov ecx, [r13+24]              ; y
        ; teclas pretas primeiro (por cima)
        cmp ecx, PY0
        jl .out
        cmp ecx, PY0+BH
        jg .white
        sub eax, PX0
        cmp eax, 0
        jl .out
        ; posição da preta i: entre brancas i e i+1 (pretas 0..4 nos
        ; espaços 0,1,3,4,5): x = (i' +1)*WW - BW/2 com i' em {0,1,3,4,5}
        lea r14, [black_pos]           ; 5 offsets
        xor r15d, r15d
.pb:
        cmp r15d, 5
        jae .white
        mov edx, [r14 + r15*4]
        imul edx, edx, WW
        add edx, PX0
        add edx, WW
        sub edx, BW/2
        cmp eax, edx
        jl .pbnext
        mov r8d, edx
        add r8d, BW
        cmp eax, r8d
        jl .pfound
.pbnext:
        inc r15d
        jmp .pb
.pfound:
        ; r15d = preta 0..4 -> nota = black_note[r15]
        lea r14, [black_note]
        movzx edi, byte [r14 + r15]
        call play_note
        jmp .out
.white:
        cmp ecx, PY0
        jl .out
        cmp ecx, PY0+WH
        jg .out
        sub eax, PX0
        cmp eax, 0
        jl .out
        xor edx, edx
        mov ecx, WW
        div ecx                         ; eax = índice da branca
        cmp eax, NW
        jae .out
        ; nota branca i -> notas 0,2,4,5,7,9,11,12
        lea r14, [white_note]
        movzx edi, byte [r14 + rax]
        call play_note
.out:
        jmp epilogue

ev_key:
        movzx eax, word [r13+16]
        ; varre mapa de teclas
        lea r14, [keymap]
        xor r15d, r15d
.k:
        cmp r15d, 13
        jae .done
        cmp byte [r14 + r15], 0
        je .kn
        cmp byte [r14 + r15], al
        je .hit
.kn:
        inc r15d
        jmp .k
.hit:
        mov edi, r15d                   ; índice = nota
        call play_note
.done:
        jmp epilogue

ev_tick:
        ; apaga o destaque depois de 6 ticks
        cmp dword [lit], 0
        je .no
        inc dword [littick]
        cmp dword [littick], 6
        jb .no
        mov dword [lit], 0
        call render
.no:
        jmp epilogue

; ---- toca a nota edi (0..12) ------------------------------------------------
play_note:
        push rdi
        push rsi
        lea r14, [freqs]
        mov edi, [r14 + rdi*4]          ; edi = freq
        mov esi, 250                    ; esi = ms
        mov rax, [r12 + 8*API_TONE]
        call rax
        pop rsi
        pop rdi
        mov [lit], edi
        mov dword [littick], 0
        call render
        ret

; ---- render -----------------------------------------------------------------
render:
        push rbx
        ; fundo
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, [th_]
        mov r8d, COL_BG
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; título e dica
        mov edi, 14
        mov esi, 10
        lea rdx, [s_hdr]
        mov ecx, 18
        mov r8d, COL_TXT
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, 14
        mov esi, 28
        lea rdx, [s_hint]
        mov ecx, 46
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ; teclas brancas
        xor ebx, ebx
.wl:
        cmp ebx, NW
        jae .wd
        mov edi, ebx
        imul edi, WW
        add edi, PX0
        mov esi, PY0
        mov edx, WW-2
        mov ecx, WH
        mov r8d, COL_WHITE
        ; acesa?
        lea r14, [white_note]
        movzx r15d, byte [r14 + rbx]
        cmp r15d, [lit]
        jne .wnorm
        mov r8d, COL_LIT
.wnorm:
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; rótulo da tecla
        lea r14, [keymap]
        movzx r15d, byte [r14 + rbx + 0]
        lea rdx, [keymap]
        add rdx, rbx
        mov edi, ebx
        imul edi, WW
        add edi, PX0
        add edi, WW/2
        sub edi, 4
        mov esi, PY0+WH-18
        mov ecx, 1
        mov r8d, 0x33415C
        cmp dword [lit], 0
        jne .lbl2
.lbl2:
        ; destaca o rótulo da tecla acesa
        lea r14, [white_note]
        movzx r15d, byte [r14 + rbx]
        cmp r15d, [lit]
        jne .lblc
        mov r8d, 0x0B3A5A
.lblc:
        mov rax, [r12 + 8*API_TEXT]
        call rax
        inc ebx
        jmp .wl
.wd:
        ; teclas pretas
        xor ebx, ebx
.bl:
        cmp ebx, 5
        jae .bd
        lea r14, [black_pos]
        mov eax, [r14 + rbx*4]
        imul eax, eax, WW
        add eax, PX0
        add eax, WW
        sub eax, BW/2
        mov edi, eax
        mov esi, PY0
        mov edx, BW
        mov ecx, BH
        mov r8d, COL_BLACK
        ; acesa?
        lea r14, [black_note]
        movzx r15d, byte [r14 + rbx]
        cmp r15d, [lit]
        jne .bnorm
        mov r8d, COL_LIT
.bnorm:
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; rótulo
        lea r14, [black_note]
        movzx eax, byte [r14 + rbx]
        lea rdx, [keymap]
        add rdx, rax
        lea r14, [black_pos]
        mov eax, [r14 + rbx*4]
        imul eax, eax, WW
        add eax, PX0
        add eax, WW
        sub eax, BW/2
        add eax, BW/2
        sub eax, 4
        mov edi, eax
        mov esi, PY0+BH-18
        mov ecx, 1
        mov r8d, 0x9FB6D9
        mov rax, [r12 + 8*API_TEXT]
        call rax
        inc ebx
        jmp .bl
.bd:
        ; nota corrente em texto grande
        cmp dword [lit], 0
        je .none
        lea r14, [freqs]
        mov eax, [lit]
        mov esi, [r14 + rax*4]
        lea rdi, [numbuf]
        call utoa
        mov edi, 14
        mov esi, 224
        lea rdx, [s_freq]
        mov ecx, 5
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, 60
        mov esi, 224
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_LIT
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, 130
        mov esi, 224
        lea rdx, [s_hz]
        mov ecx, 3
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
.none:
        pop rbx
        ret

utoa:                               ; esi=n -> numbuf
        lea rdi, [numbuf + 20]
        mov byte [rdi], 0
        mov eax, esi
        mov ecx, 10
        xor r8d, r8d
.d:
        test eax, eax
        jz .done
        xor edx, edx
        div ecx
        add dl, '0'
        dec rdi
        mov [rdi], dl
        inc r8d
        jmp .d
.done:
        test r8d, r8d
        jnz .cp
        dec rdi
        mov byte [rdi], '0'
        inc r8d
.cp:
        mov r9, rdi
        lea rdi, [numbuf]
        xor ecx, ecx
.c:
        cmp ecx, r8d
        jae .cd
        mov al, [r9 + rcx]
        mov [rdi + rcx], al
        inc ecx
        jmp .c
.cd:
        mov byte [rdi + rcx], 0
        ret

; ---- dados ------------------------------------------------------------------
s_title: db "Piano", 0
s_hdr:   db "PIANO - EnzoOS HDA", 0
s_hint:  db "A S D F G H J K (brancas)  W E T Y U (pretas)", 0
s_freq:  db "Freq", 0
s_hz:    db "Hz", 0

; freqüências das 13 notas (C4..C5)
freqs:   dd 262,277,294,311,330,349,370,392,415,440,466,494,523

; nota de cada branca (0=C4..12=C5)
white_note: db 0,2,4,5,7,9,11,12
; nota de cada preta
black_note: db 1,3,6,8,10
; espaço (antes da branca) de cada preta: C#,D#,F#,G#,A# -> 0,1,3,4,5
black_pos: dd 0,1,3,4,5

; mapa tecla -> nota (índice = nota)
keymap:  db 'a','w','s','e','d','f','t','g','y','h','u','j','k'

tw_:      dd 420
th_:      dd 250
lit:      dd 0
littick:  dd 0

align 16
numbuf: times 32 db 0

image_end:
