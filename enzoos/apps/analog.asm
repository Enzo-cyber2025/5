; =============================================================================
;  EnzoOS — apps/analog.asm: ANALOG.ENZ — relógio analógico + digital
;
;  Ponteiros desenhados com line() sobre tabela trigonométrica de 1 grau.
;  O ponteiro de segundos varre suavemente (fase via uptime_ms).
; =============================================================================
BITS 64
org 0
default rel

%define API_RECT    1
%define API_TEXT    2
%define API_TITLE   4
%define API_UPTIME  5
%define API_TIME    16
%define API_INVAL   12
%define API_LINE    21

%define CX      130                  ; centro do mostrador
%define CY      126
%define R       84                   ; raio do mostrador

%define COL_BG     0x0B1220
%define COL_FACE   0x111B31
%define COL_RING   0x3D5A8F
%define COL_MARK   0x8FA8CC
%define COL_HOUR   0xF2F5FA
%define COL_MIN    0x56C8D8
%define COL_SEC    0xE05555
%define COL_TXT    0xF2F5FA
%define COL_DIM    0x66809E

; timebuf: "DD/MM/AAAA HH:MM:SS" + NUL (20 bytes)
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
        mov dword [last_ss], -1
        jmp epilogue

ev_paint:
        call read_time
        call render
        jmp epilogue

ev_tick:
        call read_time
        call render
        jmp epilogue

; ---- lê a hora: preenche hh/mm/ss e a fase sub-segundo ----------------------
read_time:
        lea rdi, [timebuf]
        mov rax, [r12 + 8*API_TIME]
        call rax
        ; formato do kernel: "DD/MM/AA HH:MM:SS" (17 chars)
        ; HH em 9..10, MM em 12..13, SS em 15..16
        lea r14, [timebuf]
        movzx eax, byte [r14+9]
        sub eax, '0'
        imul eax, eax, 10
        movzx ecx, byte [r14+10]
        sub ecx, '0'
        add eax, ecx
        mov [hh], eax
        movzx eax, byte [r14+12]
        sub eax, '0'
        imul eax, eax, 10
        movzx ecx, byte [r14+13]
        sub ecx, '0'
        add eax, ecx
        mov [mm], eax
        movzx eax, byte [r14+15]
        sub eax, '0'
        imul eax, eax, 10
        movzx ecx, byte [r14+16]
        sub ecx, '0'
        add eax, ecx
        mov [ss_], eax
        ; fase: se o segundo mudou, zera o cronômetro local
        cmp eax, [last_ss]
        je .same
        mov [last_ss], eax
        mov rax, [r12 + 8*API_UPTIME]
        call rax
        mov [t0], eax
.same:
        ; phase = (uptime - t0) / 100 em 0..9
        mov rax, [r12 + 8*API_UPTIME]
        call rax
        sub eax, [t0]
        cmp eax, 1000
        jb .p
        mov eax, 999
.p:
        xor edx, edx
        mov ecx, 100
        div ecx                        ; 0..9
        mov [phase], eax
        ret

; ---- render ------------------------------------------------------------------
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
        ; mostrador
        mov edi, CX - R - 3
        mov esi, CY - R - 3
        mov edx, 2*R + 6
        mov ecx, 2*R + 6
        mov r8d, COL_RING
        mov rax, [r12 + 8*API_RECT]
        call rax
        mov edi, CX - R
        mov esi, CY - R
        mov edx, 2*R
        mov ecx, 2*R
        mov r8d, COL_FACE
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; aro circular: 72 segmentos de 5 graus
        xor ebx, ebx
.ring:
        cmp ebx, 72
        jae .ringd
        mov r14d, ebx
        imul r14d, r14d, 5
        mov edi, r14d
        mov esi, R
        call pt
        mov r15d, eax
        mov ebp, ecx
        mov edi, r14d
        add edi, 5
        mov esi, R
        call pt
        mov edi, r15d
        mov esi, ebp
        mov edx, eax
        mov ecx, ecx
        mov r8d, 0x24406E
        mov rax, [r12 + 8*API_LINE]
        call rax
        inc ebx
        jmp .ring
.ringd:
        ; marcas das horas (12 traços)
        xor ebx, ebx
.marks:
        cmp ebx, 12
        jae .marksd
        mov r14d, ebx
        imul r14d, r14d, 30
        mov edi, r14d
        mov esi, R-12
        call pt
        mov r15d, eax
        mov ebp, ecx
        mov edi, r14d
        mov esi, R-3
        call pt
        mov edi, r15d
        mov esi, ebp
        mov edx, eax
        mov r8d, COL_MARK
        mov rax, [r12 + 8*API_LINE]
        call rax
        inc ebx
        jmp .marks
.marksd:
        ; ponteiro das horas: ang = (h%12)*30 + m/2, len = 44
        mov eax, [hh]
        xor edx, edx
        mov ecx, 12
        div ecx
        imul eax, eax, 30
        mov r14d, eax
        mov eax, [mm]
        shr eax, 1
        add r14d, eax
        mov edi, r14d
        mov esi, 44
        call pt
        mov edi, CX
        mov esi, CY
        mov edx, eax
        mov r8d, COL_HOUR
        mov rax, [r12 + 8*API_LINE]
        call rax
        ; ponteiro dos minutos: ang = m*6, len = 66
        mov eax, [mm]
        imul eax, eax, 6
        mov edi, eax
        mov esi, 66
        call pt
        mov edi, CX
        mov esi, CY
        mov edx, eax
        mov r8d, COL_MIN
        mov rax, [r12 + 8*API_LINE]
        call rax
        ; ponteiro dos segundos: ang = s*6 + phase (varredura suave), len=74
        mov eax, [ss_]
        imul eax, eax, 6
        mov r14d, eax
        ; fase 0..9 vira fração: ang = s*6 + phase (aprox. 1 casa)
        mov eax, [phase]
        add r14d, eax
        mov edi, r14d
        mov esi, 74
        call pt
        mov edi, CX
        mov esi, CY
        mov edx, eax
        mov r8d, COL_SEC
        mov rax, [r12 + 8*API_LINE]
        call rax
        ; centro
        mov edi, CX-2
        mov esi, CY-2
        mov edx, 4
        mov ecx, 4
        mov r8d, COL_HOUR
        mov rax, [r12 + 8*API_RECT]
        call rax
        ; hora digital (HH:MM:SS em 9..16)
        mov edi, 12
        mov esi, 226
        lea rdx, [timebuf+9]
        mov ecx, 8
        mov r8d, COL_TXT
        mov rax, [r12 + 8*API_TEXT]
        call rax
        ; data (DD/MM/AA em 0..7)
        mov edi, 12
        mov esi, 244
        lea rdx, [timebuf]
        mov ecx, 8
        mov r8d, COL_DIM
        mov rax, [r12 + 8*API_TEXT]
        call rax
        pop rbx
        ret

; pt(edi=grau 0..359, esi=raio) -> eax=x, ecx=y (relativos a CX,CY)
pt:
        push rsi
        push rdx
        push rdi
        mov r10d, edi
        cmp r10d, 360
        jb .a1
        sub r10d, 360
.a1:
        lea r11, [cos_tab]
        movsx eax, word [r11 + r10*2]
        imul eax, esi
        cdq
        mov r10d, 10000
        idiv r10d
        add eax, CX                    ; x
        mov r8d, eax
        pop rdi
        pop rdx
        pop rsi
        mov r10d, edi
        cmp r10d, 360
        jb .a2
        sub r10d, 360
.a2:
        lea r11, [sin_tab]
        movsx eax, word [r11 + r10*2]
        imul eax, esi
        cdq
        mov r10d, 10000
        idiv r10d
        add eax, CY                    ; y
        mov ecx, eax
        mov eax, r8d
        ret

; ---- dados -----------------------------------------------------------------
s_title: db "Relogio Analogico", 0

tw_:     dd 260
th_:     dd 270
hh:      dd 0
mm:      dd 0
ss_:     dd 0
phase:   dd 0
last_ss: dd -1
t0:      dd 0

align 16
timebuf: times 24 db 0

%include "trig_tab.inc"

image_end:
