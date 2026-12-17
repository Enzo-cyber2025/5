# RoadLink Companion nativo C para Windows

O executável [`RoadLink-Companion.exe`](https://github.com/Enzo-cyber2025/5/actions/runs/50122507752/artifacts/17149030287) é compilado de `roadlink_companion.c` com MSVC no GitHub Actions. O artifact `RoadLink-Companion-Windows-x64` contém o `.exe` (baixe e extraia). A interface e a ponte local são código C/Win32; não requer Python.

1. Instale Android Auto Desktop Head Unit (DHU) 2.x pelo SDK Manager.
2. Conecte o telefone Android ao PC com um cabo USB de dados. Este fluxo usa Android Open Accessory (AOA): não chama ADB e não requer depuração USB.
3. Inicie `RoadLink-Companion.exe`, confirme o caminho `desktop-head-unit.exe` se necessário e pressione **CONECTAR ANDROID AUTO**.
4. Clique **Copiar token** e cole em BeamNG → RoadLink → Conexão → Salvar e testar.
5. Ajuste X/Y/largura/altura e pressione **Sobrepor DHU no BeamNG** para deixar a projeção interativa sobre o jogo.

A ponte local escuta apenas em `127.0.0.1:8765` e exige o token aleatório salvo em `%LOCALAPPDATA%\\RoadLink\\companion.ini`. O overlay é uma janela externa do Windows, não uma textura 3D.
