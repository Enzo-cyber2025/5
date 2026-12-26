; =============================================================================
;  EnzoOS — apps/life.asm: LIFE.ENZ — Jogo da Vida de Conway
;
;  Universo toroidal 100x72, células de 3 px. Uma geração a cada 8 ticks.
;  ESPAÇO semeia aleatório, C limpa, G solta um glider, ENTER pausa.
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_INVAL   12
%define API_RAND    11
%define API_PX      20

%define CW      100                  ; colunas
%define CH      72                   ; linhas
%define CS      3                    ; tamanho da célula em px
%define GX      10
%define GY      30

%define COL_BG     0x0B1220
%define COL_CELL   0x53E0A0
%define COL_TXT    0xF2F5FA
%define COL_DIM    0x66809E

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
        call seed_random
        call redraw_all
        jmp epilogue

ev_paint:
        call clear_bg
        call redraw_all
        jmp epilogue

ev_key:
        mov eax, [r13+16]
        cmp eax, ' '
        je .seed
        cmp eax, 'c'
        je .clear
        cmp eax, 'C'
        je .clear
        cmp eax, 'g'
        je .glider
        cmp eax, 'G'
        je .glider
        cmp eax, 13
        jne .done
        xor dword [paused], 1
        call status_line
        jmp .done
.seed:
        call seed_random
        jmp .rd
.clear:
        call clear_grid
        jmp .rd
.glider:
        call place_glider
.rd:
        call clear_bg
        call redraw_all
.done:
        jmp epilogue

ev_tick:
        cmp dword [paused], 1
        je .no
        inc dword [subtick]
        cmp dword [subtick], 8
        jb .no
        mov dword [subtick], 0
        call generation
        inc dword [gen]
        call status_line
.no:
        jmp epilogue

; ---- lógica ----------------------------------------------------------------
seed_random:
        xor r14d, r14d                 ; índice
        lea r10, [grid]
.sr:
        cmp r14d, CW*CH
        jae .done
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 7
        cmp eax, 0
        jne .dead
        mov byte [r10 + r14], 1
        jmp .next
.dead:
        mov byte [r10 + r14], 0
.next:
        inc r14d
        jmp .sr
.done:
        mov dword [gen], 0
        ret

clear_grid:
        xor r14d, r14d
        lea r10, [grid]
.cg:
        cmp r14d, CW*CH
        jae .done
        mov byte [r10 + r14], 0
        inc r14d
        jmp .cg
.done:
        mov dword [gen], 0
        ret

place_glider:
        ; glider clássico em (50,30)
        lea r10, [grid]
        mov byte [r10 + 30*CW + 51], 1
        mov byte [r10 + 31*CW + 49], 1
        mov byte [r10 + 31*CW + 51], 1
        mov byte [r10 + 32*CW + 50], 1
        mov byte [r10 + 32*CW + 51], 1
        ret

; conta vizinhos de (x=ecx, y=edx) -> eax
neighbors:
        xor eax, eax
        ; 8 vizinhos com wrap
        lea r9, [deltas]
        xor r10d, r10d
.n:
        cmp r10d, 8
        jae .done
        mov r11d, ecx
        add r11d, [r9 + r10*8]        ; dx (dword baixo)
        ; wrap x
        cmp r11d, 0
        jge .x1
        add r11d, CW
        jmp .x2
.x1:
        cmp r11d, CW
        jl .x2
        sub r11d, CW
.x2:
        mov r8d, edx
        add r8d, [r9 + r10*8 + 4]     ; dy
        cmp r8d, 0
        jge .y1
        add r8d, CH
        jmp .y2
.y1:
        cmp r8d, CH
        jl .y2
        sub r8d, CH
.y2:
        imul r8d, r8d, CW
        add r8d, r11d
        lea rbx, [grid]
        movzx r11d, byte [rbx + r8]
        add eax, r11d
        inc r10d
        jmp .n
.done:
        ret

; uma geração (grid -> next, depois diff visual)
generation:
        xor r14d, r14d                 ; y
.gy:
        cmp r14d, CH
        jae .gyd
        xor r15d, r15d                 ; x
.gx:
        cmp r15d, CW
        jae .gxd
        mov ecx, r15d
        mov edx, r14d
        call neighbors                 ; eax = n
        mov rax, r14
        imul rax, rax, CW
        add rax, r15
        lea rbx, [grid]
        movzx r8d, byte [rbx + rax]
        mov r9d, 0                     ; novo estado
        test r8d, r8d
        jz .dead
        cmp eax, 2
        jl .set
        cmp eax, 3
        jg .set
        mov r9d, 1
        jmp .set
.dead:
        cmp eax, 3
        jne .set
        mov r9d, 1
.set:
        ; mudou? desenha diff
        cmp r9d, r8d
        je .same
        mov edi, r15d
        mov esi, r14d
        cmp r9d, 0
        jne .birth
        ; morte: apaga a célula
        call draw_dead
        jmp .same
.birth:
        call draw_alive
.same:
        mov rax, r14
        imul rax, rax, CW
        add rax, r15
        lea rbx, [next]
        mov byte [rbx + rax], r9b
        inc r15d
        jmp .gx
.gxd:
        inc r14d
        jmp .gy
.gyd:
        ; next -> grid
        xor r14d, r14d
        lea r10, [grid]
        lea r11, [next]
.cp:
        cmp r14d, CW*CH
        jae .cpd
        mov al, [r11 + r14]
        mov [r10 + r14], al
        inc r14d
        jmp .cp
.cpd:
        ret

; ---- desenho -----------------------------------------------------------------
; px_cell: edi=px x, esi=px y, edx=cor -> quadrado 3x3 de pixels
px_cell:
        push r10
        push r11
        mov r10d, 3                    ; dy
.rl:    test r10d, r10d
        jz .rd
        mov r11d, 3                    ; dx
.rc:    test r11d, r11d
        jz .rcd
        push rdi
        push rsi
        push rdx
        add edi, 3
        sub edi, r11d
        add esi, 3
        sub esi, r10d
        mov rax, [r12 + 8*API_PX]
        call rax
        pop rdx
        pop rsi
        pop rdi
        dec r11d
        jmp .rc
.rcd:   dec r10d
        jmp .rl
.rd:    pop r11
        pop r10
        ret

draw_alive:                          ; edi=x, esi=y (célula)
        push rdi
        push rsi
        imul edi, edi, CS
        add edi, GX
        imul esi, esi, CS
        add esi, GY
        mov edx, COL_CELL
        call px_cell
        pop rsi
        pop rdi
        ret

draw_dead:                           ; edi=x, esi=y (célula)
        push rdi
        push rsi
        imul edi, edi, CS
        add edi, GX
        imul esi, esi, CS
        add esi, GY
        mov edx, COL_BG
        call px_cell
        pop rsi
        pop rdi
        ret

clear_bg:
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, [th_]
        mov r8d, COL_BG
        mov rax, [r12 + 8*API_RECT]
        call rax
        mov edi, GX
        mov esi, 8
        lea rdx, [s_hdr]
        mov ecx, 13
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        call status_line
        ret

redraw_all:
        xor r14d, r14d
.l:
        cmp r14d, CW*CH
        jae .d
        lea r10, [grid]            ; volátil através das APIs: recarrega
        cmp byte [r10 + r14], 0
        je .n
        mov edi, r14d
        xor edx, edx
        mov ecx, CW
        div ecx                         ; eax=y, edx=x
        mov edi, edx
        mov esi, eax
        call draw_alive
.n:
        inc r14d
        jmp .l
.d:
        ret

status_line:
        mov edi, GX
        mov esi, 18
        lea rdx, [s_gen]
        mov ecx, 4
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ; número
        lea rdi, [numbuf]
        mov eax, [gen]
        call utoa
        mov edi, GX+40
        mov esi, 18
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_TXT
        mov rax, [r12 + 8*API_TEXT]
        call rax
        cmp dword [paused], 0
        je .run
        mov edi, GX+90
        mov esi, 18
        lea rdx, [s_paused]
        mov ecx, 7
        mov r8d, 0xE0B055
        mov rax, [r12 + 8*API_TEXT]
        call rax
        jmp .d
.run:
        mov edi, GX+90
        mov esi, 18
        lea rdx, [s_run]
        mov ecx, 8
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
.d:
        ret

utoa:
        lea rdi, [numbuf + 20]
        mov byte [rdi], 0
        mov ecx, 10
        xor r8d, r8d
        test eax, eax
        jz .z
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
.z:
        dec rdi
        mov byte [rdi], '0'
        inc r8d
.done:
        mov r9, rdi
        lea rdi, [numbuf]
        xor ecx, ecx
.cp:
        cmp ecx, r8d
        jae .cd
        mov al, [r9 + rcx]
        mov [rdi + rcx], al
        inc ecx
        jmp .cp
.cd:
        mov byte [rdi + rcx], 0
        ret

; ---- dados -------------------------------------------------------------------
s_title:   db "Vida (Game of Life)", 0
s_hdr:     db "VIDA - Conway", 0
s_gen:     db "Ger.", 0
s_paused:  db "PAUSA", 0
s_run:     db "rodando", 0

; 8 deltas (dx, dy)
deltas: dd -1,-1, 0,-1, 1,-1, -1,0, 1,0, -1,1, 0,1, 1,1

tw_:     dd 330
th_:     dd 265
gen:     dd 0
subtick: dd 0
paused:  dd 0

align 16
grid:  times CW*CH db 0
next:  times CW*CH db 0
numbuf: times 32 db 0

image_end:
