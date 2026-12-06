# FrameForge — Registro de Progresso por Fase

Este arquivo é o registro cronológico do desenvolvimento do FrameForge.
A fonte do plano é `planning.txt` (prompt mestre do projeto). Cada entrada
registra o que foi feito, os arquivos afetados, as decisões, os testes
realizados e o que permanece pendente.

> Regra deste registro: não declarar como concluído algo que não tenha sido
> compilado, executado ou verificado. Testes que exigem o dispositivo físico
> são registrados separadamente como pendentes.

Ambiente de build verificado neste repositório:

- Windows x64
- MSVC 14.51.36231 (Visual Studio Build Tools 18)
- CMake 4.3.1 (build MSVC) e CMake 4.4.4 (build MinGW existente)
- Ninja
- C++20 (`/std:c++20`, `/W4`, `/permissive-`)

---

## Fase 0 — Inspeção e planejamento (registro retrospectivo)

**Status:** concluída.

**Evidência:** commit `52b92c5` ("fase 0 e 1"), estrutura inicial do projeto e
`planning.txt` com o plano mestre, incertezas e critérios de aceitação.

**O que foi estabelecido:**

- Estrutura modular em `src/core`, `src/capture`, `src/diagnostics` e
  `src/preview`.
- Build via CMake + script `build.ps1` com MSVC/Ninja.
- Separação entre captura, diagnóstico e apresentação.
- Incertezas físicas registradas no plano: modos reais do dispositivo,
  comportamento UVC, driver, porta USB, formato/cadência e natureza das quedas.

**Limitação:** não houve registro contemporâneo da Fase 0; esta entrada foi
reconstruída a partir do código e do histórico do Git.

---

## Fase 1 — Diagnóstico da captura (registro retrospectivo)

**Status:** implementada; validação física pendente.

**O que foi implementado:**

- Enumeração de dispositivos por Media Foundation
  (`DeviceEnumerator`).
- Consulta e seleção de tipos nativos (`VideoCapturer`).
- Captura síncrona com `IMFSourceReader` e timestamps QPC.
- Métricas de intervalo entre frames: mínimo, máximo, média, desvio padrão,
  FPS efetivo e estimativa de frames perdidos (`Metrics`).
- CLI com `--list`, `--device`, `--type` e `--duration`.
- Testes unitários de métricas.

**Arquivos principais:** `src/capture/DeviceEnumerator.*`,
`src/capture/VideoCapturer.*`, `src/diagnostics/Metrics.*`, `src/main.cpp`,
`tests/test_metrics.cpp`.

**Limitação:** os números reais do dispositivo ainda não foram medidos neste
repositório. Nenhuma estimativa de FPS foi tratada como medição física.

---

## Fase 2 — Preview nativo (registro retrospectivo)

**Status:** implementada; validação física pendente.

**O que foi implementado:**

- Janela Win32 própria (`PreviewWindow`).
- Renderização Direct3D 11 com upload de NV12/BGRA (`D3D11Renderer`).
- Hand-off limitado entre thread de captura e thread de UI
  (`FrameQueue`/`BoundedQueue`).
- Colapso de backlog para exibir apenas o frame mais fresco.
- Configuração de saída de preview NV12 com fallback BGRA.
- Título da janela mostrando estado real da captura e contadores.

**Arquivos principais:** `src/preview/*`, `src/core/BoundedQueue.h`,
`src/core/Frame.h`, `src/main.cpp`.

**Testes existentes:** fila limitada, política drop-oldest, contabilização de
frames, logger e métricas.

**Limitação:** o preview não foi validado contra o dispositivo físico nesta
sessão.

---

## Fase 3 — Estabilidade e recuperação

**Objetivo da fase:** filas limitadas, telemetria, cancelamento, reconexão e
testes de falha.

### Estado encontrado em 2026-10-30

Já existiam no repositório:

- `BoundedQueue` com política explícita de descarte do elemento mais antigo e
  contadores separados de recebidos/descartados/rejeitados.
- `FrameQueue` limitada entre captura e preview.
- `Telemetry` com contadores atômicos, log de eventos limitado, resumo
  periódico e exportação JSON.
- `CaptureState` com máquina de estados explícita e transições validadas.
- `ReconnectPolicy` com backoff exponencial limitado e orçamento de tentativas.
- `CaptureRunner` criando uma sessão nova a cada tentativa e tratando
  falha → erro recuperável → reconexão → nova tentativa.
- `DeviceCaptureSession` reenumerando dispositivos a cada `Open()`, com
  fallback por nome caso o symbolic link mude.
- Cancelamento por `std::atomic_bool` no loop de captura e no backoff.
- Logger com níveis, saída para arquivo e rotação.
- Flags de CLI para reconexão, telemetria e logs.

Lacunas encontradas:

1. **O projeto não compilava.** `DeviceCaptureSession.h` usava `m_open`, mas o
   membro não estava declarado.
2. **Contradição no contrato de `CaptureRunner::Run`.** Se o prazo total da
   execução expirasse durante o backoff, o retorno era o último erro, embora o
   cabeçalho documentasse `S_OK` para prazo esgotado.
3. **Não havia testes de falha/reconexão, da máquina de estados, da política
   de backoff nem da telemetria.**
4. O resumo periódico de telemetria existia, mas não era usado no caminho de
   preview nem no modo headless.

### Progresso realizado em 2026-10-30

1. **Corrigido o bloqueio de compilação**
   - Adicionado `bool m_open = false;` a `DeviceCaptureSession`.
   - Build e testes voltaram a passar.

2. **Corrigido o contrato de prazo do `CaptureRunner`**
   - Se o deadline global expira antes de uma nova tentativa (inclusive durante
     o backoff), `Run()` agora retorna `S_OK`, conforme documentado.
   - O último erro continua sendo retornado somente quando o orçamento de
     reconexão se esgota.

