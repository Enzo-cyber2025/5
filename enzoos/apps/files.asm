; =============================================================================
;  EnzoOS — apps/files.asm: FILES.ENZ v2 — navegador de arquivos do ENZFS
;
;  Upgrade 6GB: lista diretórios inteiros via fs_read (buffer 52 KB = dirents
;  de um diretório cheio, 13 blocos), scroll por teclado, seleção, viewer de
;  texto com paginação (arquivos de até 52 KB), tipo de entrada via API 37
;  (fstype). Navegação: setas/PgUp/PgDn/Home/End/Enter, ESC sobe, clique ok.
;
;  Convenção: NUNCA manter ponteiros em r14/r15 através de chamadas de API
;  (voláteis); estado vive na memória (dirbuf/ent_off/view_ptr/view_rem).
;  EV_PAINT só é despachado no launch: todo handler que muda estado chama
;  render (desenha no W_BUF) + invalidate (WM copia p/ a tela).
;
;  App .ENZ cru (org 0, entry 0) — cabeçalho gerado por tools/mkenz.py.
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_INVAL   12
%define API_ALLOC   13
%define API_ROUND   23
%define API_FSOPEN  25
%define API_FSLIST  26
%define API_FSREAD  27
%define API_FSTYPE  37

%define ROW_H    18
%define LIST_Y   44
%define DIRBUF_SZ 53248             ; 13 blocos de 4 KB
%define VIEWBUF_SZ 53248
%define LINE_MAX  96

; ---------------------------------------------------------------- evento -----
app_entry:
        push rbx
        push rbp
        push r12
        push r13
        push r14
        push r15
        mov r12, rdi                ; APITBL
        mov r13, rsi                ; evento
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

; ---------------------------------------------------------------- paint ------
ev_paint:
        call render
        jmp epilogue

; ---------------------------------------------------------------- init -------
ev_init:
        mov eax, [r13+16]
        mov [tw_], eax
        mov eax, [r13+24]
        mov [th_], eax
        ; linhas visíveis = (th_ - LIST_Y - barra 26) / ROW_H
        sub eax, LIST_Y
        sub eax, 26
        xor edx, edx
        mov ecx, ROW_H
        div ecx
        test eax, eax
        jnz .rok
        mov eax, 8
.rok:   mov [rows_], eax
        lea rdi, [s_title]
        mov rax, [r12 + 8*API_TITLE]
        call rax
        ; buffers de diretório e de visualização
        mov edi, DIRBUF_SZ
        mov rax, [r12 + 8*API_ALLOC]
        call rax
        test rax, rax
        jz epilogue
        mov [dirbuf], rax
        mov edi, VIEWBUF_SZ
        mov rax, [r12 + 8*API_ALLOC]
        call rax
        test rax, rax
        jz epilogue
        mov [viewbuf], rax
        ; abre a raiz
        lea rdi, [s_root]
        mov rax, [r12 + 8*API_FSOPEN]
        call rax
        mov [cur_ino], eax
        lea rdi, [cur_path]
        lea rsi, [s_root]
        call copy_str
        mov edi, [cur_ino]
        call load_dir
        jmp epilogue

; ---------------------------------------------------------------- key --------
ev_key:
        mov eax, [r13+16]
        cmp dword [mode], 1
        je view_key
        ; ---- modo lista ----
        cmp eax, 0x85                 ; ESC sobe
        je k_updir
        cmp eax, 0x86                 ; SP_UP
        je k_up
        cmp eax, 0x87                 ; SP_DOWN
        je k_down
        cmp eax, 0x8C                 ; SP_PGUP
        je k_pgup
        cmp eax, 0x8D                 ; SP_PGDN
        je k_pgdn
        cmp eax, 0x8A                 ; SP_HOME
        je k_home
        cmp eax, 0x8B                 ; SP_END
        je k_end
        cmp eax, 13                   ; Enter
        je k_enter
        jmp k_inv
k_up:
        cmp dword [sel], 0
        je .ok
        dec dword [sel]
        mov eax, [sel]
        cmp eax, [scroll]
        jae .ok
        mov [scroll], eax
.ok:    jmp k_inv
k_down:
        call clamp_sel
        mov eax, [nents]
        test eax, eax
        jz epilogue
        dec eax
        cmp eax, [sel]
        jbe .last
        inc dword [sel]
        jmp .fix
