# RoadLink — Android Auto sobre BeamNG (Windows)

O executável C **RoadLink-Companion.exe** incorpora o pacote do mod BeamNG e pode instalá-lo no diretório padrão `Documentos/BeamNG.drive/mods/` com um clique. Ele inicia o Android Auto Desktop Head Unit (DHU) 2.x por **Android Open Accessory (AOA) USB**, sem ADB ou depuração USB. O Spotify é executado pelo telefone dentro da projeção Android Auto.

## Downloads diretos pelo GitHub

- [Executável completo Windows x64 (.exe)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/beamng-roadlink/companion/windows/RoadLink-Companion.exe)
- [Mod BeamNG (.zip)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/RoadLink-BeamNG.zip) — alternativa à instalação feita pelo EXE
- [Pacote auxiliar C + EXE (.zip)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/RoadLink-Windows-Companion.zip)

## Preparação única

1. Instale **Android Auto Desktop Head Unit Emulator (DHU) 2.x** pelo Android Studio / SDK Manager. O DHU é um componente Google separado e não é redistribuído dentro do EXE. O guia oficial documenta `--usb` em modo AOA: [Android Auto DHU — Accessory Mode](https://developer.android.com/training/cars/testing/dhu#connection-aoap).
2. Instale/atualize Android Auto e Spotify no telefone. Use um cabo USB de dados; não habilite depuração USB para este fluxo.
3. Inicie `RoadLink-Companion.exe`. Se necessário, aponte para `desktop-head-unit.exe` do DHU 2.x.
4. Conecte o Android por USB e pressione **Instalar mod + conectar**. O EXE grava `RoadLink-BeamNG.zip` na pasta padrão de mods e inicia a projeção DHU.
5. Copie o token no auxiliar e cole em **RoadLink → Conexão** dentro do jogo. Depois use **Música → Abrir projeção**. Aceite no telefone qualquer aviso de conexão Android Auto.
6. Para mostrar a projeção sobre a área do rádio, configure X/Y/largura/altura no auxiliar e clique **Sobrepor DHU no BeamNG**. Use janela sem bordas; é uma janela do Windows, não uma textura 3D.

## Limite do “só plugar”

Tudo que é nosso (interface nativa C, ponte e mod) está dentro do EXE; ele instala o mod automaticamente. **Não é possível fazer Android Auto genuíno funcionar só conectando o cabo sem o DHU 2.x**: o DHU é a implementação de head unit usada aqui e precisa ser instalada separadamente pelo SDK Manager. O Android também exige confirmação de conexão no telefone quando solicitado. O computador deve ter uma porta USB de dados e o telefone precisa executar Android Auto/Spotify compatíveis.

O mod inclui painel clicável, telemetria de veículo vanilla, mapa esquemático e bloqueio do Snack acima de 5 km/h. A tela DHU fica sobreposta ao jogo em uma janela externa; não acompanha a câmera 3D.