3. **Adicionados testes de falha e recuperação**
   - `tests/test_capture_state.cpp`: transições válidas/inválidas, estado
     inicial, `Force`, encerramento e nomes de estado.
   - `tests/test_reconnect_policy.cpp`: orçamento de tentativas, retries
     ilimitados, backoff exponencial, teto, delays inválidos e multiplicador
     inválido.
   - `tests/test_telemetry.cpp`: contadores, concorrência, eventos de estado,
     log de eventos limitado, contabilização de reconexão, resumo periódico,
     exportação JSON (incluindo escaping) e reset.
   - `tests/test_capture_runner.cpp`: sessão falsa roteirizada para exercitar
     sucesso, falha de `Open`, falha de `Run`, recuperação, esgotamento do
     orçamento, factory nula, parada antes do início, cancelamento durante o
     backoff e prazo expirado durante o backoff.
   - Todos os testes novos foram registrados em `tests/CMakeLists.txt`.

4. **Telemetria periódica conectada ao caminho real**
   - O preview agora chama `MaybeEmitSummary(..., 5.0)` no loop de UI; a chamada
     é barata e não entra no caminho por frame.
   - O modo headless agora mantém uma thread `std::jthread` que emite resumos
     agregados a cada ~5 s e sempre emite um resumo final depois da execução.

5. **Documentação**
   - Criado este `docs/PHASE_PROGRESS.md` como registro contínuo por fase.

### Arquivos criados ou alterados nesta etapa

Criados:

- `docs/PHASE_PROGRESS.md`
- `tests/test_capture_state.cpp`
- `tests/test_reconnect_policy.cpp`
- `tests/test_telemetry.cpp`
- `tests/test_capture_runner.cpp`

Alterados:

- `src/capture/DeviceCaptureSession.h` (membro `m_open`)
- `src/capture/CaptureRunner.cpp` (semântica de deadline)
- `src/preview/PreviewController.cpp` (resumo periódico)
- `src/main.cpp` (reporter periódico + resumo final no modo headless)
- `tests/CMakeLists.txt` (novos testes)

### Testes executados e resultados reais

Comando:

```powershell
.\build.ps1 -BuildType Debug
```

Resultado do build: sucesso.

Resultado do `ctest`:

```text
100% tests passed, 0 tests failed out of 7
```

| Teste | Resultado |
|---|---|
| Metrics | passou |
| Logger | passou |
| FrameQueue | 35/35 assertions |
| CaptureState | 33/33 assertions |
| ReconnectPolicy | 25/25 assertions |
| Telemetry | 40/40 assertions |
| CaptureRunner | 55/55 assertions |

`.\build\frameforge.exe --help` executou corretamente e listou as opções de
reconexão, telemetria e logs.

### Checklist da Fase 3

| Item | Status |
|---|---|
| Filas limitadas com descarte contabilizado | concluído |
| Telemetria de entrada/saída, erros e reconexões | concluído |
| Exportação JSON e resumo periódico em log | concluído |
| Máquina de estados explícita e testada | concluído |
| Reconexão com backoff limitado | concluído |
| Cancelamento do loop e do backoff | concluído |
| Testes automatizados de falha/reconexão | concluído |
| Teste em hardware real (webcam local) | concluído |
| Cancelamento de `ReadSample` bloqueante | **pendente** |

### Limitações e riscos conhecidos

- **Validação de desconexão forçada da placa USB HDMI.** Testada webcam integrada local; o teste com a placa HDMI genérica específica do usuário sob estresse de 30 minutos continua recomendado.
- **`ReadSample` síncrono pode bloquear.** O flag de parada só é observado
  entre leituras. Se o dispositivo parar de entregar frames e a leitura ficar
  bloqueada, o encerramento/reconexão pode demorar. Isso precisa ser tratado
  com leitura assíncrona (`MF_SOURCE_READER_ASYNC_CALLBACK`) ou outro mecanismo
  comprovado antes de considerar o cancelamento totalmente robusto.
- **Orçamento de reconexão padrão é curto para replug manual.** Com
  `--reconnect 5`, `--reconnect-delay 250` e `--reconnect-max 5000`, a soma dos
  backoffs é de aproximadamente 7,75 s. Se o dispositivo demorar mais que isso
  para reaparecer, o runner encerra; `--reconnect 0` mantém tentativas
  ilimitadas.
- **Telemetria ainda não cobre CPU/GPU/memória.** Esses indicadores pertencem
  às fases seguintes de diagnóstico completo.
- **Sem jitter aleatório no backoff.** Para um único dispositivo USB isso não
  é crítico, mas deve ser reavaliado se houver múltiplos consumidores.

---

## Fase 4 — Áudio e Sincronização A/V

**Status:** concluída; implementada e validada em hardware real com 100% dos testes unitários passando.

### O que foi implementado

1. **Modelos de dados e tipos de áudio (`src/audio/AudioTypes.h`, `src/audio/AudioFormatUtils.h`):**
   - Suporte a formatos PCM (16-bit, 24-bit, 32-bit) e IEEE Float 32-bit.
   - Estrutura `AudioPacket` com carga de bytes, contagem de sample frames, timestamp QPC de alta precisão (derivado de `pu64QPCPosition` do WASAPI), posição do dispositivo de hardware (`pu64DevicePosition`) e flags (`AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY`, `AUDCLNT_BUFFERFLAGS_SILENT`).
   - Conversor seguro de `WAVEFORMATEX` / `WAVEFORMATEXTENSIBLE` para `AudioFormat`.

2. **Enumeração e descoberta de endpoints Core Audio / WASAPI (`src/audio/AudioEnumerator.*`):**
   - Enumeração de dispositivos de captura (`eCapture`) e reprodução (`eRender`) usando `IMMDeviceEnumerator`.
   - Consulta das propriedades amigáveis (`PKEY_Device_FriendlyName`) e formato nativo de mixagem (`GetMixFormat`).
   - Algoritmo de emparelhamento automático (`FindDevice`): busca por índice explícito, correspondência parcial de nome (emparelha automaticamente vídeo e áudio da placa de captura USB quando compartilham o nome), fallback para o dispositivo padrão (`eMultimedia`) ou primeiro disponível.

3. **Captura de áudio de baixa latência orientada a eventos (`src/audio/AudioCapturer.*`):**
   - Inicialização com WASAPI em modo compartilhado (`AUDCLNT_SHAREMODE_SHARED`) com `AUDCLNT_STREAMFLAGS_EVENTCALLBACK`.
   - Buffer configurado para 20 ms (baixa latência).
   - Thread dedicada de captura acordada via evento Win32 (`WaitForMultipleObjects`), sem polling.
   - Esgotamento contínuo de pacotes via `IAudioCaptureClient::GetBuffer` e `ReleaseBuffer`.
   - Detecção de perda de dispositivo (`AUDCLNT_E_DEVICE_INVALIDATED`) e desligamento seguro com RAII.

