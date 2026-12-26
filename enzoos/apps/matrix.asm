; =============================================================================
;  EnzoOS — apps/matrix.asm: MATRIX.ENZ — chuva de caracteres (style Matrix)
;
;  Colunas de glifos caindo; cabeça branca, rastro verde. Render incremental:
;  cada tick só apaga a cauda e desenha a nova cabeça.
;  Estado por coluna em UMA tabela (head, speed, char, tail) acessada via
;  lea — endereçamento de label+índice montaria RVA absoluto (bug FOX).
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_INVAL   12
%define API_RAND    11

%define CW      8                    ; célula 8 x 16
%define CH      16
%define COLS    46
%define ROWS    15
%define MX      6
%define MY      30

; col_data: 4 dwords por coluna: [head, speed, char, tail]
%define CD_SZ   16

%define COL_BG     0x050807
%define COL_GREEN  0x27C46A
%define COL_BRIGHT 0xB8F5CE
%define COL_DIM    0x2E7D4F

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
        ; inicializa colunas (rbp = coluna corrente, r14d = contador)
        lea rbp, [col_data]
        xor r14d, r14d
.ini:
        cmp r14d, COLS
        jae .inid
        ; head começa espalhado (negativo = ainda fora da tela)
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 63
        sub eax, 60                    ; -60..3
        mov [rbp], eax
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 1
        inc eax
        mov [rbp + 4], eax             ; speed 1 ou 2
        mov dword [rbp + 8], 'A'
        mov dword [rbp + 12], 14
        add rbp, CD_SZ
        inc r14d
        jmp .ini
.inid:
        call clear_all
        jmp epilogue

ev_paint:
        ; redesenha algumas cabeças para não nascer vazio
        lea rbp, [col_data]
        xor r14d, r14d
.pp:
        cmp r14d, COLS
        jae .ppd
        mov eax, [rbp]                 ; head
        cmp eax, 0
        jl .pn
        cmp eax, ROWS
        jge .pn
        mov eax, [rbp + 8]
        call rand_char
        mov [rbp + 8], eax
        mov edi, r14d
        mov esi, [rbp]
        mov edx, eax
        mov r8d, COL_BRIGHT
        call draw_cell
.pn:
        add rbp, CD_SZ
        inc r14d
        jmp .pp
.ppd:
        jmp epilogue

ev_tick:
        call step
        jmp epilogue

; ---- passo: avança cada coluna ---------------------------------------------
step:
        lea rbp, [col_data]
        xor r14d, r14d
.col:
        cmp r14d, COLS
        jae .done
        ; nova cabeça
        mov eax, [rbp]
        add eax, [rbp + 4]
        mov [rbp], eax
        ; apaga as células cobertas pela velocidade (cauda)
        mov edi, r14d                 ; coluna (erase_cell: edi=col, ecx=row)
        mov ecx, eax
        sub ecx, [rbp + 12]            ; head - trail
        mov edx, [rbp + 4]             ; speed
.cl:
        test edx, edx
        jle .cld
        push rcx
        push rdx                       ; erase_cell clobbeia edx (arg do api_rect)
        call erase_cell
        pop rdx
        pop rcx
        inc ecx
        dec edx
        jmp .cl
.cld:
        ; se a cabeça antiga estava na tela, pinta ela de verde
        mov ecx, eax
        sub ecx, [rbp + 4]
        cmp ecx, 0
        jl .newhead
        cmp ecx, ROWS
        jge .newhead
        mov edi, r14d
        mov esi, ecx
        mov edx, [rbp + 8]
        mov r8d, COL_GREEN
        call draw_cell
.newhead:
        ; sorteia novo glifo e desenha a cabeça branca
        mov eax, [rbp + 8]
        call rand_char
        mov [rbp + 8], eax
        mov ecx, [rbp]
        cmp ecx, 0
        jl .next
        cmp ecx, ROWS
        jl .draw
        ; passou do fim: reinicia a coluna
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 31
        sub eax, 28                    ; -28..3
        mov [rbp], eax
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 1
        inc eax
        mov [rbp + 4], eax
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 15
        add eax, 8
        mov [rbp + 12], eax
        jmp .next
.draw:
        mov edi, r14d
        mov esi, ecx
        mov edx, [rbp + 8]
        mov r8d, COL_BRIGHT
        call draw_cell
.next:
        add rbp, CD_SZ
        inc r14d
        jmp .col
.done:
        ret

; erase_cell: edi=col, ecx=row -> rect preto
erase_cell:
        push rdi
        push rcx
        imul edi, edi, CW
        add edi, MX
        mov esi, ecx
        imul esi, esi, CH
        add esi, MY
        mov edx, CW
        mov ecx, CH
        mov r8d, COL_BG
        mov rax, [r12 + 8*API_RECT]
        call rax
        pop rcx
        pop rdi
        ret

; draw_cell: edi=col, esi=row, edx=char, r8d=cor
draw_cell:
        push rdx
        imul edi, edi, CW
        add edi, MX
        imul esi, esi, CH
        add esi, MY
        lea r9, [chbuf]
        mov [r9], dl
        mov byte [r9+1], 0
        pop rdx
        mov rdx, r9                    ; rdx = str
        mov ecx, 1                     ; len
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ret

rand_char:                          ; eax=anterior -> novo char em eax
        push rdi
        mov rdi, rax
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 63
        lea r9, [glyphs]
        movzx eax, byte [r9 + rax]
        cmp eax, edi
        jne .d
        inc eax
.d:
        pop rdi
        ret

clear_all:
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, [th_]
        mov r8d, COL_BG
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; faixa de título
        mov edi, MX
        mov esi, 8
        lea rdx, [s_hdr]
        mov ecx, 15
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ret

; ---- dados -------------------------------------------------------------------
s_title: db "Matrix", 0
s_hdr:   db "MATRIX - EnzoOS", 0

; glifos (64)
glyphs:  db "abcdefghijklmnopqrstuvwxyz0123456789"
         db "ABCDEFGHIJKLMNOPQRSTUVWXYZ#$%&*+-/<=>?@"

tw_:   dd 384
th_:   dd 290

align 16
col_data: times COLS*4 dd 0
chbuf:  db 0, 0

image_end:
