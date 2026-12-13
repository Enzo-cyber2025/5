# RostoMouse

Aplicativo de acessibilidade Windows em C# que detecta a posição do rosto pela webcam e move o cursor quando o usuário ativa o controle.

## Rastreamento por IA e CUDA

- Usa **RetinaFace ResNet-50**, detector facial de aproximadamente **27,3 milhões de parâmetros** (não é um modelo de reconhecimento/identificação de pessoas).
- Inferência obrigatoriamente criada com o **CUDA Execution Provider** do ONNX Runtime: GPU NVIDIA dispositivo 0. Não cai silenciosamente para CPU.
- Perfil de publicação no Actions: ONNX Runtime GPU 1.32, CUDA 13 e cuDNN 9; o workflow inclui as DLLs NVIDIA redistribuíveis, o modelo ONNX e seus avisos de licença no ZIP.
- O modelo é carregado localmente. Sem internet no primeiro uso, o modelo ainda estará presente no pacote completo publicado pelo Actions. Nenhuma imagem da câmera é salva ou enviada.

> Para a RTX 5060/Blackwell, mantenha o driver NVIDIA atualizado. O build no GitHub Actions é feito em runner Windows sem GPU NVIDIA: ele compila e empacota, mas não pode certificar o desempenho CUDA real. O teste final de inferência CUDA deve ocorrer no seu PC.

## Recursos

- Interface em português e radar visual de posição facial.
- Atalho global configurável (padrão `F8`) para ativar/pausar o cursor.
- Calibração precisa por amostragem e mediana de 40 quadros: o ponto calibrado passa a mapear ao centro absoluto da tela, e o cursor é centralizado imediatamente.
- Inversão horizontal e vertical independentes, além de sensibilidade e suavização ajustáveis.
- Taxa-alvo configurável de 15 a 120 FPS; a webcam é medida na conexão e a interface avisa se ela ou a inferência ficarem abaixo da meta. A taxa real depende da câmera, GPU e modelo.
- Webcam via OpenCvSharp; detecção e execução do modelo via ONNX Runtime GPU.
- Preferências locais em `%LOCALAPPDATA%\RostoMouse\settings.json`.

## Gerar e baixar pelo GitHub Actions

O workflow está em `.github/workflows/build-rosto-mouse.yml`. Ele publica um pacote **Windows x64**, single-file para o app .NET, mas o pacote completo inclui o modelo, os runtimes nativos e avisos de licenças:

1. Envie esta branch ao GitHub; o workflow também inicia automaticamente quando arquivos em `RostoMouse/` mudarem.
2. Abra **Actions → Build RostoMouse for Windows → Run workflow** (execução manual disponível).
3. Quando terminar, baixe o artifact **RostoMouse-win-x64** e extraia `RostoMouse-win-x64.zip`.
4. Abra `RostoMouse.exe` **dentro da pasta extraída**. Não copie só o EXE: CUDA, cuDNN, OpenCV e o modelo ONNX são necessários ao lado dele.

Cada build também publica um **pre-release público** na página [Releases do repositório](https://github.com/Enzo-cyber2025/5/releases), com URL direta de download. O artifact do Actions continua disponível por 30 dias.

## Publicação local de desenvolvimento

Em Windows com .NET 8 SDK, execute `./publicar-windows.ps1` para compilar o EXE. Esse script local é apenas uma compilação de desenvolvimento; o pacote completo com CUDA, cuDNN e modelo pronto para distribuição é gerado pelo workflow do GitHub Actions.

## Usar

1. Extraia o ZIP inteiro e abra `RostoMouse.exe`.
2. Clique em **Conectar câmera**. O primeiro carregamento de CUDA pode demorar alguns segundos.
3. Olhe para a frente e clique em **Calibrar posição central**. Mantenha a cabeça imóvel enquanto o app coleta 40 amostras; ao concluir, esse ponto vira o centro absoluto e o cursor salta ao centro da tela.
4. Ative o cursor pelo botão ou atalho. `F8` é o padrão; o botão superior altera a tecla global.
5. Antes de conectar, ajuste a taxa-alvo (15–120 FPS). O app mede os quadros recebidos pela webcam e mostra um aviso quando a câmera não alcança a meta; também informa se a inferência da IA fica abaixo dela. Para alterar a taxa com a câmera conectada, desconecte-a primeiro.
6. Ajuste sensibilidade e suavidade; marque inversão horizontal e/ou vertical conforme preferir. `Esc` cancela a escolha de nova tecla.

Se o CUDA não carregar, instale/atualize o driver NVIDIA e execute o EXE a partir da distribuição extraída completa. O app exige que as dependências CUDA 13 e cuDNN 9 empacotadas estejam junto do executável. Consulte `LEIA-ME.txt` e `NOTICE-TERCEIROS.txt` dentro do ZIP.

## Dependências/licenças

Código C# próprio, ONNX Runtime GPU (MIT), OpenCvSharp/OpenCV e modelo RetinaFace. Atribuições e notas para redistribuição estão em `NOTICE-TERCEIROS.txt`.