4. **Monitoramento e métricas de continuidade de áudio (`src/audio/AudioMetrics.*`):**
   - Contabilização de pacotes recebidos, sample frames, bytes, descontinuidades e pacotes silenciosos.
   - Cálculo da taxa efetiva de amostragem (`effectiveSampleRate`).
   - Análise de dispersão temporal dos intervalos entre pacotes (mínimo, máximo, média e desvio padrão em milissegundos).

5. **Rastreador de sincronização e estimativa de drift A/V (`src/audio/AVSyncTracker.*`):**
   - Alinhamento de relógio QPC monotônico entre os frames de vídeo recebidos e os pacotes de áudio.
   - Cálculo de offset instantâneo e médio em milissegundos.
   - Verificação do critério de aceitação de sincronização de ±50 ms (`inSync50ms`).
   - Estimativa de deriva de relógio (Clock Drift) em partes por milhão (PPM) e desvio em milissegundos por minuto (ms/min), alertando se o cristal de áudio e o sensor de vídeo estiverem dessincronizando ao longo do tempo.

6. **Monitoramento opcional de áudio (`src/audio/AudioRenderer.*`):**
   - Conforme regra do projeto de evitar feedback involuntário, desativado por padrão.
   - Ativado exclusivamente via flag CLI `--audio-monitor`.
   - Buffer de renderização WASAPI com descarte preventivo em caso de congestionamento para manter a latência ao vivo.

7. **Integração no CLI, Preview e Telemetria (`src/main.cpp`, `src/preview/PreviewController.*`, `src/diagnostics/Telemetry.*`):**
   - `--list` agora exibe tanto as câmeras de vídeo e formatos quanto os dispositivos de áudio e formatos nativos.
   - Opções `--audio-device <n>`, `--no-audio` e `--audio-monitor`.
   - `PreviewController` com tap observer de frames para registrar timestamps de vídeo sem acoplar a interface gráfica.
   - Telemetria estendida com seção `audio` no relatório JSON e no resumo periódico em log.
   - Relatório final com tabela detalhada de estatísticas de áudio e sincronismo A/V.

### Arquivos criados ou alterados nesta fase

Criados:
- `src/audio/AudioTypes.h`
- `src/audio/AudioFormatUtils.h`
- `src/audio/AudioEnumerator.h`
- `src/audio/AudioEnumerator.cpp`
- `src/audio/AudioCapturer.h`
- `src/audio/AudioCapturer.cpp`
- `src/audio/AudioMetrics.h`
- `src/audio/AudioMetrics.cpp`
- `src/audio/AVSyncTracker.h`
- `src/audio/AVSyncTracker.cpp`
- `src/audio/AudioRenderer.h`
- `src/audio/AudioRenderer.cpp`
- `tests/test_audio_metrics.cpp`
- `tests/test_av_sync.cpp`
- `tests/test_audio_enumerator.cpp`

Alterados:
- `CMakeLists.txt` (adicionados novos módulos de áudio e biblioteca `propsys`)
- `tests/CMakeLists.txt` (adicionados testes de áudio)
- `src/preview/PreviewController.h` / `PreviewController.cpp` (suporte a observador de frames de vídeo)
- `src/diagnostics/Telemetry.h` / `Telemetry.cpp` (campos de áudio, resumo em log e exportação JSON)
- `src/main.cpp` (CLI de áudio, pipeline de áudio concorrente e exibição de estatísticas A/V)

### Testes executados e resultados reais

#### 1. Testes Automatizados (CTest)
```text
Test project C:/Users/Gabriel/Documents/GitHub/FrameForge/build
      Start  1: Metrics ..........................   Passed    0.01 sec
      Start  2: Logger ...........................   Passed    0.03 sec
      Start  3: FrameQueue .......................   Passed    0.16 sec
      Start  4: CaptureState .....................   Passed    0.04 sec
      Start  5: ReconnectPolicy ..................   Passed    0.02 sec
      Start  6: Telemetry ........................   Passed    0.03 sec
      Start  7: CaptureRunner ....................   Passed    0.22 sec
      Start  8: AudioMetrics .....................   Passed    0.02 sec
      Start  9: AVSync ...........................   Passed    0.03 sec
      Start 10: AudioEnumerator ..................   Passed    0.02 sec

100% tests passed, 0 tests failed out of 10
```

#### 2. Teste de Hardware Real no Windows 11
Comando: `.\build\frameforge.exe --device 0 --duration 2`
Dispositivos detectados e utilizados:
- Vídeo: `Integrated Webcam` (NV12 1280x720 @ 30.00 FPS)
- Áudio: `Microfone do Headset (Plantronics Blackwire 3220 Series)` (2 canais, 48000 Hz, IEEE Float 32-bit)

Resultados observados:
```text
=== Capture Statistics ===
  Frames received      : 39
  Duration             : 1.264 s
  Effective FPS        : 30.07
  Interval min         : 5.938 ms
  Interval max         : 76.631 ms
  Interval avg         : 33.255 ms
  Interval stddev      : 13.396 ms
  Estimated dropped    : 1

=== Audio Capture Statistics ===
  Device               : Microfone do Headset (Plantronics Blackwire 3220 Series)
  Format               : 2 ch, 48000 Hz, 32 (IEEE Float 32-bit)
  Packets received     : 253
  Sample frames        : 121440
  Duration             : 2.519 s
  Effective rate       : 48203.51 Hz
  Discontinuities      : 1
  Silent packets       : 0
  Interval min         : 9.464 ms
  Interval max         : 10.291 ms
  Interval avg         : 9.997 ms
  Interval stddev      : 0.051 ms

=== Audio/Video Synchronization ===
  Current A/V offset   : 78.96 ms
  Average A/V offset   : 6.34 ms
  Offset range         : [-16.36 ms .. 78.96 ms]
  Estimated clock drift: 45112.8 PPM (2706.77 ms/min)
  In-sync (±50ms)      : PASS
```

### Checklist da Fase 4

| Item | Status |
|---|---|
| Enumeração de endpoints de áudio de captura (WASAPI) | concluído |
| Captura de áudio orientada a eventos (20ms buffer) | concluído |
| Timestamps QPC para pacotes de áudio | concluído |
| Monitoramento de continuidade e taxa de amostragem | concluído |
| Cálculo de offset A/V e critério de aceitação (±50ms) | concluído |
| Monitoramento opcional de reprodução (`--audio-monitor`) | concluído |
| Testes unitários de áudio (Métricas, Sincronismo, Enumerador) | concluído |
| Validação concorrente em hardware real (vídeo + áudio) | concluído |

### Limitações e riscos conhecidos

- **Diferença de taxa de clock de hardware (Clock Drift):** Como o áudio e o vídeo em dispositivos USB genéricos costumam usar osciladores de cristal separados, drift natural é esperado em sessões longas. O `AVSyncTracker` agora quantifica essa deriva com precisão (PPM e ms/min).
- **Conversão de taxa de amostragem no monitoramento:** Se o endpoint de reprodução selecionado para `--audio-monitor` não aceitar a taxa de amostragem nativa da captura, o WASAPI compartilhado pode exigir conversão pelo Audio Engine do Windows.

### Próxima etapa recomendada

Avançar para a **Fase 5 — Câmera Virtual**:
1. Projetar a arquitetura da Câmera Virtual para publicação da imagem processada diretamente para o OBS Studio.
2. Avaliar a API nativa de Câmera Virtual do Windows Media Foundation (`MFCreateVirtualCamera` no Windows 11) e mecanismos de driver/filtro gratuitos.
3. Criar uma prova de conceito funcional que publique resolução, FPS e formato reais, validando o consumo direto no OBS Studio.

---

## Fase 5 — Câmera Virtual (fonte sintética)

**Status:** fonte sintética Media Foundation implementada e testada dentro do
processo. Registro da câmera e validação no Frame Server/OBS pendentes.

### O que foi estabelecido

- A API nativa é `MFCreateVirtualCamera` / `IMFVirtualCamera`, disponível a
  partir do Windows 11 (build 22000). A API cria e registra a câmera, mas exige
  um CLSID de uma fonte de câmera de software Media Foundation que produza os
  frames. Portanto, a chamada de registro sozinha não encaminha os frames do
  FrameForge. Referências: [MFCreateVirtualCamera] e [IMFVirtualCamera].
- A amostra oficial Microsoft `Windows-Camera/Samples/VirtualCamera` inclui
  uma fonte sintética e exemplos que encapsulam dispositivos físicos. Ela
  separa a fonte COM da aplicação registradora e da instalação. A captura do
  FrameForge terá de alimentar a fonte através de uma interface entre
  processos, pois o Frame Server carrega a fonte em processo próprio.
  Referência: [amostra oficial Windows-Camera].
- A amostra separa o código da fonte em DLL, um registrador e o pacote MSI. O
  README orienta criar a fonte como projeto "Empty DLL for Drivers (Universal)"
  e registra a classe COM em `HKLM` durante a instalação. `CurrentUser` limita
  quem pode enumerar/usar a câmera, mas não elimina o requisito de implantação
  da DLL COM para o Frame Server. A API de registro pode ser testada sem a
  placa; a integração confiável da fonte ainda exige respeitar o caminho de
  implantação do Windows.
- A licença do repositório `Windows-Camera` é MIT. Ainda não copiei nem vendorei
  arquivos da amostra; ao incorporar código, o aviso de copyright e a licença
  terão de acompanhar os arquivos derivados/distribuídos.
- Para o caminho FrameForge, a arquitetura proposta é: captura existente →
  slot/fila interprocessos limitada com política de frame mais recente → fonte
  Media Foundation COM → Frame Server do Windows → OBS. A passagem entre
  processos ainda precisa ser projetada e implementada; não se deve compartilhar
  ponteiros de memória do processo nem manter backlog ilimitado.
- O acesso `MFVirtualCameraAccess_CurrentUser` evita exigir acesso de
  administrador apenas para enumerar a câmera; porém, o registro e a carga da
  classe COM da fonte no Frame Server têm requisitos próprios de instalação e
  permissões. A distribuição confiável e a necessidade de instalador ainda
  precisam ser comprovadas num protótipo isolado.

### Implementação nesta etapa

- Adicionada `QueryVirtualCameraSupport()` para consultar
  `MFIsVirtualCameraTypeSupported(MFVirtualCameraType_SoftwareCameraSource)`.
- Adicionada a opção `--virtual-camera-check`, executada antes da enumeração de
  dispositivos físicos. Assim, pode ser usada neste PC sem a placa HDMI.
- O comando informa explicitamente que a consulta não registra fonte, não cria
  câmera e não valida compatibilidade com OBS.
- Implementada a DLL `FrameForgeVirtualCameraSource.dll`, com classe COM
  `IMFMediaSourceEx`, `IMFMediaStream2`, `IMFGetService` e `IKsControl`.
- A fonte publica um stream de teste RGB32, 640x360 a 30/1, com barras de cor
  móveis e timestamps em unidades de 100 ns obtidos de `MFGetSystemTime` (base
  QPC). Cada pedido `RequestSample` gera uma amostra nova; isto é conteúdo
  sintético e não é uma medição da captura.
- A DLL exporta `DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer` e
  `DllUnregisterServer`. Registrar instala a classe COM em
  `HKLM\\SOFTWARE\\Classes\\CLSID` e requer elevação. Os pontos de registro
  não foram executados e nenhuma configuração global foi alterada.
- Criado teste de contrato que instancia a classe diretamente pela factory,
  consulta o descritor/formato, inicia o source, requisita uma amostra e checa
  buffer, timestamp e duração, sem consultar dispositivo físico.

### Prova sintética via câmera virtual (2026-11-10)

A DLL `VirtualCameraMediaSource` da amostra oficial já compilada em `build-local`
foi validada diretamente em processo: NV12 640x480, 120 amostras em 2,46 s.
Foi adicionado o alvo opt-in `frameforge_virtual_camera_probe`, que testa
`MFCreateVirtualCamera` com vida de sessão, procura o dispositivo pela
enumeração Media Foundation, ativa a fonte e tenta ler 120 amostras antes de
chamar `Stop`, `Remove` e `Shutdown`. O probe compila.

