# RoadLink — Android Auto real sobre BeamNG (Windows, sem ADB)

`RoadLink-BeamNG.zip` instala o app clicável na UI do BeamNG. `RoadLink-Windows-Companion.zip` contém o auxiliar Windows: ele executa o Android Auto Desktop Head Unit (DHU) 2.x usando **Android Open Accessory (AOA) por USB**. Esse modo não usa ADB, `adb forward` nem depuração USB. O telefone executa a interface Android Auto real e o Spotify instalado nele pode ser selecionado na projeção.

## Downloads pelo GitHub

- [Mod BeamNG (.zip)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/RoadLink-BeamNG.zip)
- [Auxiliar C + executável (.zip)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/RoadLink-Windows-Companion.zip)
- [Executável Windows x64 (.exe)](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/beamng-roadlink/companion/windows/RoadLink-Companion.exe)

## Instalar o mod

1. Copie `RoadLink-BeamNG.zip` para `Documents/BeamNG.drive/mods/` (ou a pasta `mods` da instalação).
2. Abra o BeamNG.drive, entre em **UI Apps** e adicione **RoadLink** ao painel.

## Preparar Android Auto por USB/AOA

1. No Android Studio / SDK Manager, instale **Android Auto Desktop Head Unit Emulator 2.x**. O executável costuma ficar em `Android/Sdk/extras/google/auto/desktop-head-unit.exe`. O guia oficial descreve o modo AOA e o comando DHU `--usb`: [Android Auto DHU — Connect using Accessory Mode](https://developer.android.com/training/cars/testing/dhu#connection-aoap).
2. Instale/atualize Android Auto e Spotify no telefone Android. Use um **cabo USB de dados** ligado diretamente ao PC. Não ative depuração USB para este fluxo; a conexão não passa pelo ADB.
3. [Baixe diretamente RoadLink-Companion.exe](https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/cd1b31a7-5/beamng-roadlink/companion/windows/RoadLink-Companion.exe) e execute-o. É build nativo C x64 compilado pela GitHub Action. Se necessário, aponte para `desktop-head-unit.exe`.
4. Copie o token aleatório do auxiliar para **RoadLink → Conexão → Salvar e testar**.
5. Com o telefone conectado/desbloqueado, escolha **Música → Abrir projeção**. O DHU inicia em modo `--usb`; aceite no telefone qualquer solicitação de conexão que aparecer. Escolha Spotify na tela Android Auto projetada.
6. Para sobrepor a janela DHU ao BeamNG, configure X/Y/largura/altura no auxiliar e clique **Sobrepor DHU no BeamNG** ou **Música → Sobrepor**. Ajuste esses valores manualmente para coincidir com o painel multimídia. Recomenda-se BeamNG em janela sem bordas.

O DHU 2.x procura dispositivos USB compatíveis em AOA. Use um cabo que transmita dados e uma porta USB do PC; hubs/cabos apenas de carga podem impedir a conexão. O serviço RoadLink escuta somente em `127.0.0.1`, exige o token local e só aceita origens locais conhecidas. Não compartilhe o token.

## Funcionalidades do mod

- Interface de UI clicável e ponte Lua para o veículo vanilla do jogador.
- Telemetria de velocidade, posição XY, direção e marcha quando disponíveis.
- Minijogo Snack bloqueado acima de **5 km/h**, com validação de ações no lado Lua.
- Mapa vetorial esquemático, sem tiles cartográficos do jogo.
- Projeção Android Auto real iniciada pelo DHU 2.x em USB/AOA. O Spotify é executado no telefone; o widget não captura credenciais nem controla a reprodução internamente.

## Limites importantes

O DHU é a ferramenta desktop oficial de desenvolvimento/teste Android Auto; isto não transforma o BeamNG nem um PC comum em um head unit automotivo certificado. A janela Android Auto pode ser colocada sempre à frente, com tamanho/posição configuráveis, sobre a área da tela multimídia, mas continua sendo uma **janela Windows**, não uma textura do render 3D. Ela não acompanha a câmera e pode ficar atrás do jogo em tela cheia exclusiva. A experiência depende do telefone, versão DHU/Android Auto, compatibilidade USB/AOA e permissões do dispositivo. O auxiliar não inclui DHU, Android Auto ou Spotify; instale-os das fontes oficiais.
