; =============================================================================
;  EnzoOS — apps/velha.asm: VELHA.ENZ — jogo da velha contra o computador
;
;  Clique (ou teclas 1..9) para jogar X; a CPU responde na hora.
;  R zera o placar. CPU: ganha > bloqueia > centro > canto > qualquer.
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_INVAL   12
%define API_RAND    11
%define API_LINE    21

%define CELLW   84
%define BX      24                   ; origem do tabuleiro
%define BY      64

%define COL_BG     0x0B1220
%define COL_GRID   0x2D9CDB
%define COL_X      0x53E0A0
%define COL_O      0xE0A24B
%define COL_TXT    0xF2F5FA
%define COL_DIM    0x66809E
%define COL_WIN    0x2D9CDB

; board: 9 bytes (0 vazio, 1=X, 2=O); state 0 jogando 1 X ganhou 2 O ganhou 3 empate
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

ev_key:
        mov eax, [r13+16]
        cmp eax, 'r'
        je .rst
        cmp eax, 'R'
        je .rst
        ; 1..9 -> célula
        cmp eax, '1'
        jb .done
        cmp eax, '9'
        ja .done
        sub eax, '1'
        mov edi, eax
        call player_move
        jmp .done
.rst:
        mov dword [sx], 0
        mov dword [so], 0
        mov dword [sd], 0
        call board_reset
        call render
.done:
        jmp epilogue

ev_mouse:
        mov eax, [r13+16]              ; x
        mov ecx, [r13+24]              ; y
        sub eax, BX
        sub ecx, BY
        cmp eax, 0
        jl .out
        cmp ecx, 0
        jl .out
        xor edx, edx
        mov r8d, CELLW
        div r8d                        ; col
        cmp eax, 3
        jae .out
        mov r14d, eax
        mov eax, ecx
        xor edx, edx
        mov r8d, CELLW
        div r8d                        ; linha
        cmp eax, 3
        jae .out
        imul eax, eax, 3
        add eax, r14d
        mov edi, eax
        call player_move
.out:
        jmp epilogue

; ---- jogada do humano (edi = célula 0..8) -----------------------------------
player_move:
        cmp dword [state], 0
        jne .ret
        lea r10, [board]
        cmp byte [r10 + rdi], 0
        jne .ret
        mov byte [r10 + rdi], 1
        call check_state
        cmp dword [state], 0
        jne .show
        call cpu_move
        call check_state
.show:
        call render
.ret:
        ret

; ---- CPU: acha a melhor jogada ----------------------------------------------
cpu_move:
        ; 1) vitória imediata
        mov edi, 2
        call find_win
        test eax, eax
        jns .place
        ; 2) bloqueio
        mov edi, 1
        call find_win
        test eax, eax
        jns .place
        ; 3) centro
        cmp byte [board + 4], 0
        jne .noc
        mov eax, 4
        jmp .place
.noc:
        ; 4) cantos livres (varredura com embaralhamento simples)
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 3
        mov r14d, eax                  ; início da varredura
        xor r15d, r15d
.cr:
        cmp r15d, 4
        jae .any
        mov eax, r14d
        add eax, r15d
        and eax, 3
        lea rcx, [corners]
        movzx eax, byte [rcx + rax]
        lea r11, [board]
        cmp byte [r11 + rax], 0
        je .place
        inc r15d
        jmp .cr
.any:
        ; 5) qualquer célula livre
        xor eax, eax
.av:
        cmp eax, 9
        jae .ret0
        lea r11, [board]
        cmp byte [r11 + rax], 0
        je .place
        inc eax
        jmp .av
.ret0:
        xor eax, eax
        ret
.place:
        lea r11, [board]
        mov byte [r11 + rax], 2
        ret

; find_win(edi=quem) -> eax = célula que completa, ou -1
find_win:
        xor r14d, r14d                 ; índice da linha
.l:
        cmp r14d, 8
        jae .none
        ; conta peças de "quem" e vazios na linha
        xor ecx, ecx                   ; count
        xor edx, edx                   ; empty cell (-1 se 2+)
        xor r15d, r15d                 ; i