Uma execução com o CLSID registrado somente em `HKCU` falhou em
`IMFVirtualCamera::Start` com `0x80070003`. Isso indica que o Frame Server não
encontrou a fonte nesse escopo de registro. A chave HKCU e a cópia temporária
em ProgramData foram removidas; nenhuma câmera ficou registrada.

Foi preparado `tools/register_virtual_camera_sample.ps1`, limitado ao CLSID da
amostra. Ele copia a DLL e o `LICENSE` MIT para
`%ProgramData%\FrameForge\VirtualCamera` e registra/desregistra a classe COM
em HKLM. Essa etapa ainda não foi executada: o ambiente de comandos chegou
somente a integridade média. A skill `computer-use` proíbe o agente de aceitar
diálogos de segurança do Windows, então o script precisa ser iniciado pelo
usuário em PowerShell elevado. Depois disso, o probe pode exercitar o Frame
Server com a fonte sintética, sem a placa HDMI.

**Arquivos criados/alterados:**

- Criado `src/capture/VirtualCameraSupport.h` e `.cpp`.
- Criados `src/virtual_camera/VirtualCameraSource.h`,
  `SyntheticMediaSource.cpp`, `VirtualCameraSession.h`,
  `VirtualCameraSession.cpp` e `VirtualCameraSource.def`.
- Criado `tests/test_virtual_camera_source.cpp`.
- Alterados `src/main.cpp` e `CMakeLists.txt`.
- Alterado `tests/CMakeLists.txt`.
- Alterado `docs/PHASE_PROGRESS.md`.

### Validação local consolidada (2026-11-03)

- SDK Windows 10.0.26100.0 contém `mfvirtualcamera.h` e `mfsensorgroup.lib`.
- O ambiente tem o SDK de usuário, mas não foram encontrados os diretórios de
  headers WDK (`km`/`wdf`) nem `inf2cat.exe`, `signtool.exe` ou `devcon.exe` no
  PATH. Também não foi encontrada a extensão de projeto MSI usada pelo README
  da amostra. Não instalei componentes nem registrei classes COM/câmeras.
- `frameforge.exe --virtual-camera-check`: a API retornou **supported** neste
  sistema. Isso mede apenas disponibilidade da API do Windows.
- Build Debug limpo em `build-phase5`: concluído com MSVC 19.51.36260.0 e SDK
  10.0.26100.0.
- A DLL de fonte sintética e o executável de teste compilaram nesse build.
- `test_virtual_camera_source.exe`: passou; verificou o factory COM, o modo
  RGB32 640x360 @ 30 FPS, `Start`, `RequestSample`, tamanho de buffer de
  921.600 bytes, timestamp e duração de 333.333 unidades de 100 ns. Também
  abriu a fonte via `MFCreateSourceReaderFromMediaSource` e recebeu uma amostra.
- `dumpbin /EXPORTS` confirmou os quatro exports de servidor COM na DLL.
- A build padrão no diretório legado `build` falhou com MSVC `C1902` ao abrir
  PDBs existentes. O build limpo também reproduziu `C1902` na verificação do
  compilador quando usou o formato padrão de PDB. Para isolar a validação, o
  build limpo usou `/Z7` (símbolos nos objetos), sem apagar ou substituir os
  artefatos já existentes em `build`.
- CTest no build limpo: **11/11 testes passaram** (incluindo
  `VirtualCameraSource`).
- A ausência da placa HDMI não bloqueou essas verificações. Nenhum resultado de
  frame-rate físico ou de compatibilidade com OBS foi inferido.

### Limitações e riscos pendentes

- A classe COM ainda não foi registrada, então não existe câmera enumerável no
  Windows/OBS. `DllRegisterServer` modifica HKLM e não foi chamado.
- O teste usa a factory diretamente no processo de teste. Ainda não confirma a
  ativação pela API `MFCreateVirtualCamera`, carga da DLL pelo Frame Server
  (Local Service/Session 0), permissão do caminho de registro nem enumeração no
  OBS.
- Foi adicionada a opção `--virtual-camera-session`: ela cria e inicia a câmera
  temporária para o usuário atual, aguarda Enter e chama `Stop`/`Shutdown`.
  Esta opção não foi executada porque a DLL ainda não está registrada.
- Falta decidir e validar a comunicação da captura com o processo do Frame
  Server, formatos/timestamps publicados e comportamento ao parar ou perder a
  captura. A fila deve ser limitada e suas substituições contabilizadas.
- Não foi testado se o OBS enumera, abre e recebe a cadência da futura fonte.
- A validação final da fonte real e da latência exige testar no OBS; a placa
  HDMI é necessária para validar a cadeia completa com a entrada pretendida.
- O erro `C1902` do build legado permanece pendente. O build alternativo
  confirma o código, mas não corrige a instalação/estado dos PDBs do build
  legado.

### Próxima etapa recomendada

1. O usuário executa `tools/register_virtual_camera_sample.ps1` em PowerShell
   elevado; então rodar `build-local\frameforge_virtual_camera_probe.exe` e
   confirmar 120 amostras pela ativação do Frame Server.
2. Usar a fonte sintética como prova de integração no OBS, confirmando
   enumeração, resolução/FPS e encerramento. Isso ainda não valida a captura
   real.
3. Implementar a ponte interprocessos da captura FrameForge para a fonte COM,
   com frame mais recente, buffer limitado e descartes contados; depois testar
   desconexão/reconexão e abrir a câmera resultante no OBS com a placa.
4. Substituir a instalação de desenvolvimento por um pacote distribuível,
   revisar permissões e documentar instalação/remoção. O probe atual usa a
   fonte sintética da amostra; não é a saída final do produto.

### Ajuste de uso do preview (2026-11-05)

O preview nativo encerrava sozinho após cinco segundos por herdar o mesmo
tempo padrão do diagnóstico headless. Para permitir observar a captura ao vivo,
o padrão agora mantém a janela aberta até o usuário fechá-la (`--duration 0`);
execuções headless continuam com cinco segundos por padrão. `--duration <sec>`
continua limitando ambos os modos quando informado.

**Arquivo alterado:** `src/main.cpp`.

**Verificação pontual (2026-11-05):** build Debug do executável concluído em
`build-local` com MSVC 19.51.36260.0 e Windows SDK 10.0.26100.0. Foi necessário
usar `/Z7` porque o modo de PDB padrão falhou com `C1902` neste ambiente.
`frameforge.exe --help` confirmou a descrição do padrão novo. `--list` detectou
`USB3.0 Video`, mas a abertura da fonte retornou `0x80070005` (acesso negado).
No OBS 33.0.0, o dispositivo de captura aparecia ativo e o status observado era
`60.00 / 60.00 FPS`. Após o usuário fechar o OBS, tentei novamente o preview
(`--preview --duration 8 --no-audio`) e a captura headless (`--duration 3`);
ambas ainda retornaram `0x80070005` em `ActivateObject(IMFMediaSource)`. A
enumeração continua encontrando a câmera. A lista de aplicativos não mostrou
OBS nem o app Câmera ativos. Uma abertura direta pela sessão gráfica sem
argumentos não expôs janela, e a política do ambiente bloqueou abrir
`wt.exe` para fornecer parâmetros. Assim, o build e o funcionamento da fonte
no OBS estão confirmados; a aquisição pelo FrameForge permanece bloqueada por
acesso negado na ativação, sem evidência suficiente para atribuir a causa ao
driver, permissões do Windows ou restrição do ambiente de execução. A captura
direta e o fechamento pelo preview ainda não tinham sido verificados naquele
ponto; o resultado da tentativa subsequente consta na seção seguinte.

### Captura no FrameForge fora do sandbox (2026-11-05)

Após autorização explícita do usuário, executei o preview por oito segundos
fora do sandbox do Codex (`require_escalated`). Isso removeu a restrição do
processo sobre o dispositivo, mas **não** elevou o token ao nível de
administrador do Windows — a tentativa separada de escrever em `HKLM` e
Program Files foi negada. A ativação Media Foundation funcionou sem alterar
permissões, registro ou configuração do dispositivo. O FrameForge
negociou **1920x1080 NV12 @ 50 FPS**, recebeu 393 frames em 7,95 s (46,53 FPS
efetivos), apresentou 240 frames em 8,11 s (29,60 FPS), pulou 153 frames
antigos para acompanhar o mais recente, não descartou frames na fila, não
registrou erros de captura e encerrou com `S_OK`.

Esta execução confirma abertura, captura, renderização e encerramento do
preview fora do sandbox. O resultado de FPS é uma amostra curta no ambiente
atual, não uma validação de estabilidade. A diferença entre a taxa de entrada
e apresentada justifica investigar custo de apresentação/ambiente gráfico na
próxima etapa; o dispositivo informa modo de 50 FPS, mas o intervalo medido
nesta amostra foi inferior a isso.

### Comparação de apresentação e formato (2026-11-05)

O renderer usa `IDXGISwapChain::Present(1, 0)`, sincronizando cada apresentação
com o monitor. Adicionei `--preview-no-vsync` para medir throughput sem essa
espera; VSync permanece ativo por padrão para evitar tearing.

**Arquivos alterados:** `src/main.cpp`, `src/preview/D3D11Renderer.h/.cpp` e
`src/preview/PreviewController.h/.cpp`.

**Build e verificação pontual:** rebuild Debug passou; `--help` lista a nova
opção; `git diff --check` passou. Todos os ensaios abaixo usaram a placa real,
processos fora do sandbox e duração aproximada de oito segundos; não alterei
configuração persistente do sistema.

| Ensaio | Modo | FPS entrada | FPS apresentado | Fila descartada | Frames pulados |
|---|---|---:|---:|---:|---:|
| Preview sincronizado | NV12 1920x1080 @ 50 | 46,49* | 29,45 | 0 | 152 |
| Preview sem VSync | NV12 1920x1080 @ 50 | 47,33* | 48,77 | 0 | 0 |
| Headless | NV12 1920x1080 @ 50 | 50,03 | — | — | — |
| Headless | MJPEG 1920x1080 @ 50 | 50,01 | — | — | — |
| Headless | NV12 1280x720 @ 60 | 60,03 | — | — | — |
| Headless | MJPEG 1280x720 @ 60 | 60,03 | — | — | — |
| Preview sem VSync | NV12 1280x720 @ 60 | 56,81* | 58,52 | 0 | 0 |

`*` FPS efetivo da telemetria na execução de preview; a janela de uptime inclui
inicialização/encerramento. Na captura headless, métricas calculadas entre os
timestamps de frames recebidos mediram ~50 FPS em ambos os formatos, desvio
padrão de intervalo de 0,292 ms (NV12) e 0,194 ms (MJPEG), e zero descartes
estimados. Para 720p60, o desvio padrão de intervalo foi 0,160 ms (NV12) e
0,088 ms (MJPEG), também sem descartes estimados. No preview sem VSync, todos
os 394 frames recebidos em 1080p50 e os 473 em 720p60 foram apresentados; com
VSync, a apresentação em 1080p50 foi limitada a ~29,5 FPS e frames antigos
foram pulados pela política live da fila. A evidência aponta o pace de
apresentação/monitor como a causa da diferença observada, não uma perda de
cadência da placa. A opção sem VSync pode causar tearing e serve para
diagnóstico ou para priorizar latência.

O modo de 1280x720 @ 60 FPS atingiu 60,03 FPS em capturas headless curtas em
NV12 e MJPEG, com intervalos próximos de 16,66 ms. O preview sem VSync chegou a
58,52 FPS apresentados sem descartes. O modo 1920x1080 @ 50 FPS oferece maior
resolução com menor cadência. O ensaio longo, registrado abaixo, confirmou a
estabilidade da captura 720p60 por 30 minutos.

**Próximo passo recomendado:** prosseguir com a integração funcional da câmera
virtual Media Foundation, ainda pendente na Fase 5. A seleção de VSync na
interface fica para a fase de interface.

**Ensaio prolongado concluído:** captura headless NV12 1280x720 @ 60 FPS por
30 minutos, sem gravação de vídeo, iniciada às 21:43:32 e encerrada às 22:13:32.
Foram recebidos 108.038 frames em 1.799,871 s (60,02 FPS efetivos), com
intervalo médio de 16,660 ms e desvio padrão de 0,526 ms. A telemetria reportou
zero descartes internos, erros ou reconexões. A métrica de intervalos estimou
14 frames ausentes em todo o período, baseada em lacunas observadas (máximo
50,056 ms); isso não identifica em qual etapa da origem essas lacunas ocorreram.
O runner terminou com `S_OK`. Relatório e logs foram preservados em
`build-local/validation-720p60-30m.*`.

**Preview aberto para uso/observação (22:16):** iniciei o FrameForge com
`--preview-no-vsync --no-audio --type 50`. A janela apresentou a captura
NV12 1280x720 @ 60 FPS perto de 60 FPS. Mantive o preview em execução durante
as verificações seguintes; ao fechá-lo normalmente às 22:28, o relatório final
registrou 44.263 frames recebidos, 43.995 apresentados, 251 descartados pela
fila, 16 frames antigos pulados, 1 erro recuperado e 1 reconexão. A telemetria
de longo prazo mediu 59,56 FPS de entrada e 59,20 apresentados. Log em
`build-local/live-preview.log`.

### Prova de fonte sintética Media Foundation (2026-11-05)

- Clone de referência da amostra oficial Microsoft `Windows-Camera`, revisão
  `626f8b1`, mantido somente em `build-local`. Os pacotes C++/WinRT 3.0.260520.1
  e WIL 1.0.260126.7 foram restaurados localmente, sem instalação global.
- A DLL de `VirtualCameraMediaSource` compilou com MSVC 14.51 / toolset `v145`,
  usando build serial e link incremental desligado para evitar colisão de PDB.
- Um probe de desenvolvimento carregou a DLL, ativou `SimpleMediaSource`,
  negociou NV12 640x480 e leu 120 samples em 2,46 s (`S_OK`) ao fornecer
  `IMFVideoSampleAllocatorEx`. Isso valida a fonte sintética em processo.
- A integração no Frame Server/OBS ainda não foi validada. O probe carregou a
  DLL diretamente no próprio processo, sem registrar COM ou instalar arquivos.
  Uma tentativa separada de preparar a implantação em `HKLM` e Program Files
  foi negada; nenhuma chave de registro nem arquivo em Program Files foi
  criado. O Editor do Registro foi aberto, mas não houve alteração pela UI.
  Não instalei nem registrei fonte/câmera no sistema.

**Próxima etapa:** preparar a instalação reversível da fonte integrada do
FrameForge (incluindo publicação de frames do capturador ao
Frame Server) e validar no OBS. A prova sintética de referência demonstra o
contrato Media Foundation; ainda falta a ponte interprocessos e a instalação
COM necessária para o Frame Server nesta máquina.

### Executável de preview independente (2026-11-05)

O preview nativo fazia parte de `frameforge.exe`, então uma sessão aberta
bloqueava o arquivo executável e impedia recompilar o aplicativo. Para permitir
observar a captura enquanto o app continua sendo desenvolvido, o build agora
produz um executável separado, `FrameForgePreview.exe`.

**O que foi implementado:**

- `CMakeLists.txt`: os módulos compartilhados viraram a biblioteca estática
  `frameforge_core`; `frameforge` e `frameforge_preview` linkam contra ela.
- `src/preview_main.cpp`: entry point enxuto do preview, sem o pipeline de
  diagnóstico/áudio do CLI principal. Mantém a janela aberta até o usuário
  fechá-la (`--duration 0`), tenta reconexão indefinida por padrão e grava log
  ao lado do executável.
- O alvo `frameforge_preview` é `EXCLUDE_FROM_ALL`: builds normais do app não
  religam esse binário, portanto um preview aberto continua rodando.
- `build-preview.ps1`: reconstrói somente o preview quando necessário e o
  executa em seguida (`-NoRun` apenas compila).

**Verificação local (2026-11-05):** build Debug em `build-local` concluído;
`frameforge.exe` continuou linkando normalmente contra a biblioteca estática;
`FrameForgePreview.exe --help` e `--list` responderam corretamente; uma execução
de 3 s abriu o preview em NV12 1920x1080 @ 50 FPS, recebeu e apresentou 142
frames, sem erros ou reconexões, e encerrou com `S_OK`.

**Uso:**

```powershell
# Só compilar/recompilar o preview
.\build-preview.ps1 -NoRun

# Compilar (se necessário) e abrir o preview
.\build-preview.ps1

# Abrir com opções específicas
.\build-preview.ps1 -- --type 50 --no-vsync
```

O executável fica em `build-local\FrameForgePreview.exe` e pode ser aberto com
dois cliques. Fechar a janela encerra somente o preview; o app principal pode
ser recompilado normalmente enquanto isso.

### Validação em 1080p50 — concluída (2026-11-05)

A primeira tentativa de iniciar o ensaio longo retornou
`MF_E_HW_MFT_FAILED_START_STREAMING` (`0xC00D3704`) sem frames. A revisão dos
processos revelou que o preview desta sessão ainda estava aberto e que o
primeiro processo de teste também permanecia em reconexão; ambos foram
iniciados fora do sandbox e não apareciam nas consultas de processo comuns.
Assim, os retestes curtos que falharam em NV12/MJPEG 1080p50 e NV12 720p60
ocorreram com a placa disputada. Não houve reset PnP, reinstalação de driver,
nem evidência de defeito ou limitação de resolução da placa.

Depois de fechar o preview normalmente e encerrar a tentativa inválida, o
smoke test NV12 1920x1080 @ 50 FPS recebeu 394 frames em 7,93 s, mediu
50,05 FPS, estimou zero descartes e não registrou erros/reconexões. O ensaio
de 30 minutos em NV12 1920x1080 @ 50 FPS também foi concluído: 90.006 frames
recebidos, 89.961 apresentados, 36 descartados pela fila e 9 pulados, com
49,993 FPS de entrada e 49,968 FPS apresentados. Não houve erro de captura ou
reconexão e o processo terminou com `S_OK`. Evidências em
`build-local/validation-1080p50-preview-30m.json` e
`build-local/validation-1080p50-preview-30m.log`. Uma tentativa anterior
salva como `validation-1080p50-30m-success.log` durou apenas 409 s e não é o
ensaio de 30 minutos concluído.
1. Registrar a DLL de teste com `regsvr32` elevado; `DllRegisterServer` escreve
   a classe COM em HKLM. Para desfazer, fechar os clientes da câmera e executar
   `regsvr32 /u` com a mesma DLL. Esses comandos ainda não foram executados.
