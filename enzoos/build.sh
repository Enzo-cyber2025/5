#!/bin/bash
# =============================================================================
#  EnzoOS — build.sh: monta tudo (kernel, apps, demos, ISO)
#  Requer: nasm (>=2.15) e python3 no PATH.
# =============================================================================
set -e
cd "$(dirname "$0")"
mkdir -p obj release

echo "== EnzoOS: build =="

# ---- ativos gerados (fonte, mapa de teclado, cursor, logotipo, ícones) ----
python3 tools/gengfx.py
python3 tools/genplasma.py

# ---- boot ----
nasm -f bin -o obj/mbr.bin    boot/mbr.asm
nasm -f bin -o obj/stage1.bin boot/stage1.asm

# ---- kernel ----
nasm -f bin -I kernel/ -o obj/kernel.bin kernel/kernel.asm
# trunca os zeros finais (bss do kernel no fim do .kdata) — a janela de
# carga do stage1 (64..640 KB) limita a imagem de boot em ~576 KB
python3 - <<'TRUNC'
d = open('obj/kernel.bin','rb').read()
i = len(d)
while i > 0 and d[i-1] == 0:
    i -= 1
i = (i + 15) & ~15
if i < len(d):
    open('obj/kernel.bin','wb').write(d[:i])
print("mkkernel: obj/kernel.bin %d -> %d bytes (bss truncado)" % (len(d), min(i, len(d))))
TRUNC

# ---- aplicativos: fonte .ce (retrocompat) + formato único .ENZ ----
nasm -f bin -I apps/ -o obj/TERMINAL.ce apps/terminal.asm
nasm -f bin -I apps/ -o obj/INFO.ce     apps/info.asm
nasm -f bin -I apps/ -o obj/PAINT.ce    apps/paint.asm
nasm -f bin -I apps/ -o obj/CALC.ce     apps/calc.asm
nasm -f bin -I apps/ -o obj/NOTAS.ce    apps/notas.asm
nasm -f bin -I apps/ -o obj/PLASMA.ce   apps/plasma.asm

python3 tools/mkenz.py obj/TERMINAL.ce obj/TERMINAL.ENZ
python3 tools/mkenz.py obj/INFO.ce     obj/INFO.ENZ
python3 tools/mkenz.py obj/PAINT.ce    obj/PAINT.ENZ
python3 tools/mkenz.py obj/CALC.ce     obj/CALC.ENZ
python3 tools/mkenz.py obj/NOTAS.ce    obj/NOTAS.ENZ
python3 tools/mkenz.py obj/PLASMA.ce   obj/PLASMA.ENZ

# ---- apps novos: .ENZ cru (org 0, sem cabeçalho .ce) ----
nasm -f bin -I apps/ -o obj/files.bin  apps/files.asm
nasm -f bin -I apps/ -o obj/fox.bin    apps/fox.asm
nasm -f bin -I apps/ -o obj/sysmon.bin apps/sysmon.asm
nasm -f bin -I apps/ -o obj/loja.bin   apps/loja.asm
python3 tools/mkenz.py obj/files.bin  obj/FILES.ENZ  --name Files  --w 460 --h 380 --icon 0x7FD8FF
python3 tools/mkenz.py obj/fox.bin    obj/FOX.ENZ    --name EnzoFox --w 560 --h 440 --icon 0x2D9CDB
python3 tools/mkenz.py obj/sysmon.bin obj/SYSMON.ENZ --name SysMon --w 460 --h 360 --icon 0x10A372
python3 tools/mkenz.py obj/loja.bin   obj/LOJA.ENZ   --name "Loja de Apps" --w 480 --h 400 --icon 0x7FD8FF

# ---- demo do compilador ENZ: mandel.enz -> MANDDEL.ENZ ----
python3 tools/enzc.py apps/mandel.enz obj/mandel.asm
nasm -f bin -o obj/mandel.bin obj/mandel.asm
python3 tools/mkenz.py obj/mandel.bin obj/MANDEL.ENZ --name Mandelbrot \
    --w 520 --h 420 --icon 0xB06FD8 --entry "$(cat obj/mandel.entry)" \
    --imports "$(cat obj/mandel.imports)"

# ---- apps novos 2024-11: jogos e utilitários ----
nasm -f bin -I apps/ -o obj/snake.bin  apps/snake.asm
nasm -f bin -I apps/ -o obj/piano.bin  apps/piano.asm
nasm -f bin -I apps/ -o obj/matrix.bin apps/matrix.asm
nasm -f bin -I apps/ -o obj/life.bin   apps/life.asm
nasm -f bin -I apps/ -o obj/velha.bin  apps/velha.asm
nasm -f bin -I apps/ -o obj/analog.bin apps/analog.asm
python3 tools/mkenz.py obj/snake.bin  obj/SNAKE.ENZ  --name Snake   --w 320 --h 260 --icon 0x10A372
python3 tools/mkenz.py obj/piano.bin  obj/PIANO.ENZ  --name Piano   --w 420 --h 250 --icon 0xB06FD8
python3 tools/mkenz.py obj/matrix.bin obj/MATRIX.ENZ --name Matrix  --w 384 --h 290 --icon 0x27C46A
python3 tools/mkenz.py obj/life.bin   obj/LIFE.ENZ   --name Vida    --w 330 --h 265 --icon 0x53E0A0
python3 tools/mkenz.py obj/velha.bin  obj/VELHA.ENZ  --name Velha   --w 300 --h 380 --icon 0xE0A24B
python3 tools/mkenz.py obj/analog.bin obj/ANALOG.ENZ --name "Relogio Analogico" --w 260 --h 270 --icon 0x56C8D8

