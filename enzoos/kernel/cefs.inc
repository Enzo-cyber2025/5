; =============================================================================
;  EnzoOS — kernel/cefs.inc: CEFS (sistema de arquivos da imagem de boot),
;  carregador do formato .ce (Certamente Executável) e API de aplicativos.
;
;  Cabeçalho .ce (64 bytes):
;    +0 "CE01"  +4 u16 hdrsize  +6 u16 flags  +8 u32 entry  +12 u32 image_size
;    +16 u32 api_ver  +20 u16 win_w  +22 u16 win_h  +24 u32 reservado
;    +28 nome[36]
; =============================================================================
%ifndef CEFS_INC
%define CEFS_INC
%define API_PTRS 64                ; ponteiros api_alloc registrados por app

section .ktext

; -----------------------------------------------------------------------------
k_cefs_init:
        push rbx
        mov eax, [boot_params + BP_IMG]   ; dword!
        mov ecx, [boot_params + BP_CEFS]
        add rax, rcx
        mov [cefs_base], rax
        cmp dword [rax], 0x53464543    ; "CEFS"
        jne .bad
        movzx ecx, word [rax+6]
        cmp ecx, MAX_FILES
        jbe .cnt_ok
        mov ecx, MAX_FILES
.cnt_ok:
        mov [ce_count], ecx
        mov edx, [rax+8]               ; data_start
        mov r8, rax
        add r8, rdx
        mov [cefs_data], r8
        xor r9d, r9d                   ; índice
.conv:
        cmp r9d, ecx
        jae .done
        mov r11, rax
        add r11, CEFS_HDR
        mov edx, r9d
        imul edx, CEFS_ENT
        add r11, rdx                   ; r11 = entrada CEFS
        mov edx, r9d
        imul edx, 40
        lea r10, [ce_files]
        add r10, rdx                   ; r10 = slot destino (stride fixo de 40)
        ; nome (20 bytes, maiúsculas)
        mov rsi, r11
        mov edx, 19
.ncpy:
        mov al, [rsi]
        test al, al
        jz .nz
        cmp al, 'a'
        jb .n1
        cmp al, 'z'
        ja .n1
        sub al, 32
.n1:
        mov [r10], al
        inc rsi
        inc r10
        dec edx
        jnz .ncpy
.nz:
        mov byte [r10], 0
        ; recarrega a base do slot e posiciona no campo ptr (+24)
        mov edx, r9d
        imul edx, 40
        lea r10, [ce_files]
        add r10, rdx
        add r10, 24
        ; ptr = cefs_data + offset
        mov edx, [r11 + CEN_OFF]
        mov rbx, [cefs_data]
        add rbx, rdx
        mov [r10], rbx
        add r10, 8
        ; size e flags
        mov edx, [r11 + CEN_SIZE]
        mov [r10], edx
        mov edx, [r11 + CEN_FLAGS]
        mov [r10 + 4], edx
        inc r9d
        jmp .conv
.done:
        pop rbx
        ret
.bad:
        mov dword [ce_count], 0
        mov rdi, s_cefs_bad
        call k_log
        pop rbx
        ret

; -----------------------------------------------------------------------------
; cefs_find: rdi=nome -> rax=índice ou -1 (caixa ignorada)
; -----------------------------------------------------------------------------
cefs_find:
        push rbx
        push r12
        xor r12d, r12d                 ; índice (rcx é clobberado pelo k_strcasecmp)
.loop:
        cmp r12d, [ce_count]
        jae .no
        imul rax, r12, 40
        lea rbx, [ce_files]
        add rbx, rax
        mov rsi, rbx
        call k_strcasecmp
        test rax, rax
        jz .found
        inc r12d
        jmp .loop
.found:
        mov rax, r12
        pop r12
        pop rbx
        ret
.no:
        mov rax, -1
        pop r12
        pop rbx
        ret

; cefs_get: rax=índice -> rax=ptr, rdx=size
cefs_get:
        imul rax, 40
        lea rcx, [ce_files]
        add rcx, rax
        mov rax, [rcx + 24]
        mov edx, [rcx + 32]
        ret

; -----------------------------------------------------------------------------
; app_launch: rdi=nome do arquivo .ce -> rax=slot ou código negativo
; -----------------------------------------------------------------------------
app_launch:
        push rbx
        push r12
        push r13
        push r14
        push r15
        mov r15, rdi                    ; nome
        call cefs_find
        cmp rax, -1
        jne .found
        pop r15
        pop r14
        pop r13
        pop r12
        pop rbx
        mov rax, -1
        ret
.found:
        mov rbx, rax
        mov rax, rbx
        call cefs_get                   ; rax=ptr, rdx=size
        mov r14, rax
        mov r13, rdx
        jmp enz_stage_common

; -----------------------------------------------------------------------------
; enzfs_stage: rdi=ptr da imagem, rsi=tamanho, rdx=nome -> rax=slot/erro
; (mesmo estágio do app_launch, para imagens vindas do ENZFS — usado pelo
;  fallback do k_exec e pela LOJA de apps)
; -----------------------------------------------------------------------------
enzfs_stage:
        push rbx
        push r12
        push r13
        push r14
        push r15
        mov r14, rdi                    ; ptr
        mov r13, rsi                    ; tamanho
        mov r15, rdx                    ; nome
enz_stage_common:
        ; hardening: cabeçalho completo (64 bytes) antes de ler campos
        cmp r13, 64
        jb .badce
        cmp dword [r14], CE_MAGIC
        je .ce_ok
        cmp dword [r14], 0x315A4E45         ; "ENZ1"
        je .ce_ok
        jmp .badce
.ce_ok:
        cmp dword [r14 + CE_ISIZE], 0
        je .badce
        cmp dword [r14 + CE_ISIZE], 0x400000
        ja .badce
        ; carrega no heap
        mov rdi, r13
        add rdi, 4095
        and rdi, -4096
        call k_alloc
        test rax, rax
        jz .nomem
        mov [img_ptr], rax
        mov rdi, rax
        mov rsi, r14
        mov rdx, r13
        call k_memcpy
        ; slot livre
        xor r12d, r12d
.slot:
        cmp r12d, MAX_APPS
        jae .noslot
        imul rax, r12, A_SIZEOF
        lea rcx, [app_slots]
        add rax, rcx
        cmp dword [rax + A_USED], 0
        je .slot_found
        inc r12
        jmp .slot
.slot_found:
        imul rbx, r12, A_SIZEOF
        lea rax, [app_slots]
        add rbx, rax                   ; rbx = slot
        mov dword [rbx + A_USED], 1
        mov rax, [img_ptr]
        mov [rbx + A_IMG], rax
        mov [rbx + A_SIZE], r13
        ; cópia imutável p/ o encerramento: app_slots é CPL0-writável e um
        ; app bugado/hostil corrompia A_IMG/A_SIZE — o free posterior
        ; liberava páginas vivas de outros donos (shadow, buffers) e o
        ; kernel pânico no composite. O close usa ESTA cópia.
        lea rdi, [launch_img]
        mov [rdi + r12*8], rax
        mov edx, r13d
        add edx, 4095
        shr edx, 12
        lea rdi, [launch_npg]
        mov [rdi + r12*4], edx
        mov dword [rbx + A_FMT], 1
        cmp dword [rax], 0x315A4E45         ; "ENZ1"?
        jne .not_enz
        call enz_build
        test rax, rax
        jz .badimp                           ; import não resolvido: aborta
.not_enz:
        mov edx, [rax + CE_ENTRY]           ; relê: enz_build clobbra edx
        ; hardening: entry precisa cair dentro da imagem carregada
        cmp edx, 64
        jb .badentry
        cmp edx, r13d
        jae .badentry
        add rax, rdx
        mov [rbx + A_ENTRY], rax
        ; nome do app (header +28)
        lea rdi, [rbx + A_NAME]
        mov rsi, [img_ptr]
        add rsi, 28
        mov r8d, 19
.nc:
        mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .ncd
        inc rsi
        inc rdi
        dec r8d
        jnz .nc
.ncd:
        mov byte [rbx + A_NAME + 19], 0
        ; dimensões da janela
        mov rax, [img_ptr]
        movzx edx, word [rax + 20]
        cmp edx, 160
        jae .w_ok
        mov edx, 480
.w_ok:
        mov [tmp_w], edx
        mov rax, [img_ptr]
        movzx edx, word [rax + 22]
        cmp edx, 120
        jae .h_ok
        mov edx, 320
.h_ok:
        mov [tmp_h], edx
        ; posição em cascata
        mov eax, [wnd_count]
        and eax, 7
        imul eax, 30
        add eax, 120
        mov edi, eax
        mov eax, [wnd_count]
        and eax, 7
        imul eax, 26
        add eax, 48
        mov esi, eax
        mov edx, [tmp_w]
        mov ecx, [tmp_h]
        mov r8, r15                     ; título = nome do arquivo
        mov r9d, r12d
        call wnd_create
        test rax, rax
        jz .nowin
        mov [rbx + A_WND], rax
        mov [tmp_wnd], rax
        ; INIT com as dimensões do conteúdo
        mov rdx, rax
        mov edx, [rdx + W_W]
        sub edx, 2
        mov rcx, [tmp_wnd]
        mov ecx, [rcx + W_H]
        sub ecx, TITLE_H
        sub ecx, 1
        mov edi, r12d
        mov esi, EV_INIT
        xor r8d, r8d
        xor r9d, r9d
        call app_dispatch
        mov edi, r12d
        mov esi, EV_PAINT
        xor edx, edx
        xor ecx, ecx
        xor r8d, r8d
        xor r9d, r9d
        call app_dispatch
        call wm_menu_refresh
        mov rax, r12
        jmp .done
.notfound:
        push r15
        mov rdi, s_al_nf
        call k_log
        mov rdi, r15
        call k_log
        pop r15
        mov rax, -1
        jmp .done
.badce:
        push r15
        mov rdi, s_al_bc
        call k_log
        mov rdi, r15
        call k_log
        pop r15
        mov rax, -2
        jmp .done
.nomem:
        mov rdi, s_al_nm
        call k_log
        mov rax, -3
        jmp .done
.badentry:
        push r15
        mov rdi, s_al_be
        call k_log
        mov rdi, r15
        call k_log
        pop r15
        mov dword [rbx + A_USED], 0
        mov rdi, [img_ptr]
        mov rsi, r13
        add rsi, 4095
        and rsi, -4096
        call k_free_bytes
        mov rax, -6
        jmp .done
.badimp:
        push r15
        mov rdi, s_al_bi
        call k_log
        mov rdi, r15
        call k_log
        pop r15
        mov dword [rbx + A_USED], 0
        mov rdi, [img_ptr]
        mov rsi, r13
        add rsi, 4095
        and rsi, -4096
        call k_free_bytes
        mov rax, -7
        jmp .done
.noslot:
        mov rdi, [img_ptr]
        mov rsi, r13
        add rsi, 4095
        and rsi, -4096
        call k_free_bytes
        mov rax, -4
        jmp .done
.nowin:
        mov rdi, s_al_nw
        call k_log
        mov dword [rbx + A_USED], 0
        mov rdi, [img_ptr]
        mov rsi, r13
        add rsi, 4095
        and rsi, -4096
        call k_free_bytes
        mov rax, -5
.done:
        pop r15
        pop r14
        pop r13
        pop r12
        pop rbx
        ret

; -----------------------------------------------------------------------------
; app_dispatch: edi=slot, esi=tipo, rdx..r9 = a,b,c,d
; -----------------------------------------------------------------------------
app_dispatch:
        push rbx
        push r12
        mov eax, [cur_slot]               ; 32-bit: cur_slot é dd (não ler 8 bytes
        push rax                          ; e arrastar o dword baixo de img_ptr)
        sub rsp, 48
        mov [rsp], rsi                  ; tipo em +0
        mov [rsp+16], rdx               ; a em +16
        mov [rsp+24], rcx               ; b em +24
        mov [rsp+32], r8
        mov [rsp+40], r9
        mov [cur_slot], edi
        imul rbx, rdi, A_SIZEOF
        lea rax, [app_slots]
        add rbx, rax
        mov r12, [rbx + A_ENTRY]
        test r12, r12
        jz .skip
        mov rdi, [rbx + A_APITBL]
        test rdi, rdi
        jnz .have_tbl
        lea rdi, [api_table]
.have_tbl:
        ; diag: eventos init/tecla despachados (tipo, param, slot)
        cmp qword [rsp], 1
        je .dlog
        cmp qword [rsp], 4
        jne .dgo
.dlog:
        push rdi
        push rsi
        push rbx
        push rax
        mov rdi, s_disp_diag
        call k_log
        mov rdi, [rsp+32]          ; tipo (payload em rsp+0 + 32 dos pushes)
        call k_log_hex
        mov rdi, [rsp+48]          ; param a
        call k_log_hex
        mov edi, [cur_slot]
        call k_log_hex
        pop rax
        pop rbx
        pop rsi
        pop rdi
.dgo:
        ; hardening: entry precisa continuar dentro da imagem do slot —
        ; um heap corrompido/app hostil mata só o app, não o kernel
        mov rax, [rbx + A_IMG]
        test rax, rax
        jz .kill
        mov rdx, [rbx + A_ENTRY]
        cmp rdx, rax
        jb .kill
        mov rcx, [rbx + A_SIZE]
        add rcx, rax
        cmp rdx, rcx
        jae .kill
        mov rsi, rsp
        ; — pilha isolada p/ o app: um app hostil/bugado que estoure a pilha
        ; não corrompe mais a pilha do kernel (0x8F000). Suporta dispatch
        ; aninhado (app chama exec que abre outro app): cada nível tem sua
        ; própria pilha física e seu rsp salvo.
        mov eax, [app_rsp_depth]
        cmp eax, APP_NEST_MAX
        jae .toodeep
        inc dword [app_rsp_depth]
        mov [app_rsp_stack + rax*8], rsp
        mov ecx, eax
        imul ecx, APP_STACK_SZ
        mov rsp, APP_STACK_TOP
        sub rsp, rcx
        inc dword [app_dispatching]   ; contador: dispatch aninhado (exec)
        mov eax, [app_drew_seq]       ; snapshot: desenhos antes do app
        mov [app_drew_snap], eax
        call r12
        dec dword [app_dispatching]
        ; o app desenhou (api_use_win incrementou)? -> danifica a janela:
        ; sem isto o buffer era atualizado mas o compose nunca recompunha
        ; a região na tela — só a criação da janela aparecia (bug da LOJA
        ; / FOX: teclas mudavam o conteúdo e a tela ficava congelada)
        mov eax, [app_drew_seq]
        cmp eax, [app_drew_snap]
        je .nodraw
        mov edi, [cur_slot]
        imul rdi, rdi, A_SIZEOF
        lea rax, [app_slots]
        add rdi, rax
        mov rbx, [rdi + A_WND]
        test rbx, rbx
        jz .nodraw
        call wnd_damage
.nodraw:
        mov eax, [app_rsp_depth]
        dec eax
        mov [app_rsp_depth], eax
        mov rsp, [app_rsp_stack + rax*8]
        jmp .skip
.toodeep:
        mov rdi, s_toodeep
        call k_log
.kill:
        mov edi, [cur_slot]
        mov esi, s_killed
        call app_diag_kill
.skip:
        add rsp, 48
        pop rax
        mov [cur_slot], eax               ; 32-bit: store qword esmagava o dword
        pop r12                           ; baixo de img_ptr (dq vizinho)
        pop rbx
        ret

; app_after_call: ponto de retomada do ISR de exceção — o app hostil foi
; morto; devolve a pilha do kernel e sai como um dispatch normal
app_after_call:
        sti                              ; exc entrou com IF=0 (gate)
        dec dword [app_dispatching]   ; nao zera: pode haver dispatch pai
        mov eax, [app_rsp_depth]
        test eax, eax
        jz .none
        dec eax
        mov [app_rsp_depth], eax
        mov rsp, [app_rsp_stack + rax*8]
.none:
        add rsp, 48
        pop rax
        mov [cur_slot], eax
        pop r12
        pop rbx
        ret

; app_diag_kill: edi=slot, rsi=msg — loga motivo e encerra o app hostil.
; Usa fechamento FORÇADO: nunca despacha EV_QUIT de volta para um app que
; acabou de gerar exceção (recursão kill -> dispatch -> crash -> kill).
app_diag_kill:
        push rdi
        push rsi
        mov rdi, rsi
        call k_log
        pop rsi
        pop rdi
        jmp app_close_force

; app_free_image: edi=slot — libera a imagem pelo REGISTRO DO LAUNCH
; (cópia imutável; A_IMG/A_SIZE em app_slots podem ter sido corrompidos)
app_free_image:
        push rbx
        push r12
        mov r12d, edi
        lea rax, [launch_img]
        mov rdi, [rax + r12*8]
        mov qword [rax + r12*8], 0
        test rdi, rdi
        jz .out
        lea rax, [launch_npg]
        mov esi, [rax + r12*4]
        mov dword [rax + r12*4], 0
        test esi, esi
        jz .out
        mov rsi, rsi
        shl rsi, 12                    ; npages -> bytes
        call k_free_bytes
.out:
        pop r12
        pop rbx
        ret

; app_close_force: edi=slot — encerra sem despachar EV_QUIT (app já morto)
app_close_force:
        push rbx
        push rdi                       ; slot p/ app_free_image
        imul rbx, rdi, A_SIZEOF
        lea rax, [app_slots]
        add rbx, rax                   ; rbx = &app_slots[slot]
        mov rax, [rbx + A_WND]
        test rax, rax
        jz .nownd
        push rbx
        mov rbx, rax
        call wnd_destroy
        pop rbx
.nownd:
        mov dword [rbx + A_USED], 0
        mov qword [rbx + A_WND], 0
        mov qword [rbx + A_ENTRY], 0
        mov qword [rbx + A_IMG], 0
        mov edi, [rsp]                 ; slot (salvo no prólogo)
        call app_free_image
.nofree:
        pop rdi
        pop rbx
        ret

; -----------------------------------------------------------------------------
; wm_menu_refresh: lista os .ce do CEFS no menu Iniciar
; -----------------------------------------------------------------------------
wm_menu_refresh:
        push rbx                       ; rbx = índice destino: k_strcasecmp usa
        xor r9d, r9d                   ; dl internamente e clobberava o antigo
        xor ebx, ebx                   ; índice em edx (menu ficava caótico)
.loop:
        cmp r9d, [ce_count]
        jae .done
        imul rax, r9, 40
        lea r8, [ce_files]
        add r8, rax
        lea rdi, [r8]
        call k_strlen
        cmp rax, 4
        jb .next
        lea rdi, [r8]
        add rdi, rax
        sub rdi, 3
        lea rsi, [s_ext_ce]
        call k_strcasecmp
        test rax, rax
        jz .isapp
        ; reler o comprimento (k_strcasecmp clobber rax) para o teste ".enz"
        lea rdi, [r8]
        call k_strlen
        lea rdi, [r8]
        add rdi, rax
        sub rdi, 4
        lea rsi, [s_ext_enz]
        call k_strcasecmp
        test rax, rax
        jnz .next
.isapp:
        cmp ebx, MENU_APPS_MAX
        jae .done
        ; a LOJA tem item próprio no menu — não duplicar
        lea rdi, [r8]
        lea rsi, [s_menu_loja_name]
        call k_strcasecmp
        test rax, rax
        jz .next
        lea rdi, [menu_names]
        imul rax, rbx, 24
        add rdi, rax
        mov rsi, r8
        mov ecx, 23
.cp:
        mov al, [rsi]
        mov [rdi], al
        test al, al
        jz .cpd
        inc rsi
        inc rdi
        dec ecx
        jnz .cp
.cpd:
        mov byte [rdi], 0
        inc ebx
.next:
        inc r9d
        jmp .loop
.done:
        ; menu não pode ser maior que a tela: com 26 px/item + 3 itens de
        ; sistema, cabem no máximo 12 apps em 480 px de altura. Sem isto o
        ; painel (e o retângulo de dano ao fechar) ultrapassava a tela e o
        ; compose nunca repintava a região — menu "fantasma" eterno.
        cmp ebx, 12
        jbe .cap_ok
        mov ebx, 12
.cap_ok:
        mov [menu_app_count], ebx
        pop rbx
        ret

; -----------------------------------------------------------------------------
; API de aplicativos
; -----------------------------------------------------------------------------
api_rect:                         ; edi=x, esi=y, edx=w, ecx=h, r8d=cor
        call api_use_win
        test rax, rax
        jz .done
        push r14                      ; r14 é do chamador (app guarda APITBL etc.)
        add edi, 1
        add esi, TITLE_H
        ; clipe no conteúdo da janela
        mov r9d, [api_cw]
        sub r9d, edi
        cmp edx, r9d
        jle .w_ok
        mov edx, r9d
.w_ok:
        mov r9d, [api_ch]
        sub r9d, esi
        cmp ecx, r9d
        jle .h_ok
        mov ecx, r9d
.h_ok:
        mov r14d, r8d
        call surf_fill
        pop r14
.done:
        ret

api_use_win:
        ; rax = janela do app atual; prepara gsurf e api_cw/api_ch
        ; preserva os registrados de argumento das api_* (rdi..r11):
        ; o corpo abaixo reescreve rdi/rsi/edx/ecx ao preparar a superfície
        push rdi
        push rsi
        push rdx
        push rcx
        push r8
        push r9
        push r10
        push r11
        push rbx
        mov eax, [cur_slot]
        cmp eax, 0
        jl .none
        cmp eax, MAX_APPS
        jge .none
        imul rbx, rax, A_SIZEOF
        lea rax, [app_slots]
        add rbx, rax
        mov rax, [rbx + A_WND]
        test rax, rax
        jz .none
        mov rbx, rax
        ; hardening: struct coerente com o buffer registrado? um app
        ; bugado/hostil corrompe W_X/Y/W/H/BUF e as APIs de desenho
        ; escreviam fora do buffer (em cima de estruturas do kernel)
        call wnd_sane
        test eax, eax
        jz .none
        mov rdi, [rbx + W_BUF]
        mov esi, [rbx + W_W]
        mov edx, [rbx + W_H]
        mov ecx, [rbx + W_W]
        shl ecx, 2
        call surf_set
        ; limites do conteúdo (em coords da janela)
        mov eax, [rbx + W_W]
        dec eax
        mov [api_cw], eax
        mov eax, [rbx + W_H]
        dec eax
        mov [api_ch], eax
        inc dword [app_drew_seq]          ; o app desenhou nesta passada
        mov rax, rbx
        pop rbx
        pop r11
        pop r10
        pop r9
        pop r8
        pop rcx
        pop rdx
        pop rsi
        pop rdi
        ret
.none:
        xor rax, rax
        pop rbx
        pop r11
        pop r10
        pop r9
        pop r8
        pop rcx
        pop rdx
        pop rsi
        pop rdi
        ret

api_text:                         ; edi=x, esi=y, rdx=str, ecx=len, r8d=cor
        test rdx, rdx               ; str NULL: ignora
        jz .done
        call api_use_win
        test rax, rax
        jz .done
        test ecx, ecx
        jnz .hlen
        push rdi
        push rsi
        push rdx
        push r8
        mov rdi, rdx
        call k_strlen
        mov ecx, eax
        pop r8
        pop rdx
        pop rsi
        pop rdi
.hlen:
        push r13                      ; r13 é do chamador
        push r14                      ; r14 também (surf_text/fonte o usam)
        add edi, 1
        add esi, TITLE_H
        mov r13d, r8d
        call surf_text
        pop r14
        pop r13
.done:
        ret

api_blit:                         ; edi=x, esi=y, edx=w, ecx=h, r8=src, r9d=stride
        call api_use_win
        test rax, rax
        jz .done
        push r12                      ; r12/r14 sao do chamador (surf_blit os usa como args)
        push r14
        add edi, 1
        add esi, TITLE_H
        mov r12, r8
        mov r14d, r9d
        call surf_blit
        pop r14
        pop r12
.done:
        ret

api_title:                        ; rdi=str
        call api_use_win
        test rax, rax
        jz .done
        mov rbx, rax
        xor ecx, ecx
.cp:
        cmp ecx, 31
        jae .cd
        mov al, [rdi + rcx]
        mov [rbx + W_TITLE + rcx], al
        test al, al
        jz .cd
        inc ecx
        jmp .cp
.cd:
        mov byte [rbx + W_TITLE + 31], 0
        mov edi, 1                     ; só o chrome: não apaga o conteúdo
        call wnd_render_chrome
        call wnd_damage
.done:
        ret

api_uptime:
        mov eax, [uptime_ms]
        ret

api_file_open:                    ; rdi=nome -> rax=ptr, rdx=size
        call cefs_find
        cmp rax, -1
        je .no
        call cefs_get
        ret
.no:
        xor rax, rax
        xor edx, edx
        ret

api_files_count:
        mov eax, [ce_count]
        ret

api_file_name:                    ; edi=índice, rsi=buf -> rax=len
        cmp edi, [ce_count]
        jae .no
        imul rax, rdi, 40
        lea rdx, [ce_files]
        add rdx, rax
        xor ecx, ecx
.cp:
        mov al, [rdx + rcx]
        mov [rsi + rcx], al
        test al, al
        jz .cd
        inc ecx
        cmp ecx, 23
        jb .cp
.cd:
        mov byte [rsi + rcx], 0
        mov rax, rcx
        ret
.no:
        xor rax, rax
        ret

api_exec:                         ; rdi=nome -> rax=status
        jmp k_exec

api_conout_read:                  ; rdi=buf, rsi=max -> rax=len
        jmp conout_read

api_rand:
        mov eax, [rand_seed]
        imul eax, eax, 1664525
        add eax, 1013904223
        mov [rand_seed], eax
        ret

api_invalidate:
        call api_use_win
        test rax, rax
        jz .done
        mov rbx, rax
        call wnd_damage
.done:
        ret

api_alloc:                        ; rdi=bytes -> rax=ptr
        ; validação básica de tamanho
        test rdi, rdi
        jz .zero
        cmp rdi, 0x0FFFFFFF         ; >255 MB: recusa (nunca há contiguidade)
        ja .zero
        push rdi
        push rsi
        push rdx
        push rcx
        push r8
        push r9
        push r10
        push r11
        mov r10, rdi                ; bytes pedidos (p/ registro)
        call k_alloc
        test rax, rax
        jz .out
        ; registra a posse no slot atual (pares ptr/bytes por app): o free
        ; usa o tamanho REGISTRADO, nunca o que o app alega em rsi — um
        ; free(ptr, bytes gigante) desmapeava páginas vizinhas do kernel
        ; (shadow/desktop) e matava o sistema (use-after-free em massa).
        mov edx, [cur_slot]
        cmp edx, 0
        jl .out
        cmp edx, MAX_APPS
        jge .out
        imul r8d, edx, API_PTRS*2
        lea r9, [api_ptrs]
        lea r9, [r9 + r8*8]
        xor ecx, ecx
.find:
        cmp ecx, API_PTRS
        jae .out                    ; anel cheio: ptr válido, sem registro
        lea rdx, [rcx + rcx]        ; rdx*8 = i*16 (par ptr/bytes)
        cmp qword [r9 + rdx*8], 0
        je .reg
        inc ecx
        jmp .find
.reg:
        lea rdx, [rcx + rcx]
        mov [r9 + rdx*8], rax
        mov [r9 + rdx*8 + 8], r10
.out:
        pop r11
        pop r10
        pop r9
        pop r8
        pop rcx
        pop rdx
        pop rsi
        pop rdi
        ret
.zero:
        xor eax, eax
        ret

api_free:                         ; rdi=ptr (rsi ignorado: usa o registro)
        ; hardening: um app só libera o que alocou (registro por slot) e
        ; SOMENTE com o tamanho que alocou — o tamanho alegado pelo app em
        ; rsi não é confiável (pen-test t14: free com bytes gigantes)
        test rdi, rdi
        jz .ok                     ; free(NULL): no-op
        mov eax, [cur_slot]
        cmp eax, 0
        jl .go                     ; contexto do kernel: range-check no k_free_n
        cmp eax, MAX_APPS
        jge .rej
        imul r8d, eax, API_PTRS*2
        lea r9, [api_ptrs]
        lea r9, [r9 + r8*8]
        xor ecx, ecx
.find:
        cmp ecx, API_PTRS
        jae .rej                   ; não é nosso: recusa
        lea rdx, [rcx + rcx]       ; rdx*8 = i*16 (par ptr/bytes)
        cmp [r9 + rdx*8], rdi
        je .found
        inc ecx
        jmp .find
.found:
        mov rsi, [r9 + rdx*8 + 8]  ; tamanho REGISTRADO no alloc
        mov qword [r9 + rdx*8], 0  ; remove do registro (anti double-free)
.go:
        jmp k_free_bytes
.rej:
.ok:
        ret

api_sysinfo:                      ; rdi=buf (preenche 128 bytes)
        push rbx
        push r12
        mov rbx, rdi
        ; marca da CPU (49 bytes em +0)
        lea rsi, [cpu_brand]
        lea rdi, [rbx + 0]
        mov ecx, 48
.cp1:
        mov al, [rsi]
        mov [rdi], al
        inc rsi
        inc rdi
        dec ecx
        jnz .cp1
        mov byte [rbx + 48], 0
        ; núcleos, ram
        mov eax, [cpu_cores]
        mov [rbx + 52], eax
        mov rax, [ram_total]
        shr rax, 20
        mov [rbx + 56], eax
        ; vídeo
        mov eax, [screen_w]
        mov [rbx + 60], eax
        mov eax, [screen_h]
        mov [rbx + 64], eax
        mov eax, [boot_params + BP_BPP]
        mov [rbx + 68], eax
        mov eax, [boot_params + BP_LFB]
        mov [rbx + 72], eax
        movzx eax, word [boot_params + 0x34]
        mov [rbx + 76], eax
        ; páginas 1GB? WC?
        mov eax, [feat_edx81]
        shr eax, 26
        and eax, 1
        mov [rbx + 80], eax
        mov eax, [lfb_wc_on]
        mov [rbx + 84], eax
        ; recursos
        mov eax, [feat_edx1]
        mov [rbx + 88], eax
        mov eax, [feat_ecx1]
        mov [rbx + 92], eax
        mov eax, [feat_edx81]
        mov [rbx + 96], eax
        ; uptime
        mov eax, [uptime_ms]
        mov [rbx + 100], eax
        ; heap
        call k_free_pages_count
        mov [rbx + 104], eax
        mov rax, [heap_pages]
        mov [rbx + 108], eax
        mov eax, [wnd_count]
        mov [rbx + 112], eax
        mov eax, [ce_count]
        mov [rbx + 116], eax
        mov rax, [heap_top]
        sub rax, HEAP_START
        shr rax, 20
        mov [rbx + 120], eax
        pop r12
        pop rbx
        ret

api_time:                         ; rdi=buf (20 bytes)
        lea rsi, [clock_str]
        mov ecx, 19
.cp:
        mov al, [rsi]
        mov [rdi], al
        inc rsi
        inc rdi
        dec ecx
        jnz .cp
        mov byte [rdi], 0
        ret

api_exit:
        push rbx
        mov eax, [cur_slot]
        mov [tmp_slot], eax
        call api_use_win
        test rax, rax
        jz .noclose
        mov rbx, rax
        mov edi, [tmp_slot]
        mov esi, EV_QUIT
        xor edx, edx
        xor ecx, ecx
        xor r8d, r8d
        xor r9d, r9d
        call app_dispatch
        call wnd_destroy
.noclose:
        movsxd rax, dword [tmp_slot]
        imul rax, rax, A_SIZEOF
        lea rcx, [app_slots]
        add rax, rcx
        mov dword [rax + A_USED], 0
        mov qword [rax + A_WND], 0
        mov qword [rax + A_ENTRY], 0
        mov rdi, [rax + A_APITBL]
        test rdi, rdi
        jz .noapitbl
        ; ptr precisa estar no heap (a tabela estática do kernel NÃO é
        ; liberada; um valor forjado liberava páginas vivas do kernel)
        cmp rdi, HEAP_START
        jb .noapitbl
        mov rsi, HEAP_START + SWAP_SPAN
        cmp rdi, rsi
        jae .noapitbl
        mov esi, (K_EXPORTS_N + 1) * 8     ; tamanho FIXO do alloc (o
        call k_free_bytes                  ; A_APITBL_N é corrompível)
        ; k_free_bytes CLOBBA rax (retorna o índice da última página
        ; liberada) — o zero abaixo ia pra um endereço qualquer da
        ; memória baixa. Recalcula o slot.
        movsxd rax, dword [tmp_slot]
        imul rax, rax, A_SIZEOF
        lea rcx, [app_slots]
        add rax, rcx
        mov qword [rax + A_APITBL], 0
.noapitbl:
        mov qword [rax + A_IMG], 0
        mov edi, [tmp_slot]
        call app_free_image            ; registro imutável do launch
.nofree:
        pop rbx
        ret

; ------------------------- renderização (gfx2) -------------------------------
api_px:                           ; edi=x, esi=y, edx=cor RGB
        call api_use_win
        test rax, rax
        jz .d
        add edi, 1
        add esi, TITLE_H
        cmp edi, 0
        jl .d
        cmp esi, 0
        jl .d
        cmp edi, [api_cw]
        jge .d
        cmp esi, [api_ch]
        jge .d
        or edx, 0xFF000000
        call g2_blend_px
.d:
        ret

api_line:                         ; edi=x0, esi=y0, edx=x1, ecx=y1, r8d=cor
        call api_use_win
        test rax, rax
        jz .d
        add edi, 1
        add esi, TITLE_H
        add edx, 1
        add ecx, TITLE_H
        mov r9d, 0                ; (clip interno nas primitivas)
        call g2_wu_line
.d:
        ret

api_grad:                         ; edi=x, esi=y, edx=w, ecx=h, r8d=c0, r9d=c1
        call api_use_win
        test rax, rax
        jz .d
        push r14                     ; g2_grad usa r14/r15 (do chamador)
        push r15
        add edi, 1
        add esi, TITLE_H
        call g2_grad
        pop r15
        pop r14
.d:
        ret

api_round:                        ; edi=x, esi=y, edx=w, ecx=h, r8d=raio, r9d=cor
        call api_use_win
        test rax, rax
        jz .d
        push r14                     ; g2_round_blend usa r14/r15
        push r15
        add edi, 1
        add esi, TITLE_H
        or r9d, 0xFF000000
        call g2_round_blend
        pop r15
        pop r14
.d:
        ret

api_blend:                        ; edi=x, esi=y, edx=w, ecx=h, r8=src ARGB, r9d=passo
        test r8, r8                 ; src NULL: ignora (hardening)
        jz .d
        call api_use_win
        test rax, rax
        jz .d
        add edi, 1
        add esi, TITLE_H
        call g2_win_blit
.d:
        ret

; ------------------------- ENZFS ---------------------------------------------
api_fs_open:                      ; rdi=caminho -> rax=ino ou -1
        jmp e_path

api_fs_list:                      ; edi=ino, esi=índice, rdx=buf -> tipo/0/-1
        jmp e_list

api_fs_read:                      ; edi=ino, rsi=dst, rdx=max -> bytes
        push rdx
        xor rdx, rdx
        mov rcx, [rsp]             ; restante = max (e_read espera rcx)
        call e_read
        pop rdx
        cmp rax, rdx
        jbe .ok
        mov rax, rdx
.ok:
        ret

api_fs_write:                     ; edi=ino, rsi=origem, rdx=len -> bytes/-1
        push rdx
        xor rdx, rdx
        call e_write
        pop rdx
        ret

api_fs_creat:                     ; rdi=caminho -> rax=ino novo ou -1
        mov esi, 1
        jmp e_creat

api_fs_mkdir:                     ; rdi=caminho -> rax=ino ou -1
        mov esi, 2
        jmp e_creat

api_fs_unlink:                    ; rdi=caminho -> rax=0/-1
        jmp e_unlink

api_fstype:                       ; edi=ino -> eax=flags (1=arq, 2=dir) ou 0
        call e_inode
        test rax, rax
        jz .bad
        mov eax, [rax]
        ret
.bad:   xor eax, eax
        ret

; ------------------------- swap / tempo / rede -------------------------------
api_swap_info:                    ; rdi=buf (8 dwords)
        push rbx
        push r12
        mov rbx, rdi
        mov eax, [sw_armed]
        mov [rbx], eax
        mov eax, [sw_out_ctr]
        mov [rbx+4], eax
        mov eax, [sw_in_ctr]
        mov [rbx+8], eax
        mov eax, [sw_fault_ctr]
        mov [rbx+12], eax
        ; varre os estados
        xor ecx, ecx
        xor r8d, r8d              ; em uso
        xor r9d, r9d              ; removidas
.scan:
        cmp ecx, SW_NPAGES
        jae .scan_done
        cmp byte [sw_state + rcx], 1
        jne .n1
        inc r8d
        jmp .nx
.n1:
        cmp byte [sw_state + rcx], 2
        jne .nx
        inc r9d
.nx:
        inc ecx
        jmp .scan
.scan_done:
        mov [rbx+16], r8d
        mov [rbx+20], r9d
        mov eax, [sw_slots]
        mov [rbx+24], eax
        mov dword [rbx+28], SW_NPAGES
        pop r12
        pop rbx
        ret

api_swap_force:                   ; edi=n páginas -> rax=removidas
        push rbx
        xor ebx, ebx
.l:
        cmp ebx, edi
        jae .done
        call sw_page_out
        test eax, eax
        jz .done
        inc ebx
        jmp .l
.done:
        mov eax, ebx
        pop rbx
        ret

api_hpet_ns:                      ; rdi=ponteiro u64
        push r12
        mov r12, rdi
        call hpet_ns
        mov [r12], rax
        pop r12
        ret

api_net_get:                      ; rdi=url, rsi=dst, rdx=max -> bytes/erro
        jmp http_get

api_tone:                         ; edi=freq, esi=ms
        jmp k_hda_tone

api_beep:                         ; edi=freq, esi=ms
        jmp k_beep

api_self:
        mov eax, [cur_slot]
        ret

section .kdata
cefs_base: dq 0
cefs_data: dq 0
s_al_bi: db "[app] import nao resolvido: ", 0
ce_count:  dd 0
s_menu_loja_name: db "LOJA.ENZ", 0
cur_slot:  dd -1
APP_STACK_TOP equ 0x8E000                  ; topo da pilha de apps (nível 0)
APP_STACK_SZ  equ 0x2000                   ; 8 KB por nível de aninhamento
APP_NEST_MAX  equ 4                        ; app -> exec -> app -> exec
                                             ; (níveis até 0x86000; emergência abaixo)
app_rsp_depth:  dd 0
app_rsp_stack:  times APP_NEST_MAX dq 0
app_dispatching: dd 0                      ; >0 = dentro de call r12 (excecao = kill do app)
app_drew_seq:  dd 0                       ; contador de draws (api_use_win)
app_drew_snap: dd 0                       ; valor no início do dispatch

align 8
; registro imutável de launch: (img, npages) por slot — usado no
; encerramento; app_slots pode ser corrompido pelo próprio app
launch_img:  times MAX_APPS dq 0
launch_npg:  times MAX_APPS dd 0
s_toodeep: db "[app] aninhamento demais: dispatch negado", 10, 0
s_killed:  db "[app] entry corrompida: app encerrado por seguranca", 10, 0
s_app_crash: db "[app] excecao no app: encerrado por seguranca (kernel intacto)", 10, 0
img_ptr:   dq 0
tmp_slot:  dd 0
api_cw:    dd 0
api_ch:    dd 0
rand_seed: dd 0x5A17C0DE
lfb_wc_on: dd 0

app_slots: times MAX_APPS * A_SIZEOF db 0

s_cefs_bad: db "CEFS: assinatura invalida", 0
s_al_nf:  db "[app] nao achado: ", 0
s_al_bc:  db "[app] formato invalido: ", 0
s_al_nm:  db "[app] sem memoria", 10, 0
s_al_nw:  db "[app] janela nao criada", 10, 0
s_al_be: db "[app] entry fora da imagem: ", 0
s_disp_diag: db "[wm] disp tipo/param/slot:", 0
s_zero: db "0", 0
s_ext_ce:   db ".CE", 0
s_ext_enz: db ".enz", 0
tmp_w:    dd 480
tmp_h:    dd 320
tmp_wnd:  dq 0

align 8
api_table:
        dq 0x0000000150414543          ; "CEAP" + versão 1
        dq api_rect
        dq api_text
        dq api_blit
        dq api_title
        dq api_uptime
        dq api_file_open
        dq api_files_count
        dq api_file_name
        dq api_exec
        dq api_conout_read
        dq api_rand
        dq api_invalidate
        dq api_alloc
        dq api_free
        dq api_sysinfo
        dq api_time
        dq api_exit
        dq api_beep
        dq api_self
        dq api_px
        dq api_line
        dq api_grad
        dq api_round
        dq api_blend
        dq api_fs_open
        dq api_fs_list
        dq api_fs_read
        dq api_fs_write
        dq api_fs_creat
        dq api_fs_mkdir
        dq api_fs_unlink
        dq api_net_get
        dq api_swap_info
        dq api_swap_force
        dq api_hpet_ns
        dq api_tone

; ---- tabela de exportações por nome (formato .ENZ) ----
align 8
k_exports:
        dq n_rect,    api_rect
        dq n_text,    api_text
        dq n_blit,    api_blit
        dq n_title,   api_title
        dq n_uptime,  api_uptime
        dq n_fopen,   api_file_open
        dq n_fcount,  api_files_count
        dq n_fname,   api_file_name
        dq n_exec,    api_exec
        dq n_conout,  api_conout_read
        dq n_rand,    api_rand
        dq n_inval,   api_invalidate
        dq n_alloc,   api_alloc
        dq n_free,    api_free
        dq n_sysinfo, api_sysinfo
        dq n_time,    api_time
        dq n_exit,    api_exit
        dq n_beep,    api_beep
        dq n_self,    api_self
        dq n_px,      api_px
        dq n_line,    api_line
        dq n_grad,    api_grad
        dq n_round,   api_round
        dq n_blend,   api_blend
        dq n_fsopen,  api_fs_open
        dq n_fslist,  api_fs_list
        dq n_fsread,  api_fs_read
        dq n_fswrite, api_fs_write
        dq n_fscreat, api_fs_creat
        dq n_fsmkdir, api_fs_mkdir
        dq n_fsunlink, api_fs_unlink
        dq n_netget,  api_net_get
        dq n_swinfo,  api_swap_info
        dq n_swforce, api_swap_force
        dq n_hpet,    api_hpet_ns
        dq n_tone,    api_tone
        dq n_fstype,  api_fstype
        dq 0

n_rect:   db "rect", 0
n_text:   db "text", 0
n_blit:   db "blit", 0
n_title:  db "title", 0
n_uptime: db "uptime", 0
n_fopen:  db "file_open", 0
n_fcount: db "files_count", 0
n_fname:  db "file_name", 0
n_exec:   db "exec", 0
n_conout: db "conout_read", 0
n_rand:   db "rand", 0
n_inval:  db "invalidate", 0
n_alloc:  db "alloc", 0
n_free:   db "free", 0
n_sysinfo: db "sysinfo", 0
n_time:   db "time", 0
n_exit:   db "exit", 0
n_beep:   db "beep", 0
n_self:   db "self", 0
n_px:     db "px", 0
n_line:   db "line", 0
n_grad:   db "grad", 0
n_round:  db "round", 0
n_blend:  db "blend", 0
n_fsopen: db "fs_open", 0
n_fslist: db "fs_list", 0
n_fsread: db "fs_read", 0
n_fswrite: db "fs_write", 0
n_fscreat: db "fs_creat", 0
n_fsmkdir: db "fs_mkdir", 0
n_fsunlink: db "fs_unlink", 0
n_netget: db "net_get", 0
n_swinfo: db "swap_info", 0
n_swforce: db "swap_force", 0
n_hpet:   db "hpet_ns", 0
n_tone:   db "tone", 0
n_fstype: db "fstype", 0

; registro de posse dos api_alloc por app (hardening anti free-inválido)
api_ptrs: times MAX_APPS*API_PTRS*2 dq 0   ; pares (ptr, bytes) por app

%endif
