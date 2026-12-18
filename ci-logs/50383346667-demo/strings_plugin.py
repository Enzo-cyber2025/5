import re
data = open(r"C:\ets2demo\bin\win_x64\eurotrucks2.exe","rb").read()
toks = [b"plugins", b"Plugins", b"scs_telemetry", b"Telemetry", b"SCS Software", b"sdk reload", b"sdk reinit", b"sdk unload"]
seen = set()
out = []
for m in re.finditer(rb"[ -~]{6,}", data):
    s = m.group()
    for tk in toks:
        if tk in s and s not in seen:
            seen.add(s); out.append(s.decode("ascii","replace")); break
open("strings-plugin.txt","w").write("\n".join(out))
print("strings-plugin.txt:", len(out), "linhas com tokens de plugin")