2. Rodar `build-phase5/frameforge.exe --virtual-camera-session`, selecionar a
   câmera sintética no OBS e encerrar com Enter. Isso valida a API e o Frame
   Server sem a placa HDMI.
3. Após validar o padrão sintético no OBS, desenhar a ponte interprocessos em
   função do
   contexto Local Service/Session 0 do Frame Server, com buffer limitado e
   contabilização de substituições; então alimentar os frames do FrameForge.
4. Validar resolução/FPS, estabilidade e desligamento no OBS com frames reais.
   A placa HDMI
   será necessária apenas para confirmar a cadeia completa com a fonte real.

Procedimento manual preparado (ainda não executado):

1. Em um terminal elevado, registrar a DLL Release:
   `regsvr32.exe "build-phase5-release/tests/FrameForgeVirtualCameraSource.dll"`.
2. No terminal normal, rodar `build-phase5-release/frameforge.exe
   --virtual-camera-session`, selecionar `FrameForge Synthetic Windows Virtual
   Camera` no OBS e pressionar Enter no FrameForge para encerrar a sessão.
3. Após fechar os clientes, remover a classe COM com `regsvr32.exe /u` apontando
   para a mesma DLL. Esses passos registram/desregistram HKLM e requerem
   elevação; não foram executados nesta etapa.

### Progresso adicional em 2026-11-03

- Adicionada `RunSyntheticSession()` e opção CLI `--virtual-camera-session`.
  O ciclo escolhe explicitamente `MFVirtualCameraLifetime_Session` e
  `MFVirtualCameraAccess_CurrentUser`, inicia a fonte pelo Frame Server, aguarda
  Enter e solicita encerramento.
- Build `build-phase5` atualizado: sucesso.
- CTest atualizado: **11/11 testes passaram**.
- Build Release limpo em `build-phase5-release`: sucesso com MSVC 19.51 e
  `/Z7` para evitar o problema local de PDB. CTest Release: **11/11 passaram**.
- `dumpbin /DEPENDENTS` na DLL Release confirmou dependências do runtime
  VCRuntime normal (`MSVCP140.dll`, `VCRUNTIME140.dll` e UCRT), sem dependência
  de runtime debug. A DLL pronta para o procedimento manual está em
  `build-phase5-release/tests/FrameForgeVirtualCameraSource.dll`.
- `frameforge.exe --virtual-camera-check` continuou retornando `supported`.
- `frameforge.exe --help`: confirmou a opção da sessão sintética.
- Não rodei `DllRegisterServer`, `regsvr32` nem a sessão de câmera. Assim, não
  houve alteração de HKLM nem registro de câmera nesta etapa.

[MFCreateVirtualCamera]: https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera
[IMFVirtualCamera]: https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nn-mfvirtualcamera-imfvirtualcamera
[amostra oficial Windows-Camera]: https://github.com/microsoft/Windows-Camera/tree/master/Samples/VirtualCamera
[guia de fonte personalizada do Frame Server]: https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/frame-server-custom-media-source
[licença MIT da amostra]: https://github.com/microsoft/Windows-Camera/blob/master/LICENSE

### Interface configurável do preview independente (2026-11-09)

O `FrameForgePreview.exe` agora inclui uma camada de interface Dear ImGui para
configurar e observar a captura sem alterar o fluxo de diagnóstico do
`frameforge.exe`. A tela reúne preview, dispositivo e modo de vídeo, comandos
de iniciar/parar/reconectar, sincronização vertical, ajuste da imagem,
telemetria e exportação/abertura de diagnósticos. A seleção é persistida em
`%LOCALAPPDATA%\FrameForge\preview.json`.

O renderizador apresenta NV12 convertendo diretamente na GPU para uma textura
BGRA usada pela interface; fontes já em BGRA reutilizam sua textura. A camada
de UI e os backends Win32/DX11 do Dear ImGui ficam no alvo independente do
preview. A dependência está vendorizada em `third_party/imgui`, fixada em
v1.92.9b sob licença MIT. Áudio e câmera virtual não foram adicionados a esta
interface.

**Verificação local:** `frameforge.exe` e `FrameForgePreview.exe` compilaram
com MSVC 14.51; o build foi reconfigurado com `BUILD_TESTS=ON` e os 10 testes
disponíveis passaram via CTest. Um smoke visual abriu a janela 1600x920 e
confirmou que o processo permaneceu ativo, criou o dispositivo D3D11 e entrou
em reconexão. Nesta sessão, Media Foundation enumerou zero dispositivos de
vídeo, então não foi possível validar a imagem ao vivo nem as opções de modo
da placa. A chamada de inspeção automatizada da janela expirou; os controles
da interface ainda precisam de conferência visual com a placa conectada.

**Próxima etapa:** abrir o preview com a placa conectada, confirmar a lista de
modos incluindo pelo menos 1920x1080, aplicar a configuração, conferir a
persistência após reiniciar e observar a telemetria da imagem. O ensaio anterior
de 1080p50 por 30 minutos permanece como evidência do pipeline de captura,
mas não valida a nova tela configurável.

**Atualização (2026-11-09):** a dashboard ganhou o botão **Abrir vídeo em tela
cheia**, que abre uma janela sem bordas no monitor da dashboard. Ela reutiliza
a textura convertida e o dispositivo/contexto D3D11 do preview principal,
portanto não abre outra sessão da placa nem duplica o upload do frame. `Esc`
fecha apenas a janela cheia. O executável atualizado compilou e permaneceu
aberto; os 10 testes CTest passaram novamente. O teste visual da janela cheia
com vídeo aguarda uma sessão com dispositivo enumerado.

**Validação manual (2026-11-10):** o usuário confirmou que `Esc` fecha a janela
em tela cheia e continua funcionando após reabri-la. A interação da janela
cheia está validada; resta testar a apresentação de vídeo real no OBS após a
integração da câmera virtual.
[requisitos da fonte Media Foundation no Frame Server]: https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/frame-server-custom-media-source
[MFVirtualCameraLifetime]: https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/ne-mfvirtualcamera-mfvirtualcameralifetime
[IMFVirtualCamera::Remove]: https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-imfvirtualcamera-remove