.s:
        cmp r15d, 3
        jae .sd
        lea r8, [wins]
        mov eax, r14d
        imul eax, eax, 3
        add eax, r15d
        movzx r9d, byte [r8 + rax]
        lea r11, [board]
        movzx r10d, byte [r11 + r9]
        cmp r10d, 0
        jne .notempty
        mov edx, r9d
        jmp .nxt
.notempty:
        cmp r10d, edi
        jne .brk                      ; célula do adversário: linha morta
        inc ecx
.nxt:
        inc r15d
        jmp .s
.brk:
        jmp .next
.sd:
        cmp ecx, 2
        jne .next
        cmp edx, -1
        je .next
        mov eax, edx
        ret
.next:
        inc r14d
        jmp .l
.none:
        mov eax, -1
        ret

; ---- estado do jogo ----------------------------------------------------------
check_state:
        ; varre linhas vencedoras
        xor r14d, r14d
.l:
        cmp r14d, 8
        jae .nod
        lea r8, [wins]
        mov eax, r14d
        imul eax, eax, 3
        movzx r9d, byte [r8 + rax]
        lea r11, [board]
        movzx r10d, byte [r11 + r9]
        test r10d, r10d
        jz .next
        mov eax, r14d
        imul eax, eax, 3
        inc eax
        movzx ecx, byte [r8 + rax]
        lea r11, [board]
        movzx ecx, byte [r11 + rcx]
        cmp ecx, r10d
        jne .next
        mov eax, r14d
        imul eax, eax, 3
        add eax, 2
        movzx ecx, byte [r8 + rax]
        lea r11, [board]
        movzx ecx, byte [r11 + rcx]
        cmp ecx, r10d
        jne .next
        ; r10d = vencedor
        mov [winner], r10d
        mov eax, 1
        cmp r10d, 1
        je .setw
        mov eax, 2
.setw:
        mov [state], eax
        ; guarda a linha vencedora para o traço
        mov eax, r14d
        mov [winline], eax
        ; placar
        cmp dword [state], 1
        jne .so
        inc dword [sx]
        jmp .ret
.so:
        inc dword [so]
.ret:
        ret
.next:
        inc r14d
        jmp .l
.nod:
        ; empate? (tabuleiro cheio)
        xor eax, eax
        lea r11, [board]
.f:
        cmp eax, 9
        jae .full
        cmp byte [r11 + rax], 0
        je .playing
        inc eax
        jmp .f
.full:
        mov dword [state], 3
        inc dword [sd]
        ret
.playing:
        mov dword [state], 0
        ret

board_reset:
        xor eax, eax
        lea r10, [board]
.b:
        cmp eax, 9
        jae .d
        mov byte [r10 + rax], 0
        inc eax
        jmp .b
.d:
        mov dword [state], 0
        mov dword [winline], -1
        ret

; ---- render --------------------------------------------------------------------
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
        ; placar
        mov edi, 24
        mov esi, 12
        lea rdx, [s_plx]
        mov ecx, 2
        mov r8d, COL_X
        mov rax, [r12 + 8*API_TEXT]
        call rax
        lea rdi, [numbuf]
        mov eax, [sx]
        call utoa
        mov edi, 44
        mov esi, 12
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_X
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, 76
        mov esi, 12
        lea rdx, [s_plo]
        mov ecx, 2
        mov r8d, COL_O
        mov rax, [r12 + 8*API_TEXT]
        call rax
        lea rdi, [numbuf]
        mov eax, [so]
        call utoa
        mov edi, 96
        mov esi, 12
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_O
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, 128
        mov esi, 12
        lea rdx, [s_pld]
        mov ecx, 8
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        lea rdi, [numbuf]
        mov eax, [sd]
        call utoa
        mov edi, 192
        mov esi, 12
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ; grade: 4 linhas
        mov edi, BX
        mov esi, BY + CELLW
        mov edx, BX + CELLW*3
        mov ecx, BY + CELLW
        mov r8d, COL_GRID
        mov rax, [r12 + 8*API_LINE]
        call rax
        mov edi, BX
        mov esi, BY + CELLW*2
        mov edx, BX + CELLW*3
        mov ecx, BY + CELLW*2
        mov r8d, COL_GRID
        mov rax, [r12 + 8*API_LINE]
        call rax
        mov edi, BX + CELLW
        mov esi, BY
        mov edx, BX + CELLW
        mov ecx, BY + CELLW*3
        mov r8d, COL_GRID
        mov rax, [r12 + 8*API_LINE]
        call rax
        mov edi, BX + CELLW*2
        mov esi, BY
        mov edx, BX + CELLW*2
        mov ecx, BY + CELLW*3
        mov r8d, COL_GRID
        mov rax, [r12 + 8*API_LINE]
        call rax
        ; peças (r10 é VOLÁTIL através das APIs: recarrega a cada iteração)
        xor ebx, ebx