# ---- app de pen-test + binários malformados (hardening) ----
nasm -f bin -I apps/ -o obj/attack.bin apps/attack.asm
python3 tools/mkenz.py obj/attack.bin obj/ATTACK.ENZ --name PenTest \
    --w 460 --h 240 --icon 0xE05555

# app de teste do kill-app (crasha de propósito em qualquer tecla)
nasm -f bin -I apps/ -o obj/crasher.bin apps/crasher.asm
python3 tools/mkenz.py obj/crasher.bin obj/CRASHER.ENZ --name Crasher \
    --w 420 --h 200 --icon 0xFFA500
python3 tools/genfuzz.py obj/CALC.ENZ obj

cp demos/RELOGIO.CE demos/RELOGIOCE.ENZ obj/

# ---- demos estrangeiras ----
nasm -f bin -o obj/pe_demo.bin  demos/pe_demo.asm
nasm -f bin -o obj/pe_dll.bin   demos/pe_dll.asm
nasm -f bin -o obj/elf_calc.bin demos/elf_calc.asm
nasm -f bin -l obj/so_demo.lst -o obj/so_demo.bin demos/so_demo.asm

python3 tools/mkpe.py  obj/pe_demo.bin obj/DEMO.EXE
python3 tools/mkpe.py  obj/pe_dll.bin  obj/LIBDEMO.DLL --dll
python3 tools/mkelf.py --exec obj/elf_calc.bin obj/CALC.RUN
python3 tools/mkelf.py --dyn  obj/so_demo.bin obj/so_demo.lst obj/libdemo.so
python3 tools/mkapk.py obj/libdemo.so obj/DEMO.APK
cp demos/SCRIPT.RUN demos/LEIA.TXT obj/

# ---- disco ENZFS persistente (AHCI): 1000+ apps em /APPS ----
APPS_ARGS=""
for f in $(ls obj/apps/*.ENZ 2>/dev/null | sort); do
    APPS_ARGS="$APPS_ARGS APPS/$(basename "$f")=$f"
done
python3 tools/mkfs.py --blocks 8192 release/disk.img \
    LEIA.TXT=obj/LEIA.TXT \
    ENZFS.TXT=demos/ENZFS.TXT \
    DEMOS/MANDEL.TXT=apps/mandel.enz \
    $APPS_ARGS

# ---- ISO bootável (todos os apps em .ENZ) ----
python3 tools/mkiso.py obj/mbr.bin obj/stage1.bin release/enzos.iso \
    obj/kernel.bin \
    obj/LOJA.ENZ \
    obj/TERMINAL.ENZ obj/INFO.ENZ obj/PAINT.ENZ obj/CALC.ENZ \
    obj/NOTAS.ENZ obj/PLASMA.ENZ obj/FILES.ENZ obj/FOX.ENZ \
    obj/SYSMON.ENZ obj/MANDEL.ENZ obj/ATTACK.ENZ obj/CRASHER.ENZ \
    obj/TRUNC.ENZ obj/BADENT.ENZ obj/BADIMP.ENZ obj/HUGE.ENZ \
    obj/ZERO.ENZ obj/NOTENZ.ENZ \
    obj/FZ01.ENZ obj/FZ02.ENZ obj/FZ03.ENZ obj/FZ04.ENZ \
    obj/FZ05.ENZ obj/FZ06.ENZ obj/FZ07.ENZ obj/FZ08.ENZ \
    obj/FZ09.ENZ obj/FZ10.ENZ obj/FZ11.ENZ obj/FZ12.ENZ \
    obj/FZ13.ENZ obj/FZ14.ENZ obj/FZ15.ENZ obj/FZ16.ENZ \
    obj/SNAKE.ENZ obj/PIANO.ENZ obj/MATRIX.ENZ obj/LIFE.ENZ \
    obj/VELHA.ENZ obj/ANALOG.ENZ \
    obj/RELOGIO.CE obj/RELOGIOCE.ENZ \
    obj/DEMO.EXE obj/CALC.RUN obj/DEMO.APK obj/LIBDEMO.DLL \
    obj/libdemo.so obj/SCRIPT.RUN obj/LEIA.TXT \
    demos/LINUXDEMO.RUN demos/WINDEMO.EXE demos/WINDEMO2.EXE

echo "== pronto: release/enzos.iso + release/disk.img =="