.last:  mov [sel], eax
.fix:   call fix_scroll
        jmp k_inv
k_pgup:
        sub dword [sel], 20
        jns .a
        mov dword [sel], 0
.a:     sub dword [scroll], 20
        jns .b
        mov dword [scroll], 0
.b:     call clamp_sel
        call fix_scroll
        jmp k_inv
k_pgdn:
        add dword [sel], 20
        call clamp_sel
        add dword [scroll], 20
        call fix_scroll
        jmp k_inv
k_home:
        mov dword [sel], 0
        mov dword [scroll], 0
        jmp k_inv
k_end:
        mov eax, [nents]
        test eax, eax
        jz epilogue
        dec eax
        mov [sel], eax
        call fix_scroll
        jmp k_inv
k_enter:
        call open_sel
        jmp k_inv
k_updir:
        call go_up
        jmp k_inv
k_inv:
        call render                  ; redesenha no buffer da janela (W_BUF):
        call invalidate              ; EV_PAINT só existe no launch — o app
        jmp epilogue                 ; tem que se redesenhar ao mudar estado

; ---- viewer ----
view_key:
        cmp eax, 0x85                 ; ESC volta à lista
        je v_back
        cmp eax, 0x87                 ; baixo: uma linha
        je v_lnedn
        cmp eax, 0x86                 ; cima: uma linha
        je v_lnup
        cmp eax, 0x8D                 ; PgDn
        je v_pgdn
        cmp eax, 0x8C                 ; PgUp
        je v_pgup
        cmp eax, 0x8A                 ; Home
        je v_home
        cmp eax, 0x8B                 ; End
        je v_end
        jmp k_inv
v_back:
        mov dword [mode], 0
        jmp k_inv
v_lnedn:
        mov eax, [view_len]
        sub eax, 1
        cmp dword [view_off], eax
        jae k_inv
        inc dword [view_off]
        jmp k_inv
v_lnup:
        cmp dword [view_off], 0
        je k_inv
        dec dword [view_off]
        jmp k_inv
v_pgdn:
        mov eax, [rows_]
        add dword [view_off], eax
        mov ecx, [view_len]
        test ecx, ecx
        jz k_inv
        dec ecx
        cmp dword [view_off], ecx
        jbe k_inv
        mov [view_off], ecx
        jmp k_inv
v_pgup:
        mov eax, [rows_]
        sub dword [view_off], eax
        jns k_inv
        mov dword [view_off], 0
        jmp k_inv
v_home:
        mov dword [view_off], 0
        jmp k_inv
v_end:
        mov ecx, [view_len]
        test ecx, ecx
        jz k_inv
        dec ecx
        mov [view_off], ecx
        jmp k_inv

; ---------------------------------------------------------------- mouse ------
ev_mouse:
        mov eax, [r13+32]
        test eax, 1
        jz .out
        mov ebx, [r13+16]                  ; x
        mov ebp, [r13+24]                  ; y
        cmp dword [mode], 1
        je .view_click
        ; clique numa linha da lista?
        mov eax, ebp
        sub eax, LIST_Y
        jl .out
        xor edx, edx
        mov ecx, ROW_H
        div ecx
        cmp eax, [rows_]
        jae .out
        add eax, [scroll]
        cmp eax, [nents]
        jae .out
        ; já selecionada? -> abre; senão só seleciona
        cmp eax, [sel]
        jne .selrow
        call open_sel
        jmp .out2
.selrow:
        mov [sel], eax
        jmp .out2
.view_click:
        ; botão Voltar
        cmp ebx, 12
        jl .out
        cmp ebx, 132
        jg .out
        cmp ebp, 12
        jl .out
        cmp ebp, 40
        jg .out
        mov dword [mode], 0
.out2:  call render
        call invalidate
.out:   jmp epilogue

; ---- helpers ----------------------------------------------------------------
copy_str:                       ; rdi=dst rsi=src
.l:
        mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .d
        inc rsi
        inc rdi
        jmp .l
.d:     ret

slen:                           ; rdi=str -> eax (máx 4096: hardening)
        xor eax, eax
.l:
        cmp eax, 4096
        jae .d
        cmp byte [rdi + rax], 0
        je .d
        inc eax
        jmp .l
.d:     ret

text_at:                        ; edi=x esi=y rdx=str r8d=cor
        push rdi
        push rsi
        push rdx
        push r8
        mov rdi, rdx
        call slen
        mov ecx, eax
        pop r8
        pop rdx
        pop rsi
        pop rdi
        mov rax, [r12 + 8*API_TEXT]
        jmp rax

append_str:                     ; rdi=dst rsi=src — concatena no fim
        push rdi
.l:
        cmp byte [rdi], 0
        je .at
        inc rdi
        jmp .l
.at:
        pop rax
.c:
        mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .d
        inc rsi
        inc rdi
        jmp .c
.d:     ret

; build_sel_path: cur_path + "/" + namebuf -> sel_path
build_sel_path:
        push rdi
        push rsi
        lea rdi, [sel_path]
        lea rsi, [cur_path]
        call copy_str
        cmp byte [cur_path + 1], 0          ; "/" tem comprimento 1
        jne .sep
        cmp byte [cur_path], '/'
        jne .sep
        jmp .nos
.sep:
        lea rdi, [sel_path]
        lea rsi, [s_slash]
        call append_str
.nos:
        lea rdi, [sel_path]
        lea rsi, [namebuf]
        call append_str
        pop rsi
        pop rdi
        ret

; go_up: remove o último componente de cur_path e reabre
go_up:
        cmp byte [cur_path + 1], 0
        jne .go
        ret                                  ; já na raiz
.go:
        lea rdi, [cur_path]
        call slen
        lea rdi, [cur_path]
        add rdi, rax
.back:
        cmp rdi, cur_path + 1
        jbe .cut
        dec rdi
        cmp byte [rdi], '/'
        jne .back
.cut:
        cmp rdi, cur_path + 1
        ja .store
        lea rdi, [cur_path + 1]
.store:
        mov byte [rdi], 0
        cmp byte [cur_path], 0
        jne .open
        mov byte [cur_path], '/'
        mov byte [cur_path + 1], 0
.open:
        lea rdi, [cur_path]
        mov rax, [r12 + 8*API_FSOPEN]
        call rax
        cmp eax, -1
        je .bad
        mov [cur_ino], eax
        mov dword [sel], 0
        mov dword [scroll], 0
        mov edi, eax
        call load_dir
.bad:
        ret

; load_dir: edi=ino do diretório — lê TODOS os dirents p/ dirbuf e conta
load_dir:
        push rbx
        mov [cur_ino], edi
        mov rsi, [dirbuf]
        mov edx, DIRBUF_SZ
        mov rax, [r12 + 8*API_FSREAD]
        call rax
        mov [dir_len], eax
        ; conta entradas válidas (slots de 32 B: nome[24] + ino dd em +24)
        xor ebx, ebx                        ; índice
        xor eax, eax                        ; offset
.cnt:
        cmp eax, [dir_len]
        jae .cdone
        push rax
        mov rsi, [dirbuf]
        add rsi, rax
        cmp byte [rsi], 0
        pop rax
        je .cnext
        inc ebx
.cnext:
        add eax, 32
        jmp .cnt
.cdone:
        mov [nents], ebx
        pop rbx
        ret

; nth_valid: eax=índice -> eax=offset no dirbuf ou -1
nth_valid:
        push rbx
        push rdx
        test eax, eax
        jl .no
        cmp eax, [nents]
        jae .no
        mov ebx, eax                        ; alvo
        xor eax, eax                        ; offset
        xor edx, edx                        ; vistos
.scan:
        cmp eax, [dir_len]
        jae .no
        push rax
        mov rsi, [dirbuf]
        add rsi, rax
        cmp byte [rsi], 0
        pop rax
        jne .valid
        jmp .snext
.valid:
        cmp edx, ebx
        je .found
        inc edx
.snext:
        add eax, 32
        jmp .scan
.found:
        pop rdx
        pop rbx
        ret
.no:
        pop rdx
        pop rbx
        mov eax, -1
        ret

; clamp_sel: sel <= nents-1
clamp_sel:
        mov eax, [nents]
        test eax, eax
        jz .z
        dec eax
        cmp dword [sel], eax
        jbe .ok
        mov [sel], eax
.ok:    ret
.z:     mov dword [sel], 0
        ret

; fix_scroll: garante sel visível
fix_scroll:
        mov eax, [sel]
        sub eax, [rows_]
        inc eax
        cmp dword [scroll], eax
        jge .hi_ok
        mov [scroll], eax
.hi_ok:
        mov eax, [sel]
        cmp dword [scroll], eax
        jle .lo_ok
        mov [scroll], eax
.lo_ok:
        cmp dword [scroll], 0
        jge .s_ok
        mov dword [scroll], 0
.s_ok:  ret

; open_sel: abre a entrada selecionada (dir entra, arquivo -> viewer)
open_sel:
        push rbx
        mov eax, [sel]
        call nth_valid
        cmp eax, -1
        je .out
        mov [ent_off], eax
        ; copia nome p/ namebuf (r14 só entre operações de memória)
        mov r14, [dirbuf]
        mov eax, [ent_off]
        add r14, rax
        lea rdi, [namebuf]
        lea rsi, [r14]
        mov ecx, 23
.cp:    mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .cpd
        inc rsi
        inc rdi
        dec ecx
        jnz .cp
.cpd:   mov byte [rdi], 0
        ; tipo da entrada
        mov edi, [r14 + 24]            ; ino
        mov rax, [r12 + 8*API_FSTYPE]
        call rax
        cmp eax, 2
        je .dir
        cmp eax, 1
        jne .out
        ; ---- arquivo ----
        call build_sel_path
        lea rdi, [sel_path]
        mov rax, [r12 + 8*API_FSOPEN]
        call rax
        cmp eax, -1
        je .out
        mov edi, eax
        mov rsi, [viewbuf]
        mov edx, VIEWBUF_SZ
        mov rax, [r12 + 8*API_FSREAD]
        call rax
        mov [view_len], eax
        mov dword [view_off], 0
        mov dword [mode], 1
        jmp .out
        ; ---- diretório ----
.dir:   call build_sel_path
        lea rdi, [sel_path]
        mov rax, [r12 + 8*API_FSOPEN]
        call rax
        cmp eax, -1
        je .out
        mov [cur_ino], eax
        lea rdi, [cur_path]
        lea rsi, [sel_path]
        call copy_str
        mov edi, [cur_ino]
        call load_dir
        mov dword [sel], 0
        mov dword [scroll], 0
.out:   pop rbx
        ret

; invalidate: pede repintura da janela (WM -> ev_paint)
invalidate:
        mov rax, [r12 + 8*API_INVAL]
        jmp rax

; ---- itoa decimal (status bar) ------------------------------------------------
; u32str: eax=valor rdi=dst -> escreve decimal ASCIIZ
u32str:
        push rbx
        push rcx
        push rdx
        push rsi
        mov ebx, 10
        xor ecx, ecx
.dv:    xor edx, edx
        div ebx
        add dl, '0'
        push rdx
        inc ecx
        test eax, eax
        jnz .dv
.wr:    pop rax
        mov [rdi], al
        inc rdi
        loop .wr
        mov byte [rdi], 0
        pop rsi
        pop rdx
        pop rcx
        pop rbx
        ret

; ---------------------------------------------------------------- render -----
render:
        cmp dword [mode], 1
        je render_view
        push rbx
        ; fundo
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, [th_]
        mov r8d, 0x0D1524
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; barra de caminho
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, LIST_Y
        mov r8d, 0x16233C
        mov r9d, 0x0D1524
        mov rax, [r12 + 8*22]               ; grad
        call rax
        mov edi, 12
        mov esi, 14
        lea rdx, [cur_path]
        mov r8d, 0x7FD8FF
        call text_at
        ; barra de status
        mov esi, [th_]
        sub esi, 26
        xor edi, edi
        mov edx, [tw_]
        mov ecx, 26
        mov r8d, 0x16233C
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; "N itens" na barra
        lea rdi, [tmpbuf]
        mov eax, [nents]
        call u32str
        lea rdi, [tmpbuf2]
        lea rsi, [tmpbuf]
        call copy_str
        lea rdi, [tmpbuf2]
        lea rsi, [s_itens]
        call append_str
        mov edi, 12
        mov esi, [th_]
        sub esi, 18
        lea rdx, [tmpbuf2]
        mov r8d, 0x9FB4D8
        call text_at
        ; dica na barra
        mov edi, 150
        mov esi, [th_]
        sub esi, 18
        lea rdx, [s_hint]
        mov r8d, 0x5C748F
        call text_at
        ; ---- linhas ----
        xor ebx, ebx                        ; linha na tela
.rows:
        cmp ebx, [rows_]
        jae .rows_end
        mov eax, [scroll]
        add eax, ebx
        cmp eax, [nents]
        jae .rows_end
        push rax
        call nth_valid
        cmp eax, -1
        pop rdx                             ; índice (descarta)
        je .rows_end
        mov [tmp_off], eax
        ; y da linha
        mov eax, ebx
        imul eax, ROW_H
        add eax, LIST_Y + 3
        mov [tmp_y], eax
        ; seleção?
        mov eax, [scroll]
        add eax, ebx
        cmp eax, [sel]
        jne .nosel
        mov edi, 8
        mov esi, [tmp_y]
        mov edx, [tw_]
        sub edx, 20
        mov ecx, ROW_H - 2
        mov r8d, 0x1D3A5F
        mov rax, [r12 + 8*API_RECT]
        call rax
.nosel:
        ; tipo da entrada (fstype; r14 volátil — recarrega sempre)
        mov r14, [dirbuf]
        mov eax, [tmp_off]
        add r14, rax
        mov edi, [r14 + 24]                 ; ino
        mov rax, [r12 + 8*API_FSTYPE]
        call rax
        mov [tmp_type], eax
        ; copia nome p/ namebuf2
        mov r14, [dirbuf]
        mov eax, [tmp_off]
        add r14, rax
        lea rdi, [namebuf2]
        lea rsi, [r14]
        mov ecx, 23
.cpn:   mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .cpnd
        inc rsi
        inc rdi
        dec ecx
        jnz .cpn
.cpnd:  mov byte [rdi], 0
        ; desenha nome
        mov edi, 34
        mov esi, [tmp_y]
        lea rdx, [namebuf2]
        mov r8d, 0xE8ECF4                   ; arquivo: claro
        cmp dword [tmp_type], 2
        jne .notdir
        mov r8d, 0x7FD8FF                   ; diretório: ciano
.notdir:
        call text_at
        ; marcador
        mov edi, 14
        mov esi, [tmp_y]
        lea rdx, [s_fmark]
        cmp dword [tmp_type], 2
        jne .mk
        lea rdx, [s_dmark]
.mk:    mov r8d, 0xF5A86B
        call text_at
        inc ebx
        jmp .rows
.rows_end:
        ; ---- scrollbar ----
        cmp dword [nents], 0
        je .nosb
        mov eax, [rows_]
        cmp eax, [nents]
        jae .nosb
        ; trilho
        mov edi, [tw_]
        sub edi, 12
        mov esi, LIST_Y + 2
        mov edx, 6
        mov ecx, [rows_]
        imul ecx, ROW_H
        mov r8d, 0x101A2C
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; polegar
        mov eax, [rows_]
        imul eax, ROW_H
        sub eax, 10
        mov ecx, eax                        ; altura útil
        mov eax, [scroll]
        imul eax, ecx
        mov edx, [nents]
        sub edx, [rows_]
        jz .nosb
        ; FIX: 'div edx' usava EDX como divisor E como palavra alta do
        ; dividendo (EDX:EAX) — qualquer eax >= divisor estourava o
        ; quociente em 32 bits -> #DE e o app morria no 1º render.
        mov esi, edx                ; divisor em ESI
        xor edx, edx                ; palavra alta do dividendo = 0
        div esi
        add eax, LIST_Y + 4
        mov esi, eax
        mov edi, [tw_]
        sub edi, 12
        mov edx, 6
        mov r8d, 0x2D4570
        mov ecx, 10
        mov rax, [r12 + 8*API_RECT]
        call rax
.nosb:
        pop rbx
        ret

render_view:
        push rbx
        ; fundo
        xor edi, edi
        xor esi, esi
        mov edx, [tw_]
        mov ecx, [th_]
        mov r8d, 0x101826
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; botão Voltar
        mov edi, 12
        mov esi, 12
        mov edx, 120
        mov ecx, 28
        mov r8d, 7
        mov r9d, 0xFF1C3B72
        mov rax, [r12 + 8*API_ROUND]
        call rax
        mov edi, 34
        mov esi, 20
        lea rdx, [s_back]
        mov r8d, 0xF2F5FA
        call text_at
        ; nome do arquivo
        mov edi, 150
        mov esi, 20
        lea rdx, [namebuf]
        mov r8d, 0x7FD8FF
        call text_at
        ; conteúdo: rows_ linhas a partir de view_off
        xor ebx, ebx                        ; linha
        mov r14, [viewbuf]
        mov eax, [view_off]
        add r14, rax
        mov r15d, [view_len]
        sub r15d, eax                       ; restante
        jns .ok_rem
        xor r15d, r15d
.ok_rem:
.lines:
        cmp ebx, [rows_]
        jae .ld
        ; fim do buffer?
        call view_next_line                 ; rax = comprimento ou -1
        cmp eax, -1
        je .ld
        ; desenha (r14 = início da linha)
        mov ecx, eax
        mov edi, 14
        mov esi, ebx
        imul esi, ROW_H
        add esi, 52
        push r14
        mov rdx, r14
        mov r8d, 0xD8DEEA
        mov rax, [r12 + 8*API_TEXT]
        call rax
        pop r14
        ; avança r14 e o restante
        call view_line_len                  ; rax = comprimento
        lea r14, [r14 + rax + 1]
        sub r15d, eax
        sub r15d, 1
        jns .r_ok
        xor r15d, r15d
.r_ok:  inc ebx
        jmp .lines
.ld:
        ; rodapé do viewer
        mov edi, 12
        mov esi, [th_]
        sub esi, 18
        lea rdx, [s_vhint]
        mov r8d, 0x5C748F
        call text_at
        ; posição: view_off/view_len
        lea rdi, [tmpbuf]
        mov eax, [view_off]
        call u32str
        lea rdi, [tmpbuf2]
        lea rsi, [tmpbuf]
        call copy_str
        lea rdi, [tmpbuf2]
        lea rsi, [s_of]
        call append_str
        lea rdi, [tmpbuf2]
        lea rsi, [namebuf]
        call append_str
        mov edi, 150
        mov esi, [th_]
        sub esi, 18
        lea rdx, [tmpbuf2]
        mov r8d, 0x9FB4D8
        call text_at
        pop rbx
        ret

; view_next_line: r14 = pos, r15d = restante -> eax = comprimento (-1 fim)
view_next_line:
        test r15d, r15d
        jle .none                 ; sem restante -> fim (evita api_text com len=0)
        xor eax, eax
.l:
        cmp eax, r15d
        jae .eob
        cmp eax, LINE_MAX
        jae .full
        movzx edx, byte [r14 + rax]
        test edx, edx
        jz .eob
        cmp dl, 10
        je .full
        inc eax
        jmp .l
.eob:
        ret
.full:
        ret
.none:
        mov eax, -1
        ret

; view_line_len: idem, mas -1 quando nada restante
view_line_len:
        cmp r15d, 0
        jle .none
        xor eax, eax
.l:
        cmp eax, r15d
        jae .eob
        cmp eax, LINE_MAX
        jae .full
        movzx edx, byte [r14 + rax]
        test edx, edx
        jz .eob
        cmp dl, 10
        je .full
        inc eax
        jmp .l
.eob:
        ret
.full:
        ret
.none:
        mov eax, -1
        ret

; ---- dados ------------------------------------------------------------------
tw_:    dd 460
th_:    dd 380
rows_:  dd 17
mode:   dd 0
cur_ino: dd 0
sel:    dd 0
scroll: dd 0
nents:  dd 0
dir_len: dd 0
ent_off: dd 0
view_len: dd 0
view_off: dd 0
dirbuf: dq 0
viewbuf: dq 0

cur_path: times 96 db 0
sel_path: times 128 db 0
namebuf:  times 24 db 0
namebuf2: times 24 db 0
tmpbuf:   times 16 db 0
tmpbuf2:  times 64 db 0
tmp_off:  dd 0
tmp_y:    dd 0
tmp_type: dd 0

s_root:  db "/", 0
s_slash: db "/", 0
s_title: db "Arquivos", 0
s_back:  db "< Voltar", 0
s_fmark: db "ARQ", 0
s_dmark: db "DIR", 0
s_itens: db " itens", 0
s_hint:  db "Enter abre | ESC sobe", 0
s_vhint: db "PgUp/PgDn navega | ESC volta", 0
s_of:    db " / ", 0