.p:
        cmp ebx, 9
        jae .pd
        lea r10, [board]
        cmp byte [r10 + rbx], 1
        je .drawx
        cmp byte [r10 + rbx], 2
        je .drawo
        jmp .pn
.drawx:
        mov edi, ebx
        call draw_x
        jmp .pn
.drawo:
        mov edi, ebx
        call draw_o
.pn:
        inc ebx
        jmp .p
.pd:
        ; traço da vitória
        cmp dword [winline], -1
        je .nowin
        mov edi, [winline]
        call draw_strike
        ; mensagem
        mov edi, BX+18
        mov esi, BY + CELLW*3 + 14
        lea rdx, [s_winx]
        mov ecx, 16
        mov r8d, COL_X
        cmp dword [state], 1
        je .wtxt
        lea rdx, [s_wino]
        mov r8d, COL_O
        cmp dword [state], 2
        je .wtxt
        lea rdx, [s_draw]
        mov r8d, COL_DIM
        mov ecx, 5
.wtxt:
        mov rax, [r12 + 8*API_TEXT]
        call rax
.nowin:
        ; dica
        mov edi, BX+18
        mov esi, BY + CELLW*3 + 34
        lea rdx, [s_hint]
        mov ecx, 18
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        pop rbx
        ret

; draw_x(edi = célula): duas diagonais
draw_x:
        push rdi
        push rsi
        push rbx
        mov eax, edi
        xor edx, edx
        mov ecx, 3
        div ecx                         ; eax=linha, edx=col
        imul eax, eax, CELLW
        add eax, BY
        mov ebx, eax                    ; y0
        imul edx, edx, CELLW
        add edx, BX
        mov r14d, edx                   ; x0
        ; diagonal \
        mov edi, r14d
        add edi, 18
        mov esi, ebx
        add esi, 18
        mov edx, r14d
        add edx, CELLW-18
        mov ecx, ebx
        add ecx, CELLW-18
        mov r8d, COL_X
        mov rax, [r12 + 8*API_LINE]
        call rax
        ; diagonal /
        mov edi, r14d
        add edi, 18
        mov esi, ebx
        add esi, CELLW-18
        mov edx, r14d
        add edx, CELLW-18
        mov ecx, ebx
        add ecx, 18
        mov r8d, COL_X
        mov rax, [r12 + 8*API_LINE]
        call rax
        pop rbx
        pop rsi
        pop rdi
        ret

; draw_o(edi = célula): círculo por 20 segmentos
draw_o:
        push rdi
        push rsi
        push rbx
        push rbp
        push r10
        push r11
        mov eax, edi
        xor edx, edx
        mov ecx, 3
        div ecx
        imul eax, eax, CELLW
        add eax, BY
        add eax, CELLW/2
        mov ebp, eax                    ; cy
        imul edx, edx, CELLW
        add edx, BX
        add edx, CELLW/2
        mov r15d, edx                   ; cx
        xor ebx, ebx                    ; segmento (18 graus cada)
.seg:
        cmp ebx, 20
        jae .done
        mov eax, ebx
        imul eax, eax, 18
        mov r14d, eax                   ; a0
        mov edi, r14d
        mov esi, 24                     ; raio
        call pt                         ; eax=x0, ecx=y0
        push rax
        push rcx
        mov edi, r14d
        add edi, 18
        mov esi, 24
        call pt                         ; eax=x1, ecx=y1
        mov r10d, eax                   ; x1
        mov r11d, ecx                   ; y1
        pop rsi                         ; y0
        pop rdi                         ; x0
        mov edx, r10d                   ; x1
        mov ecx, r11d                   ; y1
        mov r8d, COL_O
        mov rax, [r12 + 8*API_LINE]
        call rax
        inc ebx
        jmp .seg
.done:
        pop r11
        pop r10
        pop rbp
        pop rbx
        pop rsi
        pop rdi
        ret

; pt(edi=grau, esi=raio) -> eax=x, ecx=y (centro em r15d= cx, ebp= cy)
pt:
        ; x = cx + r*cos(a)/10000
        push rsi
        push rdx
        push rdi
        mov r10d, edi
        lea r11, [cos_tab]
        movsx eax, word [r11 + r10*2]
        imul eax, esi
        cdq
        mov r10d, 10000
        idiv r10d
        add eax, r15d                   ; x
        mov r8d, eax
        pop rdi
        pop rdx
        pop rsi
        ; y = cy + r*sin(a)/10000
        mov r10d, edi
        lea r11, [sin_tab]
        movsx eax, word [r11 + r10*2]
        imul eax, esi
        cdq
        mov r10d, 10000
        idiv r10d
        add eax, ebp                    ; y
        mov ecx, eax
        mov eax, r8d
        ret

; draw_strike(edi = índice da linha vencedora)
draw_strike:
        push rdi
        push rsi
        lea r8, [wins]
        mov rax, rdi
        imul rax, rax, 3
        movzx r9d, byte [r8 + rax]
        mov r10d, r9d
        call cell_center
        mov r14d, eax                  ; x0
        mov r15d, ecx                  ; y0
        lea r8, [wins]
        mov rax, rdi
        imul rax, rax, 3
        add rax, 2
        movzx r9d, byte [r8 + rax]
        mov r10d, r9d
        call cell_center
        ; linha do centro da 1ª à 3ª célula
        mov edi, r14d
        mov esi, r15d
        mov edx, eax
        mov ecx, ecx
        mov r8d, COL_WIN
        mov rax, [r12 + 8*API_LINE]
        call rax
        pop rsi
        pop rdi
        ret

; cell_center(r10d = célula) -> eax=x, ecx=y
cell_center:
        push rdx
        push rsi
        mov eax, r10d
        xor edx, edx
        mov ecx, 3
        div ecx
        imul eax, eax, CELLW
        add eax, BY
        add eax, CELLW/2
        mov r11d, eax                  ; y
        imul edx, edx, CELLW
        add edx, BX
        add edx, CELLW/2
        mov ecx, r11d                  ; y
        mov eax, edx                   ; x
        pop rsi
        pop rdx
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

; ---- dados -----------------------------------------------------------------
s_title: db "Jogo da Velha", 0
s_plx:   db "X", 0
s_plo:   db "O", 0
s_pld:   db "Empates:", 0
s_winx:  db "Voce venceu! :)", 0
s_wino:  db "A CPU venceu!", 0
s_draw:  db "Empate", 0
s_hint:  db "Clique ou 1-9; R zera", 0

; 8 linhas vencedoras
wins:    db 0,1,2, 3,4,5, 6,7,8, 0,3,6, 1,4,7, 2,5,8, 0,4,8, 2,4,6
corners: db 0,2,6,8

tw_:     dd 300
th_:     dd 380
state:   dd 0
winner:  dd 0
winline: dd -1
sx:      dd 0
so:      dd 0
sd:      dd 0

align 16
board:  times 9 db 0
numbuf: times 32 db 0

%include "trig_tab.inc"

image_end:
