; =============================================================================
;  EnzoOS — apps/snake.asm: SNAKE.ENZ — jogo da cobrinha
;
;  Setas ou WASD movem, comer cresce, bater na parede ou em si = fim.
;  ENTER reinicia. Beep ao comer/morrer. Acelera conforme o placar.
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_KEY     4
%define API_INVAL   12
%define API_RAND    11
%define API_BEEP    18

%define GW      24                   ; grade 24 x 18, célula de 12 px
%define GH      18
%define CELL    12
%define GX      8
%define GY      34
%define COL_BG      0x0B1220
%define COL_GRID    0x1A2C4A
%define COL_BODY    0x10A372
%define COL_HEAD    0x7BE8B0
%define COL_FOOD    0xE05555
%define COL_TXT     0xF2F5FA
%define COL_DIM     0x66809E

; direções: 0=direita 1=baixo 2=esquerda 3=cima
app_entry:
        push rbx
        push rbp
        push r12
        push r13
        push r14
        push r15
        mov r12, rdi                    ; APITBL
        mov r13, rsi                    ; evento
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

; ---- eventos -------------------------------------------------------------
ev_init:
        mov eax, [r13+16]
        mov [tw_], eax
        mov eax, [r13+24]
        mov [th_], eax
        call game_reset
        ; título da janela
        lea rdx, [s_title]
        mov rax, [r12 + 8*API_TITLE]
        call rax
        jmp epilogue

ev_paint:
        call render
        jmp epilogue

ev_key:
        mov eax, [r13+16]
        cmp eax, 0x86                   ; cima
        je .up
        cmp eax, 0x87                   ; baixo
        je .down
        cmp eax, 0x88                   ; esquerda
        je .left
        cmp eax, 0x89                   ; direita
        je .right
        cmp eax, 'w'
        je .up
        cmp eax, 's'
        je .down
        cmp eax, 'a'
        je .left
        cmp eax, 'd'
        je .right
        cmp eax, 13                     ; ENTER reinicia
        jne .done
        call game_reset
        call render
        jmp .done2
.up:    mov edi, 3
        jmp .setdir
.down:  mov edi, 1
        jmp .setdir
.left:  mov edi, 2
        jmp .setdir
.right: mov edi, 0
.setdir:
        ; não pode inverter 180 graus
        mov ecx, [dir]
        mov edx, ecx
        add edx, 2
        and edx, 3
        cmp edi, edx
        je .done
        mov [dir], edi
.done:
        jmp epilogue
.done2:
        jmp epilogue

ev_tick:
        cmp dword [alive], 0
        je .no
        inc dword [subtick]
        mov eax, [speed]
        cmp dword [subtick], eax
        jb .no
        mov dword [subtick], 0
        call game_step
.no:
        call render
        jmp epilogue

; ---- lógica ----------------------------------------------------------------
game_reset:
        ; cobra inicial: 4 células no meio, indo para a direita
        mov dword [len], 4
        mov dword [dir], 0
        mov dword [pdir], 0
        mov dword [score], 0
        mov dword [subtick], 0
        mov dword [speed], 4            ; move a cada 4 ticks (200 ms)
        mov dword [alive], 1
        lea r14, [body]
        mov eax, 9 + 9*32               ; cabeça em (9,9) — pos = y*32+x
        mov [r14], eax
        mov dword [r14+4], 8 + 9*32
        mov dword [r14+8], 7 + 9*32
        mov dword [r14+12], 6 + 9*32
        call spawn_food
        ret

spawn_food:
        ; sorteia célula livre
        xor r15d, r15d
.try:
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 31
        cmp eax, GH
        jae .try
        imul eax, eax, 32
        mov ecx, eax                    ; ecx = y*32
        mov rax, [r12 + 8*API_RAND]
        call rax
        and eax, 31
        cmp eax, GW
        jae .try
        add eax, ecx                    ; eax = pos
        ; ocupada?
        lea r14, [body]
        xor ecx, ecx
.chk:
        cmp ecx, [len]
        jae .free
        cmp [r14 + rcx*4], eax
        je .try
        inc ecx
        jmp .chk
.free:
        mov [food], eax
        inc r15d
        ret

game_step:
        ; nova cabeça a partir da antiga
        mov eax, [body]
        mov ecx, [dir]
        cmp ecx, 0
        je .r
        cmp ecx, 1
        je .d
        cmp ecx, 2
        je .l
        dec eax                         ; cima
        jmp .chk
.r:     inc eax
        jmp .chk
.d:     add eax, 32
        jmp .chk
.l:     dec eax
.chk:
        ; x = pos & 31, y = pos >> 5
        mov edx, eax
        and edx, 31
        mov r8d, eax
        shr r8d, 5
        cmp edx, GW                     ; parede?
        jae .die
        cmp r8d, GH
        jae .die
        ; colisão com o corpo?
        lea r14, [body]
        xor ecx, ecx
.self:
        cmp ecx, [len]
        jae .ok
        cmp [r14 + rcx*4], eax
        je .die
        inc ecx
        jmp .self
.ok:
        ; desloca corpo (da cauda pra cabeça)
        mov ecx, [len]
        dec ecx
.sh:
        test ecx, ecx
        js .shd
        mov edx, [r14 + rcx*4 - 4]
        mov [r14 + rcx*4], edx
        dec ecx
        jmp .sh
.shd:
        mov [r14], eax
        ; comeu?
        cmp eax, [food]
        jne .nom
        inc dword [len]
        inc dword [score]
        ; acelera: mínimo 2 ticks por passo
        cmp dword [score], 5
        jb .sp
        cmp dword [speed], 3
        jbe .sp2
        mov dword [speed], 3
.sp2:
        cmp dword [score], 12
        jb .sp
        cmp dword [speed], 2
        jb .sp
        mov dword [speed], 2
.sp:
        call spawn_food
        ; beep agudo
        mov edi, 880
        mov esi, 30
        mov rax, [r12 + 8*API_BEEP]
        call rax
        ret
.nom:
        ret
.die:
        mov dword [alive], 0
        mov edi, 180
        mov esi, 250
        mov rax, [r12 + 8*API_BEEP]
        call rax
        ret

; ---- render ----------------------------------------------------------------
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
        ; moldura da grade
        mov edi, GX-2
        mov esi, GY-2
        mov edx, GW*CELL+4
        mov ecx, GH*CELL+4
        mov r8d, COL_GRID
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; área interna
        mov edi, GX
        mov esi, GY
        mov edx, GW*CELL
        mov ecx, GH*CELL
        mov r8d, 0x0D1526
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; placar
        lea rdi, [s_score]
        mov esi, 8
        lea rdx, [s_score]
        call draw_label
        lea rdi, [numbuf]
        mov eax, [score]
        call utoa
        mov edi, 200
        mov esi, 8
        lea rdx, [numbuf]
        xor ecx, ecx
        mov r8d, COL_HEAD
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ; comida
        mov eax, [food]
        mov edx, eax
        and edx, 31
        shl edx, 12
        add edx, GX+1                   ; não: célula 12 px — x*12+GX
        ; (refaz: x*12)
        mov eax, [food]
        mov ecx, eax
        and ecx, 31
        imul ecx, ecx, CELL
        add ecx, GX
        mov r9d, eax
        shr r9d, 5
        imul r9d, r9d, CELL
        add r9d, GY
        mov edi, ecx
        add edi, 2
        mov esi, r9d
        add esi, 2
        mov edx, CELL-4
        mov ecx, CELL-4
        mov r8d, COL_FOOD
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; corpo
        lea rbx, [body]
        xor r14d, r14d
.bod:
        cmp r14d, [len]
        jae .bodd
        mov eax, [rbx + r14*4]
        mov ecx, eax
        and ecx, 31
        imul ecx, ecx, CELL
        add ecx, GX
        mov r9d, eax
        shr r9d, 5
        imul r9d, r9d, CELL
        add r9d, GY
        mov edi, ecx
        add edi, 1
        mov esi, r9d
        add esi, 1
        mov edx, CELL-2
        mov ecx, CELL-2
        mov r8d, COL_BODY
        test r14d, r14d
        jnz .noth
        mov r8d, COL_HEAD               ; cabeça
.noth:
        mov rax, [r12 + 8*API_RECT]
        call rax
        inc r14d
        jmp .bod
.bodd:
        ; fim de jogo
        cmp dword [alive], 0
        jne .go
        mov edi, GX+8
        mov esi, GY+70
        lea rdx, [s_over]
        mov ecx, 12
        mov r8d, COL_FOOD
        mov rax, [r12 + 8*API_TEXT]
        call rax
        mov edi, GX+8
        mov esi, GY+92
        lea rdx, [s_restart]
        mov ecx, 18
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
.go:
        pop rbx
        ret

draw_label:                         ; edi=x esi=y rdx=str
        push rdi
        push rsi
        push rdx
        mov rdi, rdx
        call slen
        mov ecx, eax
        pop rdx
        pop rsi
        pop rdi
        mov r8d, COL_TXT
        mov rax, [r12 + 8*API_TEXT]
        jmp rax

slen:
        xor eax, eax
.l:
        cmp byte [rdi + rax], 0
        je .d
        inc eax
        cmp eax, 40
        jb .l
.d:
        ret

utoa:                               ; eax=n, rdi=buf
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
s_title:   db "Snake", 0
s_score:   db "Pontos:", 0
s_over:    db "FIM DE JOGO!", 0
s_restart: db "ENTER joga de novo", 0

tw_:   dd 320
th_:   dd 260
len:   dd 4
dir:   dd 0
score: dd 0
food:  dd 0
subtick: dd 0
speed: dd 4
alive: dd 1
pdir:  dd 0

align 16
body:  times 256 dd 0
numbuf: times 32 db 0

image_end:
