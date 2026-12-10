# Sourced by the build scripts. The game's own libraries (DLLs) are recompiled the same way as the
# executable and linked into the same binary: nothing of them is loaded or interpreted at run time.
#   fmod.dll, fmodstudio.dll: the sound engine (FMOD Studio), imported by the executable.
# Not taken: tobii_gameintegration_x64.dll (eye tracker; the game only loads it when asked to, and it
# needs the tracker's Windows service). The Windows system libraries (kernel32, user32, ...) are not
# part of the game: their functions are written anew in recomp/runtime.
# Each library gets its own address, since both are built for 0x180000000.
#
# Uses: DLLDIR (where the .dll files are), L (lift dir of the executable), RT (runtime dir),
#       LIFTER (lifter dir), CCMD (compiler), LCF (flags for translated C), OPT, J, LOGF.
LIBS_LIST="fmod:1:0x190000000 fmodstudio:2:0x1A0000000"

libs_compile() {
  local ent name rest idx base src d t0
  for ent in $LIBS_LIST; do
    name=${ent%%:*}; rest=${ent#*:}; idx=${rest%%:*}; base=${rest#*:}
    src="$DLLDIR/$name.dll"; d="$L/mods/$name"
    if [ ! -f "$src" ]; then echo "library $name.dll: not among the extracted files, left out" | tee -a "$LOGF"; continue; fi
    if [ -f "$d/objects.ok" ]; then echo "library $name.dll: already compiled (cache), $(ls "$d"/*.o | wc -l) objects" | tee -a "$LOGF"; continue; fi
    rm -rf "$d"; mkdir -p "$d"
    {
      echo "library $name.dll: $(stat -c %s "$src") bytes, sha256 $(sha256sum "$src" | cut -d' ' -f1)"
      python3 "$LIFTER/pe_tool.py" rebase "$src" "$d/moved.dll" "$base"
      t0=$(date +%s)
      python3 "$LIFTER/lift.py" "$d/moved.dll" --out "$d" --module "$name" --module-index "$idx" --chunk 300 --quiet
      echo "library $name.dll: lift exit $? in $(( $(date +%s) - t0 )) s; $(python3 -c "import json,sys; r=json.load(open(sys.argv[1])); print('%d functions, %d instructions, %d without translation %s, %d exports, thread-local data: %s; without translation and not AVX: %s' % (r['functions'], r['instructions'], r['instructions_unsupported'], dict(list(r['unsupported_by_mnemonic'].items())[:12]), r['exports'], r['tls_directory'], {k: v for k, v in r['unsupported_by_mnemonic'].items() if k[0] != 'v'}))" "$d/report.json")"
    } 2>&1 | tee -a "$LOGF"
    t0=$(date +%s)
    ( cd "$d" && ls lift_*.c | xargs -P "$J" -I{} sh -c \
      "timeout 1500 $CCMD -$OPT $LCF -I '$RT' -I . -c {} -o {}.o 2> {}.err || { timeout 2400 $CCMD -O0 $LCF -I '$RT' -I . -c {} -o {}.o 2> {}.err || echo {} >> fails.txt; }" )
    if [ -f "$d/fails.txt" ]; then
      { echo "library $name.dll: $(wc -l < "$d/fails.txt") files failed to compile"; for f in $(head -3 "$d/fails.txt"); do grep -m 4 "error" "$d/$f.err" | cut -c1-300; done; } | tee -a "$LOGF"
      continue
    fi
    python3 "$LIFTER/pe_tool.py" strip "$d/moved.dll" "$d/code_ranges.txt" "$d/nocode.dll" 2>&1 | sed "s/^/library $name.dll: /" | tee -a "$LOGF"
    python3 -c "import json,sys; r=json.load(open(sys.argv[1])); [print('%s!%s' % (d, n)) for d in r['imports_by_dll'] for n in r['imports_by_dll'][d]]" "$d/report.json" > "$d/imports.txt"
    rm -f "$d"/lift_*.c "$d"/*.err "$d/meta.json"
    echo "library $name.dll: compiled in $(( $(date +%s) - t0 )) s, $(ls "$d"/*.o | wc -l) objects" | tee -a "$LOGF"
    touch "$d/objects.ok"
    LIBS_NEW=1
  done
}

# Prints the objects to add to the link: the translated code of each library, its tables, its image
# (data only, see pe_tool.py strip; KEEP_CODE=1 embeds the image as it is) and the list of libraries.
#   libs_link_objects <scratch dir> <flags for the tables>
libs_link_objects() {
  local W="$1" TF="$2" ent name d blob n=0
  { echo '#include "rt_host.h"'; } > "$W/modules.c"
  local list=""
  for ent in $LIBS_LIST; do
    name=${ent%%:*}; d="$L/mods/$name"
    [ -f "$d/objects.ok" ] || continue
    blob="$d/nocode.dll"; [ "${KEEP_CODE:-0}" = 1 ] && blob="$d/moved.dll"
    $CCMD -O1 $TF -I "$RT" -I "$d" -c "$d/table.c" -o "$W/table_$name.o" >> "$W/link.err" 2>&1 || continue
    $CCMD $TF -DPE_PATH="\"$blob\"" -DPE_SYM=pe_blob_$name -DPE_SYM_END=pe_blob_${name}_end -c "$RT/blob.S" -o "$W/blob_$name.o" >> "$W/link.err" 2>&1 || continue
    echo "extern const RtModule rt_mod_$name;" >> "$W/modules.c"
    list="$list &rt_mod_$name,"
    ls "$d"/*.o
    echo "$W/table_$name.o"; echo "$W/blob_$name.o"
    n=$((n + 1))
  done
  [ "$n" -gt 0 ] || return 0
  echo "const RtModule *const rt_extra_modules[] = {$list 0};" >> "$W/modules.c"
  $CCMD -O1 $TF -I "$RT" -c "$W/modules.c" -o "$W/modules.o" >> "$W/link.err" 2>&1 && echo "$W/modules.o"
}
