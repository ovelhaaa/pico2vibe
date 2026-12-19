# UI-3 — LumniVibe: Real-Time Optical Telemetry

- **Identidade visual**: **LumniVibe** (nome técnico e identificadores VST3 Beta 1 preservados como `pico2vibe` / `pico2vibe.vst3`, `P2vb` / `P2vc`)
- **Base congelada de DSP**: `M5.2` (`LUMNIVIBE_BETA1_BREFIT_V1`, calibração `B_REFIT` / `cand_b_refit`, fingerprint `a13b23431654e7ab`)
- **Escopo**: Canal de telemetria óptica lock-free estritamente observacional conectando a luminosidade física efetiva da lâmpada virtual do motor `B_REFIT` à composição fotorrealista da UI-2 em 60 Hz, correção do mecanismo de acumulação de repaints sub-threshold, preparação de contrato para a futura etapa **UI-4 — Optical Lab**, testes automatizados, benchmarks e evidências visuais/diagnósticas reais.
- **Integridade do freeze**: **zero alterações** em `src/dsp/`, `docs/regression/m5-2/`, parâmetros APVTS (20 DSP / 24 totais), presets de fábrica (12), voicings (16) ou identificadores VST3.

---

## 1. Auditoria do modelo óptico (`M5.2` / `B_REFIT`)

O núcleo DSP congelado em [`src/dsp/optical_model.hpp`](../src/dsp/optical_model.hpp), [`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp) e [`src/dsp/production_optical_calibration.hpp`](../src/dsp/production_optical_calibration.hpp) já mantém e expõe via `Vibe::optical_frame(int lane)` (`src/dsp/vibe_core.hpp:1424`) toda a cadeia óptica física necessária, sem requerer modificações em `src/dsp/`:

```text
EffectLFO::processSample(..., reference=true)
  ↓  lfo.phase_left() / phase_right() ∈ [0, 1)  (host-locked double ou acumulador 32-bit)
reference_excitation(phase) ∈ [0, 1]            (LUT 257 pts: 0.5 · (1 - cos(2πp)))
  ↓  frame_.drive ∈ [0, 1]                      (bias/drive B_REFIT + regionPower sobre sweep_min..sweep_max)
power = frame_.drive * frame_.drive             (excitação de potência do filamento)
  ↓  temperature_ ∈ [0, 1]                      (1-pole térmico assimétrico: 28.8 ms atk / 86.8 ms rel × lamp_lag)
frame_.brightness = lookup(brightness_, T)      (emissão T^1.5 via LUT 65 pts, nativamente ∈ [0, 1])
  ↓  light_[i] ∈ [0, 1]                         (4 células CdS DAFx-19: 3.0 ms atk / 12.0 ms rel)
frame_.resistance[0..3] (Ω)                     (curva log-condutância + tolerância ±1.2%, seed=1)
```

### Relação com a calibração congelada `B_REFIT`

| Parâmetro (`B_REFIT` / `cand_b_refit`) | Valor | Papel no estado observado |
|---|---:|---|
| `lampAttack` | `0.02880 s` | Constante de aquecimento do filamento (`× lamp_lag`) |
| `lampRelease` | `0.08680 s` | Constante de resfriamento (`× lamp_lag`, ~3,01× mais lenta) |
| `lampGamma` | `1.50000` | Expoente de emissão `brightness = temperature^1.5` |
| `lampBias` | `0.4214146236` | Ponto quiescente do acionamento da lâmpada |
| `intensityBias` | `0.0539323256` | Deslocamento de bias proporcional a `Depth` |
| `lampDrive` | `0.9713332182` | Ganho de modulação sobre a excitação do LFO |
| `ldrAttack` / `ldrRelease` | `0.003 s` / `0.012 s` | Inércia assimétrica das 4 células CdS |
| `regionPower` | `2.5428810396` | Mapeamento não linear `sweep_min..sweep_max → drive` |
| `tolerance` | `0.012` (`seed=1`) | Variação unitária entre células LDR |
| `cells[0..3]` | `kDafxCells[0..3]` | Médias `405k / 233k / 290k / 240k Ω` (DAFx-19 Tabela 1) |

### Frequência de atualização interna

- `OpticalModel::process_sample()` é atualizado **a cada amostra** dentro de `Vibe::out()` (44,1 / 48 / 96 / 192 kHz).
- `optical_user` é suavizado por amostra (`control_smoothing_hz = 18 Hz`; `26 Hz` em `FastRotaryVibe`).
- `lamp_lag` é reaplicado aos modelos térmicos a cada 32 amostras (`(sample_index % 32) == 0`).

### Variável escolhida para a luminosidade da câmara

- **Variável selecionada**: `dsp->vibes[activeSlot].optical_frame(0).brightness` (`OpticalModel::frame().brightness` da lane `0`, `reference_lamp`).
- **Justificativa**:
  1. Representa diretamente a emissão luminosa efetiva do filamento após o modelo de potência (`drive²`), inércia térmica assimétrica (`temperature_`) e lei de emissão (`temperature^1.5`).
  2. Não utiliza a fase nem a forma de onda crua do LFO como substituto visual.
  3. Usa a lane primária (`reference_lamp`) em vez de média L/R para evitar cancelamento de fase quando `stereo_width > 0`, manter consistência entre layouts mono e estéreo e preservar alinhamento com `transportPhase` / `Phase Lock`.
  4. A lane secundária (`studio_lamp`: `rightLampBrightness`, `rightLampDrive`, `rightLfoPhase`) é igualmente exportada no snapshot para a futura etapa **UI-4 — Optical Lab**.

---

## 2. Normalização e conversão para alpha

| Campo publicado | Domínio interno | Conversão / sanitização |
|---|---|---|
| `lampBrightness` | `[0.0f, 1.0f]` (`OpticalFrame::brightness`) | **Identidade linear** + sanitização de não finitos para `0.0f` + clamp `[0.0f, 1.0f]` |
| `rightLampBrightness` | `[0.0f, 1.0f]` (`optical_frame(1).brightness`) | Identidade linear + sanitização + clamp `[0.0f, 1.0f]` |
| `lampDrive` / `rightLampDrive` | `[0.0f, 1.0f]` (`OpticalFrame::drive`) | Identidade linear + sanitização + clamp `[0.0f, 1.0f]` |
| `lfoPhase` / `rightLfoPhase` | `[0.0f, 1.0f)` (`OpticalFrame::phase`) | Sanitização + wrap para `[0.0f, 1.0f)` |
| `ldrResistanceOhms[0..3]` | `Ω` (`OpticalFrame::resistance[0..3]`) | Publicado bruto; valores não finitos/≤0 substituídos por `kDafxMaxOhms[i]` |
| `ldrConductance[0..3]` | `[0.0f, 1.0f]` (derivado no leitor) | `clamp(log(actualMaxR[i] / R[i]) / log(kDafxMaxOhms[i] / kDafxMinOhms[i]), 0.0f, 1.0f)` |

- A composição gráfica permanece **estritamente linear em alpha**: `alpha = normalizedLampBrightness` (`0.0f` em bypass).
- Nenhuma normalização automática por ciclo/preset, nenhuma curva de gamma artificial e nenhum esticamento para 0–100% foram introduzidos. Em `Classic Uni-Vibe`, por exemplo, a excursão real medida permanece `[0.2819, 0.7413]`.
- `actualMaxR[i]` é capturado diretamente de `optical_frame(0).resistance[i]` logo após `prepare()`/`reset()` no construtor e em `prepareToPlay()`, garantindo que o estado escuro inicial mapeie exatamente para `0.0f` em condutância normalizada.

---

## 3. Arquitetura de telemetria thread-safe

Canal unidirecional implementado em [`plugin/juce/OpticalTelemetry.h`](../plugin/juce/OpticalTelemetry.h):

```text
Vibe::optical_frame(0/1)  [thread de áudio, frozen M5.2 B_REFIT]
        │
        ▼  publish() ao final de processBlock() / prepareToPlay()
OpticalTelemetryChannel   [alignas(64), SPMC atomic seqlock C++17 data-race-free]
        │
        ▼  read() na message thread (cálculo log de LDR apenas no leitor)
Pico2VibeAudioProcessorEditor::timerCallback()  [60 Hz, 16 ms]
        │
        ▼  OpticalChamberComponent::setVisualState()
Composição linear OFF (100%) + ON (alpha = lampBrightness ou 0 em bypass)
```

### Garantias de segurança em tempo real (C++17)

- **Sem seqlock ingênuo com campos não atômicos**: *todos* os campos compartilhados do payload são `std::atomic<float>` ou `std::atomic<uint32_t>` (verificados em tempo de compilação com `static_assert(is_always_lock_free)`).
- **`publish()` wait-free / O(1)**: zero mutexes, zero alocações, zero loops, zero I/O, zero logging e zero `log()`/divisões na thread de áudio. Escreve com `std::atomic_thread_fence(std::memory_order_release)` e incrementa `sequence` (par = estável, ímpar = escrita em curso).
- **`read()` limitado (SPMC)**: até 16 tentativas de leitura coerente com `memory_order_acquire`; re-sanitiza na saída como defesa em profundidade e calcula `ldrConductance[0..3]` exclusivamente fora da thread de áudio.
- **Zero acoplamento reverso**: a UI nunca escreve, reseta ou modula o estado óptico do DSP; também não existe LFO paralelo nem suavização extra na interface.
- **Publicação**: uma vez ao final de `processBlock()` (e no retorno antecipado de callback zero-length), além de `prepareToPlay()` e inicialização a frio no construtor.

---

## 4. Taxa de atualização da interface (`PluginEditor`)

- [`plugin/juce/PluginEditor.h`](../plugin/juce/PluginEditor.h) / [`.cpp`](../plugin/juce/PluginEditor.cpp) mantêm um único `juce::Timer` em **~60 Hz (`16 ms`)**:
  - **Câmara óptica**: atualizada em todo tick (**60 Hz**), suficiente para acompanhar suavemente até a faixa máxima manual de `12 Hz` (5+ quadros por ciclo).
  - **Medidores estéreo (`StereoMeterComponent`)**: atualizados a cada 2º tick (**30 Hz**), preservando exatamente a balística `kDecay = 0.82f` existente.
  - **Demais controles estáticos (`presetBox`, `A/B`, `tempo_sync`, `hostBpm`, `bypass`)**: checagem leve (~ns) protegida por *change guards* — zero repaints redundantes quando inalterados.
- Inicialmente foi avaliado `juce::MultiTimer` (`16 ms` + `33 ms`), porém nos testes detectou-se que a fila `TimerThread` do JUCE priorizava o timer de `16 ms` durante `callPendingTimersSynchronously()` antes de alcançar o timer de `33 ms`. A adoção de um único `Timer` de `16 ms` com divisor de 2× para os medidores simplificou a arquitetura, reduziu o overhead de `SpinLock`/fila do SO e garantiu comportamento 100% determinístico.

---

## 5. Correção do mecanismo de repaint (`OpticalChamberComponent`)

Durante a revisão da UI-2, identificou-se que `OpticalChamberComponent` comparava o novo alpha com `prevEffective` (o valor recebido na chamada anterior, mesmo quando nenhum repaint havia sido solicitado). Uma sequência de pequenos incrementos `< 1/512` podia variar substancialmente a luminosidade sem nunca disparar `repaint()`.

**Correção aplicada** em [`plugin/juce/ui/OpticalChamberComponent.h`](../plugin/juce/ui/OpticalChamberComponent.h) e [`.cpp`](../plugin/juce/ui/OpticalChamberComponent.cpp):

- Passou-se a comparar `shouldRepaintForAlphaChange(lastRequestedRepaintAlpha, nextEffective)` em `setLampBrightness()`, `setBypassed()` e `setVisualState()`.
- `requestVisualRepaint()` atualiza `lastRequestedRepaintAlpha`, incrementa `repaintRequestCount` e chama `repaint()`.
- `paint()` sincroniza `lastPaintedAlpha = alpha` e `lastRequestedRepaintAlpha = alpha`.
- O estado padrão inicial de `OpticalVisualState` passou de `0.72f` para `0.0f` (alinhado ao estado frio inicial do DSP antes do primeiro processamento).
- Preservados: threshold `1/512`, disparo exato nos extremos `0.0f` e `1.0f`, `BinaryData`, `ImageCache`, proporção, clip path e zero alocações em `paint()`.

**Verificação automatizada** (`testRepaintOptimizationAndSubThresholdRamp`):
- Rampa ascendente de 800 passos × `+0.0005f` (`0.10 → 0.50`): **`200` repaints** (antes: `0`!), luminosidade real medida no bulbo subindo de **`38.224`** para **`49.7808`**.
- Rampa descendente de 800 passos × `-0.0005f` (`0.50 → 0.10`): **`200` repaints**.
- Delta isolado `< 1/512`: `0` repaints.
- Entrada/saída de bypass: `1` repaint na entrada, `0` repaints enquanto bypassed mesmo com o DSP variando, `1` repaint na saída.

---

## 6. Bypass, transporte, suspensão e ciclo de vida do editor

| Cenário | Comportamento verificado |
|---|---|
| **Bypass ativo** | Câmara visualmente apagada (`effectiveAlpha = 0.0f`); o estado óptico interno continua evoluindo e publicando telemetria; ao desativar o bypass a interface recupera imediatamente o estado real ao vivo. |
| **Áudio silencioso (host processando)** | A lâmpada continua oscilando normalmente enquanto `processBlock()` é chamado. |
| **Processamento suspenso (host para `processBlock`)** | `publicationCount` permanece estacionário e a interface mantém o último estado válido, sem inventar ciclos ópticos fictícios. |
| **Tempo Sync / Phase Lock** | Acompanha BPM do host, BPM Fallback, parada/retomada de transporte, loop/seek, saltos abruptos de BPM e alternância manual ↔ sync (flags `tempoSynced` e `phaseLocked` refletidas no snapshot). |
| **Editor fechado / reaberto** | Zero impacto no áudio. Ao reabrir, `syncUiFromProcessorNow()` recupera imediatamente o estado óptico mais recente antes do primeiro `paint()`. |
| **Múltiplas instâncias** | Cada `Pico2VibeAudioProcessor` possui seu próprio `OpticalTelemetryChannel`; instâncias em rates diferentes permanecem completamente independentes. |

---

## 7. Resultados dos testes e regressão

| Suíte / Ferramenta | Escopo | Resultado |
|---|---|---|
| Build `build/ui-3/vst` (Ninja + GCC 14.2.0 Release, `--parallel 2`) | `LumniVibeAssets`, `pico2vibe.vst3`, 12 testes JUCE, `optical_telemetry_capture`, `m4_benchmark` | **Sucesso** (zero warnings em arquivos novos/modificados) |
| `ctest --test-dir build/m5-2/desktop --output-on-failure` | 35 testes DSP desktop congelados | **35/35 aprovados** (`306,86 s`) |
| `production_b_refit_equivalence_test` vs `docs/regression/m5-2/` & `g_studio_b_refit_ref.bin` | 78 casos + manifest (14 casos) | **78/78 aprovados** (`worst_max_abs_err=0`, `worst_baseline_bin_err=0`, `AUDIO_EQ_DIFF=NONE`) |
| `ctest --test-dir build/ui-3/vst --output-on-failure` | 12 suítes JUCE (`juce_plugin_smoke_test`, `host_sync_invariance_test`, `host_phase_convergence_test`, `host_transport_discontinuity_test`, `preset_transition_test`, `mono_layout_test`, `bypass_transition_test`, `automation_stress_test`, `state_restore_stress_test`, `realtime_allocation_test`, `production_calibration_test`, `optical_telemetry_test`) | **12/12 aprovados** (`131,23 s`) |
| `pluginval.exe` strictness 8 headless (seed `0x7f78bbf`) | `build/ui-3/pluginval/headless.log` | **SUCCESS** (`exit 0`) |
| `pluginval.exe` strictness 8 com GUI (seed `0x7f78bbf`) | `build/ui-3/pluginval/gui.log` | **SUCCESS** (`exit 0`) |

### Detalhamento de `optical_telemetry_test`

- **Fidelidade `B_REFIT`**: equivalência contra `Vibe` standalone em `Classic Uni-Vibe` (`[0.281937, 0.741265]`, `rise=0.0019791`, `fall=0.00168619`, excursão com `Lamp Lag` `0.35 / 2.50 = 0.315958 / 0.149045`), `Depth=0` constante em DC bias (comprova ausência de LFO independente).
- **Varredura de frequências (atenuação térmica passa-baixas do filamento)**:
  - `0.02 Hz`: `[0.144551, 0.869004]` (`exc = 0.724453`) — acumula repaints normalmente.
  - `0.5 Hz`: `[0.150893, 0.866637]` (`exc = 0.715744`)
  - `1 Hz`: `[0.169487, 0.859738]` (`exc = 0.690252`)
  - `3 Hz`: `[0.275603, 0.804728]` (`exc = 0.529125`)
  - `6 Hz`: `[0.381812, 0.725414]` (`exc = 0.343602`)
  - `12 Hz`: `[0.464426, 0.653069]` (`exc = 0.188644`)
- **Invariância sonora bit a bit (`16.384` frames estéreo, `memcmp == 0`)**:
  1. Sem editor aberto (`referência`).
  2. Com editor aberto + polling de telemetria + snapshots.
  3. Com abertura e fechamento repetidos do editor durante o processamento.
  4. Com leitura concorrente intensiva em thread dedicada (**`158.764` leituras**, zero valores inválidos/torn).
- **Nota sobre `PluginSmokeTest.cpp`**: após a UI-2 introduzir 7 snapshots de raster `1681×936` antes da linha 770, o primeiro disparo do `TooltipWindow` interno do JUCE (123 ms) passou a poder atingir o limite de `100 ms` de `TimerThread::callTimers()` (`juce_Timer.cpp:112`), fazendo um único `Timer::callPendingTimersSynchronously()` retornar antes do timer do editor (reproduzido inclusive no binário inalterado da UI-2). `refreshEditor()` em [`plugin/juce/PluginSmokeTest.cpp`](../plugin/juce/PluginSmokeTest.cpp) foi ajustado para executar duas chamadas consecutivas de `callPendingTimersSynchronously()`, eliminando a starvation de teste.

---

## 8. Benchmarks e overhead

Comparação `m4_benchmark` executada sequencialmente na mesma sessão (UI-2 vs UI-3, 66 configurações):

| Métrica | Resultado |
|---|---:|
| Delta mediano global `m4_benchmark` (UI-3 vs UI-2, 66 configs) | **`+0,35%`** (dentro do jitter normal do SO) |
| Custo isolado `OpticalTelemetryChannel::publish()` | **`16,77 ns/bloco`** |
| Custo amortizado @ buffer `128` frames | **`0,13 ns/frame`** |
| Custo amortizado @ buffer `256` frames | **`0,07 ns/frame`** |
| Alocações em tempo real (`realtime_allocation_test`) | **`0`** |
| Latência reportada ao host (`getLatencySamples()`) | **`0` amostras** |
| `sizeof(DspState)` | **`13.496 B`** (`+0 B`) |
| `sizeof(Pico2VibeAudioProcessor)` | **`1.408 B`** (inclui canal alinhado a 64 B) |
| Custo de `paint()` software da câmara (`100%` / `200%`) | **`3.948,74 µs`** / **`3.956,38 µs`** (`23,69%` / `23,74%` do orçamento de 60 Hz) |

*Nota*: o tempo de `paint()` acima foi medido com o renderer software `createComponentSnapshot()` reamostrando os PNGs de `1681×936` com `highResamplingQuality`. Em DAWs com aceleração gráfica ou quando o delta é `< 1/512` / em bypass, o custo efetivo é ainda menor.

---

## 9. Evidências visuais e trace diagnóstico (DSP real)

Todos os artefatos em [`docs/screenshots/ui-3/`](screenshots/ui-3/) foram capturados a partir do processamento real do `Pico2VibeAudioProcessor` (`B_REFIT`) e do `Pico2VibeAudioProcessorEditor` (zero animação senoidal artificial):

| Cenário | GIF animado | Keyframe (1000×480) | Faixa `lamp_brightness` (CSV) | Faixa `ui_alpha` (CSV) | `ldr0_cond` (CSV) |
|---|---|---|---|---|---|
| Modulação lenta (`0.25 Hz`, 4,0 s @ 25 fps) | [`ui3-mod-slow.gif`](screenshots/ui-3/ui3-mod-slow.gif) | [`keyframe-slow.png`](screenshots/ui-3/keyframe-slow.png) | `[0.0856, 0.8828]` | `[0.0856, 0.8828]` | `[0.0239, 0.8317]` |
| Modulação intermediária (`1.2 Hz`, Classic Uni-Vibe, 3,0 s @ 25 fps) | [`ui3-mod-medium.gif`](screenshots/ui-3/ui3-mod-medium.gif) | [`keyframe-medium.png`](screenshots/ui-3/keyframe-medium.png) | `[0.1648, 0.7357]` | `[0.1648, 0.7357]` | `[0.0629, 0.6344]` |
| Modulação rápida (`6.0 Hz`, 2,0 s @ 50 fps) | [`ui3-mod-fast.gif`](screenshots/ui-3/ui3-mod-fast.gif) | [`keyframe-fast.png`](screenshots/ui-3/keyframe-fast.png) | `[0.0884, 0.7769]` | `[0.0884, 0.7769]` | `[0.0211, 0.6856]` |
| Tempo Sync (`120 BPM`, `1.0 beat/cycle`, `Phase Lock ON`, 3,0 s @ 25 fps) | [`ui3-tempo-sync.gif`](screenshots/ui-3/ui3-tempo-sync.gif) | [`keyframe-tempo-sync.png`](screenshots/ui-3/keyframe-tempo-sync.png) | `[0.1475, 0.7881]` | `[0.1475, 0.7881]` | `[0.0535, 0.7010]` |
| Mudança de Rate (`0.5 → 2.0 → 6.0 Hz`, 4,0 s @ 25 fps) | [`ui3-rate-change.gif`](screenshots/ui-3/ui3-rate-change.gif) | [`keyframe-rate-change.png`](screenshots/ui-3/keyframe-rate-change.png) | `[0.1475, 0.8103]` | `[0.1475, 0.8103]` | `[0.0535, 0.7323]` |
| Toggle de Bypass (ativo → ON → OFF, 3,6 s @ 25 fps) | [`ui3-bypass-toggle.gif`](screenshots/ui-3/ui3-bypass-toggle.gif) | [`keyframe-bypass-on.png`](screenshots/ui-3/keyframe-bypass-on.png) | `[0.1495, 0.8002]` | `[0.0000, 0.8002]` | `[0.0544, 0.7192]` |

- **Trace CSV completo (540 linhas, gerado offline fora da thread de áudio)**: [`optical-telemetry-trace.csv`](screenshots/ui-3/optical-telemetry-trace.csv), contendo `scenario, frame, sample_pos, time_sec, lfo_phase, lfo_excitation, lamp_drive, lamp_brightness, ui_alpha, bypassed, ldr0_ohms..ldr3_ohms, ldr0_cond..ldr3_cond`.

---

## 10. Limitações conhecidas

- **Amostragem visual em 60 Hz**: na frequência máxima manual (`12 Hz`), a interface amostra ~5 quadros por ciclo; suficiente para percepção suave da oscilação térmica já atenuada (`exc = 0.189`), mas eventos sub-quadro são apenas visíveis em captura offline por amostra/bloco.
- **Publicação por bloco**: em buffers muito grandes (ex. 2048 amostras @ 44,1 kHz ≈ 46 ms), a telemetria é publicada ao final de cada callback; o Optical Lab (UI-4) pode opcionalmente usar um ring buffer SPSC se desejar traços de osciloscópio contínuos de alta resolução temporal.
- **`paint()` software dos assets `1681×936`**: ~3,95 ms por frame no benchmark software (`createComponentSnapshot`). Se o profiler em hosts com múltiplos editores abertos indicar pressão, pré-escalar uma cópia mipmap cacheada na UI-4 poderá reduzir esse custo sem alterar o visual.
- **Steinberg `vst3 validator` externo**: não configurado neste ambiente Windows; todas as validações VST3 strictness 8 nativas do `pluginval` (headless e GUI) passaram.

---

## 11. Orientações para a UI-4 — Optical Lab

Os seguintes campos observacionais já estão disponíveis via `Pico2VibeAudioProcessor::getOpticalTelemetry()` em [`plugin/juce/OpticalTelemetry.h`](../plugin/juce/OpticalTelemetry.h):

- `lfoPhase` / `rightLfoPhase`: fase normalizada `[0, 1)` das duas lanes (`EffectLFO::reference_excitation(lfoPhase)` reconstrói a excitação exata).
- `lampDrive` / `rightLampDrive`: sinal de controle efetivo da lâmpada após `B_REFIT` `lampBias`, `intensityBias`, `lampDrive` e `regionPower`.
- `lampBrightness` / `rightLampBrightness`: emissão térmica efetiva do filamento (`temperature^1.5`, `[0, 1]`).
- `ldrResistanceOhms[0..3]`: resistências instantâneas (Ω) das quatro células CdS DAFx-19 da lane primária.
- `ldrConductance[0..3]`: condutâncias log-normalizadas `[0, 1]` calculadas fora da thread de áudio.
- `sampleRateHz`, `bypassed`, `tempoSynced`, `phaseLocked`, `publicationCount`.

Para gráficos temporais de alta resolução (ex. comparação `lampDrive` vs `lampBrightness` ou defasagem das 4 LDRs), a UI-4 pode consumir `OpticalTelemetrySnapshot` diretamente em um buffer circular mantido na message thread — ou, se desejar resolução intra-bloco, adicionar um SPSC ring buffer lock-free opcional sem tocar na física do DSP congelado.
