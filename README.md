# FrameForge

Aplicativo nativo para Windows que extrai o máximo de uma **placa de captura USB (UVC)**: preview ao vivo com baixa latência, escolha do modo nativo do dispositivo (resolução, FPS e formato), telemetria detalhada de frames e recuperação automática quando a placa cai.

Escrito em C++20 com Media Foundation, WASAPI e Direct3D 11. Sem drivers extras e sem dependências em tempo de execução.

![Dashboard do FrameForge capturando a 1920x1080 @ 50 FPS](docs/images/dashboard.png)

## Download

Baixe o `FrameForgePreview.exe` na página de [**Releases**](https://github.com/GabrielKrull/FrameForge/releases/latest) e execute com dois cliques. É um único arquivo (runtime estático), apenas para Windows 10/11 x64.

## Funcionalidades

### Dashboard (`FrameForgePreview.exe`)

- **Seleção de dispositivo e modo de vídeo**: lista todas as câmeras/placas de captura e os modos nativos reportados pelo driver (resolução, FPS e subtipo, como NV12 ou MJPEG). O botão *Atualizar dispositivos* refaz a enumeração sem reiniciar.
- **Controles de captura**: iniciar, parar e reconectar manualmente.
- **Preview em Direct3D 11**: NV12 é convertido direto na GPU; fontes BGRA são exibidas sem cópia extra. Quando o preview atrasa, os frames antigos são pulados e só o mais recente é mostrado, mantendo a latência baixa.
- **VSync opcional**: desligue para medir throughput e priorizar latência (pode causar tearing).
- **Apresentação**: *Ajustar à área* (Fit) ou *Preencher* (Fill).
- **Vídeo em tela cheia**: abre uma janela sem bordas no monitor da dashboard, reaproveitando a mesma sessão e textura (a placa não é aberta duas vezes). `Esc` fecha só a tela cheia.
- **Diagnóstico ao vivo**: FPS de entrada e apresentado, frames recebidos, descartados e pulados, erros de captura, reconexões, intervalo médio e desvio padrão entre frames.
- **Abrir log e Exportar diagnóstico** direto pela interface.
- **Preferências persistentes** em `%LOCALAPPDATA%\FrameForge\preview.json` (dispositivo, modo, VSync e apresentação).

### Estabilidade e recuperação

- Filas limitadas entre captura e preview, com descarte contabilizado.
- Máquina de estados explícita da captura.
- Reconexão automática com backoff exponencial limitado quando a placa é desconectada ou falha.
- Cada tentativa reenumera os dispositivos, com fallback por nome caso o *symbolic link* mude.
- Telemetria com contadores, log de eventos, resumo periódico e exportação em JSON.
- Logger com níveis e rotação de arquivos.

### Linha de comando de diagnóstico (`frameforge.exe`)

Versão do núcleo com mais opções, útil para medir a placa sem interface (compile você mesmo, veja abaixo).

| Opção | Descrição |
|---|---|
| `--list` | Lista dispositivos de vídeo e áudio com seus modos/formatos |
| `--device <n>` / `--type <n>` | Escolhe o dispositivo e o modo de mídia |
| `--duration <seg>` | Duração da captura (0 = até fechar o preview) |
| `--preview` / `--preview-no-vsync` | Abre o preview nativo, com ou sem VSync |
| `--reconnect <n>`, `--reconnect-delay <ms>`, `--reconnect-max <ms>` | Política de reconexão (0 = ilimitada) |
| `--telemetry <arquivo>` | Exporta relatório JSON ao sair |
| `--log-file`, `--log-max-bytes`, `--log-max-files`, `--verbose` | Logs em arquivo com rotação |
| `--audio-device <n>`, `--no-audio` | Escolhe ou desativa a captura de áudio |
| `--audio-monitor` | Ouve o áudio capturado localmente (desligado por padrão) |
| `--virtual-camera-check` | Verifica se o Windows suporta câmera virtual de software |

Estatísticas do modo headless: FPS efetivo, intervalo mínimo/máximo/médio, desvio padrão e estimativa de frames perdidos.

### Áudio e sincronização A/V (CLI)

- Captura via WASAPI orientada a eventos, buffer de 20 ms, PCM 16/24/32 bits e Float 32.
- Pareamento automático do áudio com a placa de captura quando compartilham o nome.
- Métricas de continuidade: pacotes, descontinuidades, pacotes silenciosos e taxa de amostragem efetiva.
- Offset A/V (critério de ±50 ms) e estimativa de deriva de clock em PPM e ms/min.

## Resultados medidos

Em ensaios de 30 minutos com a placa USB 3.0 usada no desenvolvimento, sem erros nem reconexões:

| Modo | FPS de entrada | Observação |
|---|---:|---|
| NV12 1920x1080 @ 50 | 49,99 | 90.006 frames recebidos |
| NV12 1280x720 @ 60 | 60,02 | desvio padrão do intervalo de 0,53 ms |

Mais detalhes em [docs/PHASE_PROGRESS.md](docs/PHASE_PROGRESS.md).

## Compilando

Requisitos: Visual Studio Build Tools (C++), CMake 3.20+ e Ninja.

```powershell
# Preview com dashboard
.\build-preview.ps1 -BuildType Release

# Núcleo CLI e testes
.\build.ps1 -BuildType Release
```

Dear ImGui v1.92.9b (MIT) está incluído em `third_party/imgui`.

## Status e limitações

- A **câmera virtual** (para usar a captura no OBS como webcam) ainda está em investigação; hoje só existe a verificação de suporte da API. O OBS pode capturar a placa diretamente.
- Áudio e câmera virtual ainda não estão na dashboard gráfica; o áudio fica na CLI.
- `ReadSample` é síncrono e pode demorar para cancelar se o dispositivo travar.
- Apenas uma aplicação pode abrir a placa por vez: feche o OBS ou o app Câmera antes de abrir o FrameForge.

## Licença

[MIT](LICENSE) © Gabriel Alves Krull
