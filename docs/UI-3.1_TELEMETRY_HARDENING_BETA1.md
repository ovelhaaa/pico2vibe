# UI-3.1 — LumniVibe Telemetry Hardening & Beta 1 Readiness

- **Identidade de distribuição**: **LumniVibe Beta 1** (nome técnico VST3 e identificadores preservados como `pico2vibe` / `pico2vibe.vst3`, `P2vb` / `P2vc`, versão `0.9.0`)
- **Base congelada de DSP**: `M5.2` (`LUMNIVIBE_BETA1_BREFIT_V1`, calibração `B_REFIT` / `cand_b_refit`, fingerprint `a13b23431654e7ab`)
- **Branch base**: `codex/ui-3-1-telemetry-hardening-beta1` (derivada diretamente de `df55ede` / UI-3; `origin/main` em `db014fb` já inclui M5.2 `7448989`, UI-1 `13201f6`/`9111713` e UI-2 `3fd2269`)
- **Integridade do freeze**: **zero alterações** em `src/dsp/`, `docs/regression/m5-2/`, parâmetros APVTS (20 DSP / 24 totais), presets de fábrica (12), voicings (16), latência (`0` amostras) ou identificadores VST3 (`git diff -- src/dsp/ docs/regression/m5-2/` vazio).

---

## 1. Problema identificado na revisão da UI-3

A revisão técnica do commit `df55ede` identificou duas fragilidades semânticas em [`plugin/juce/OpticalTelemetry.h`](../plugin/juce/OpticalTelemetry.h):

1. **Retorno de snapshots potencialmente incoerentes ao esgotar tentativas**: `OpticalTelemetryChannel::read()` executava até 16 leituras do seqlock e, mesmo quando todas falhavam (`s1 != s2` ou `s1` ímpar), encerrava o laço, sanitizava numericamente os campos e devolvia um `OpticalTelemetrySnapshot` potencialmente montado a partir de publicações diferentes. A sanitização de faixa não garante coerência temporal entre campos.
2. **Publicação isolada de `cellMaxOhms` fora do seqlock**: durante `prepareToPlay()`, `PluginProcessor` chamava `opticalTelemetry.configureCellMaxOhms(...)` antes de `publishOpticalTelemetry(...)`. Leitores concorrentes poderiam observar novos limites escuros (`cellMaxOhms`) combinados com resistências (`ldrResistanceOhms`) ou `sampleRateHz` de uma publicação anterior.

Além disso, a inicialização `initializeDark()` gravava `sequence = 0` no início (antes dos campos do payload), em vez de publicar `sequence = 0` com semântica `release` ao final.

---

## 2. Correção implementada e auditoria de memória

### [`plugin/juce/OpticalTelemetry.h`](../plugin/juce/OpticalTelemetry.h)

- **API coerente explícita (`tryRead`)**:
  - Removido integralmente `OpticalTelemetrySnapshot read() const noexcept` (impossibilitando consumo acidental de snapshots incoerentes).
  - Adicionado `bool tryRead(OpticalTelemetrySnapshot& destination, int maxAttempts = kDefaultMaxReadAttempts) const noexcept` (`kDefaultMaxReadAttempts = 16`).
  - Todas as leituras acontecem em um `candidate` local na stack. `destination` **nunca** é tocado durante o laço de tentativas e permanece bit a bit inalterado se `maxAttempts <= 0` ou se todas as tentativas falharem.
  - `tryRead()` retorna `true` somente quando uma mesma geração par (`s1 == s2`, `(s1 & 1u) == 0u`) foi observada com coerência entre todos os campos (incluindo `cellMaxOhms[0..3]`).
  - Adicionado `static_assert(std::is_trivially_copyable_v<OpticalTelemetrySnapshot>)`.
- **Coerência de `cellMaxOhms` (`publishWithCellMaxOhms`)**:
  - Removido o método isolado desprotegido `configureCellMaxOhms(...)`.
  - Adicionado `publishWithCellMaxOhms(...)`, que grava `cellMaxOhms[0..3]` e todos os campos do snapshot dentro da **mesma transação atômica do seqlock**.
  - `publish()` (caminho rápido de `processBlock()`) mantém a assinatura de 11 parâmetros, zero mutexes, zero alocações, zero loops e zero `log()`/divisões.
- **Ordenação de memória e escritor único**:
  - `initializeDark()` documentado como estritamente pré-concorrente (construtor); grava todos os campos com `memory_order_relaxed` e finaliza com `sequence.store(0u, std::memory_order_release)`.
  - `publish()` e `publishWithCellMaxOhms()` carregam `sequence` com `memory_order_acquire`, sinalizam sequência ímpar (`seq + 1`, `relaxed`), emitem `std::atomic_thread_fence(std::memory_order_release)`, gravam os campos sanitizados com `relaxed` e publicam `seq + 2` com `memory_order_release`.
  - Contrato single-producer/multiple-consumer (SPMC) preservado: todos os campos compartilhados são `std::atomic<float>` ou `std::atomic<uint32_t>` (verificados `is_always_lock_free`), evitando data races em C++17.
  - `readLampBrightness()` mantido e documentado explicitamente como leitura atômica isolada em `[0.0f, 1.0f]`, **não** sincronizada com os demais campos do snapshot.
- **Helpers exclusivamente diagnósticos (zero overhead em produção)**:
  - `ScopedWriteTransactionForTesting` (RAII para manter `sequence` ímpar deterministicamente) e `tryReadWithMidReadHookForTesting(...)` (injeção determinística de contenção `s1 != s2` durante o laço de leitura). O caminho de produção `publish()` e `tryRead()` não executa nenhum branch, espera ou bloqueio extra.

### [`plugin/juce/PluginProcessor.h`](../plugin/juce/PluginProcessor.h) / [`.cpp`](../plugin/juce/PluginProcessor.cpp)

- `getOpticalTelemetry()` substituído por `bool tryGetOpticalTelemetry(OpticalTelemetrySnapshot& destination) const noexcept`.
- `publishOpticalTelemetry(..., bool updateCellMaxOhms = false)` encaminha `prepareToPlay()` para `publishWithCellMaxOhms(...)` e mantém `processBlock()` no caminho rápido `publish(...)`.
- `createOpticalTelemetryContentionScopeForTesting()` exposto apenas para testes determinísticos de fallback do editor.

### [`plugin/juce/PluginEditor.h`](../plugin/juce/PluginEditor.h) / [`.cpp`](../plugin/juce/PluginEditor.cpp)

- Adicionados `lastValidOpticalSnapshot` e `hasValidOpticalSnapshot` na message thread.
- `updateOpticalTelemetryVisuals()` atualiza `lastValidOpticalSnapshot` **somente** quando `tryGetOpticalTelemetry(candidate)` retorna `true`.
- Sob contenção (`false`): mantém o último estado óptico coerente (sem apagar a lâmpada, sem flickering, sem zerar as LDRs e sem disparar repaints espúrios); retoma as atualizações assim que uma leitura válida é obtida.
- Antes da primeira leitura válida: estado inicial escuro e previsível (`lampBrightness = 0.0f`, `ldrConductance = {0, 0, 0, 0}`).
- `bypass` continua sendo lido diretamente do parâmetro atômico APVTS para reação visual imediata mesmo sob contenção.

### [`plugin/juce/tests/OpticalTelemetryCapture.cpp`](../plugin/juce/tests/OpticalTelemetryCapture.cpp)

- Migrado de `getOpticalTelemetry()` para `tryGetOpticalTelemetry(snap)` com validação obrigatória.
- Adicionados a flag `--bench-only` (evita tocar nos artefatos versionados em `docs/screenshots/ui-3/`) e o microbenchmark isolado `BENCH_TRYREAD_NS_PER_CALL` (1.000.000 iterações).

---

## 3. Testes de concorrência, fallback e estabilidade

### [`plugin/juce/tests/OpticalTelemetryTest.cpp`](../plugin/juce/tests/OpticalTelemetryTest.cpp)

Todos os consumidores da antiga API `read()` / `getOpticalTelemetry()` foram migrados para `tryRead()` / `tryGetOpticalTelemetry()`. Além dos testes existentes (fidelidade `B_REFIT`, sanitização, varredura `0.02..12 Hz`, múltiplas taxas/buffers, sincronização com host, ciclo de vida/bypass/suspensão e rampa sub-threshold `< 1/512`), foram adicionados:

1. **`testDeterministicContentionAndDestinationPreservation`**:
   - Valida `maxAttempts <= 0`, contenção determinística por sequência ímpar (`ScopedWriteTransactionForTesting`), exaustão determinística `s1 != s2` nas 16 tentativas via hook mid-read (com preservação bit a bit do snapshot sentinela) e recuperação limpa na tentativa 5 após término da contenção.
2. **`testCellMaxOhmsCoherenceAndReconfiguration`**:
   - Writer alternando duas configurações distintas `(cellMaxOhms, ldrResistanceOhms, sampleRateHz)` via `publishWithCellMaxOhms` contra 3 leitores simultâneos, além de reconfigurações concorrentes `prepareToPlay()` (`44.1 → 48 → 96 → 192 kHz`).
   - Resultado observado: `reads=25176`, `retries_exhausted=89092`, `prep_reads=478661`, **0 incoerências**.
3. **`testSyntheticMultiReaderConcurrencyAndContention`**:
   - 300.000 publicações sintéticas com relações matemáticas exatas entre todos os 17 campos (misturando `publish()` e `publishWithCellMaxOhms()` a cada 64 publicações) e 4 leitores concorrentes.
   - Resultado observado: `coherent_reads=73910`, `contention_failures=14655`, **0 snapshots parcialmente atualizados, 0 violações de destino sentinela e 0 regressões de `publicationCount`**.
4. **`testEditorLastValidSnapshotFallback`**:
   - Valida contenção antes da primeira leitura (estado escuro previsível + `bypass` imediato) e no meio do processamento (`savedB=0.671087`, 25 ticks em contenção sem alterar brilho/LDRs nem disparar repaints espúrios, `bypass` imediato preservando o valor salvo, e retomada limpa `resumedB=0.782814`).
5. **`testRepresentativeUiUsageConditions`**:
   - Exercita os 12 presets de fábrica, Rate mínimo (`0.02 Hz`) e máximo (`12.0 Hz`), Tempo Sync (host BPM + fallback BPM), Phase Lock ON/OFF, trocas de voicing, A/B, Bypass, rampa de automação, salvar/restaurar estado, redimensionamento (`1000×480` → `1500×720` → `2000×960`) e reabertura do editor.
6. **`testBitExactAudioInvariance` (modo 3 atualizado)**:
   - Leitor concorrente usando `tryGetOpticalTelemetry()` com sentinela registrou **`119.715` leituras coerentes e `14` falhas reais de contenção** durante `processBlock()`, todas preservando o sentinela — e áudio **bit a bit idêntico** nas 4 condições. *(Nota: na UI-3, essas 14 contenções poderiam ter retornado snapshots misturados.)*

Os 9 avisos `-Wfloat-equal` em comparações exatas de floats de teste foram eliminados usando `floatBitsEqual()` via `std::memcpy`.

### Teste portável C++17 / CI (`desktop_tools` + TSan)

- Criado [`desktop_tools/src/optical_telemetry_sync_test.cpp`](../desktop_tools/src/optical_telemetry_sync_test.cpp) (incluindo diretamente `plugin/juce/OpticalTelemetry.h`), registrado em [`desktop_tools/CMakeLists.txt`](../desktop_tools/CMakeLists.txt) com suporte a `PICO2VIBE_ENABLE_TSAN` e adicionado ao workflow [`.github/workflows/main.yml`](../.github/workflows/main.yml) (incluindo `plugin/juce/OpticalTelemetry.h` nos filtros `paths`).
- Execução local com `_GLIBCXX_ASSERTIONS` (`build/ui-3-1/desktop_bounds`):
  - `optical_telemetry_sync_test`: `publications=200000`, `coherent_reads=126654`, `contention_failures=66641` (**PASS**).
  - `coherent_param_sync_test`: `producer_batches=150000`, `consumer_reads=836856`, `observer_checks=6864113` (**PASS**).

### Correção determinística do flake em `PluginSmokeTest.cpp`

- Durante a validação local, `juce_plugin_smoke_test` (tanto o binário novo quanto o binário inalterado da UI-3 em `build/ui-3/vst`) falhou em `PluginSmokeTest.cpp:774` (`rate enabled with sync on`) quando executado sem `snapshotDirectory`, pois os timers internos do JUCE (`TooltipWindow` / splash screen) atingiam o limite de `100 ms` de `TimerThread::callTimers()` (`juce_Timer.cpp:112`), esgotando as 2 chamadas fixas de `callPendingTimersSynchronously()`.
- Adicionado getter somente-leitura `getTimerTickCountForTesting()` em [`plugin/juce/PluginEditor.h`](../plugin/juce/PluginEditor.h) e atualizado `refreshEditor(editor)` em [`plugin/juce/PluginSmokeTest.cpp`](../plugin/juce/PluginSmokeTest.cpp) para aguardar (com timeout de `1000 ms`) o avanço real do `timerCallback()` do editor. Validado com **3/3 execuções consecutivas** aprovadas.

---

## 4. Resultados de regressão sonora e validação

| Suíte / Ferramenta | Escopo | Resultado |
|---|---|---|
| `ctest --test-dir build/ui-3-1/desktop` | 35 testes DSP congelados + `optical_telemetry_sync_test` | **36/36 aprovados** (`316,60 s`) |
| `production_b_refit_equivalence_test` vs `docs/regression/m5-2/` & `g_studio_b_refit_ref.bin` | 14 casos do manifest + 78 casos de equivalência | **78/78 aprovados** (`worst_max_abs_err=0`, `worst_baseline_bin_err=0`, `AUDIO_EQ_DIFF=NONE`) |
| `build/ui-3-1/desktop_bounds` (`_GLIBCXX_ASSERTIONS`) | `coherent_param_sync_test` + `optical_telemetry_sync_test` | **2/2 aprovados** |
| `ctest --test-dir build/ui-3-1/vst` | Todas as 12 suítes JUCE (`juce_plugin_smoke_test`, `host_sync_*`, `preset_transition_test`, `mono_layout_test`, `bypass_transition_test`, `automation_stress_test`, `state_restore_stress_test`, `realtime_allocation_test`, `production_calibration_test`, `optical_telemetry_test`) | **12/12 aprovados** (`135,85 s`) |
| `Pico2VibePluginTests.exe` (3 execuções consecutivas) | Estabilidade de `refreshEditor(editor)` | **3/3 aprovados** |
| `optical_telemetry_test` (rampa sub-threshold `< 1/512`) | `up=200`, `down=200`, `bulb(38.224 -> 49.7808)` | **Aprovado** |
| `optical_telemetry_test` (invariância bit a bit) | 16.384 frames estéreo: sem editor / com editor / abre-fecha / leitura concorrente intensiva (`119.715` leituras, `14` contenções) | **4/4 bit-exact** |
| `pluginval.exe` strictness 8 headless (seed `0x7f78bbf`) | `build/ui-3-1/pluginval/headless.log` | **SUCCESS** (`exit 0`) |
| `pluginval.exe` strictness 8 com GUI (seed `0x7f78bbf`) | `build/ui-3-1/pluginval/gui.log` | **SUCCESS** (`exit 0`) |

---

## 5. Benchmarks (UI-3.1 vs UI-3)

Executados sequencialmente em CPU ociosa:

| Métrica | UI-3 (`df55ede`) | UI-3.1 | Observação |
|---|---:|---:|---|
| `BENCH_PUBLISH_NS_PER_BLOCK` | `16,77 ns` | **`17,53 ns`** | Diferença de `+0,76 ns` (jitter) |
| `BENCH_PUBLISH_NS_PER_FRAME_BS128` | `0,13 ns` | **`0,14 ns`** | Desprezível |
| `BENCH_PUBLISH_NS_PER_FRAME_BS256` | `0,07 ns` | **`0,07 ns`** | Idêntico |
| `BENCH_TRYREAD_NS_PER_CALL` | *(n/a)* | **`26,03 ns`** | Leitura coerente + 4 `log()` LDR |
| `m4_benchmark` (mediana global, 66 configs) | `995,32 ns/frame` | **`987,12 ns/frame`** | Delta mediano por config: **`+0,67%`** (min `-15,21%`, max `+25,53%` por jitter do SO) |
| Alocações em tempo real (`realtime_allocation_test`) | `0` | **`0`** | Sem novas alocações |
| Latência reportada ao host | `0` amostras | **`0` amostras** | Inalterada |
| `sizeof(Pico2VibeAudioProcessor)` / `sizeof(DspState)` | `1.408 B` / `13.496 B` | **`1.408 B` / `13.496 B`** | **`+0 B`** |
| `BENCH_CHAMBER_PAINT_US_100` (`1000×480`) | `3.948,74 µs` | **`3.924,44 µs`** (`23,55%` do orçamento de 60 Hz) | Mantido para acompanhamento no beta |
| `BENCH_CHAMBER_PAINT_US_200` (`2000×960`) | `3.956,38 µs` | **`3.936,77 µs`** (`23,62%` do orçamento de 60 Hz) | Mantido para acompanhamento no beta |

Conforme planejado, nenhum cache de imagens pré-escaladas ou otimização gráfica adicional foi introduzido nesta etapa.

---

## 6. Build e empacotamento do LumniVibe Beta 1

- **Bundle autocontido MinGW-w64 (Windows x64 Release)**:
  - Adicionado link estático em [`plugin/juce/CMakeLists.txt`](../plugin/juce/CMakeLists.txt) (`if(MINGW)` em `Pico2VibePlugin_VST3`): `-static-libgcc -static-libstdc++ -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic`.
  - Verificado via `objdump -p` no binário `pico2vibe.vst3` (`16.428.723 B`): **28 DLLs padrão do Windows/UCRT**, **zero** dependências de `libgcc*`, `libstdc++*` ou `libwinpthread*`.
  - Assets da câmara óptica (`optical_chamber_off.png` e `optical_chamber_on.png`) permanecem embutidos via `LumniVibeAssets` (`BinaryData`).
- **Build CI oficial (MSVC 2022)**: `.github/workflows/vst.yml` compila Windows x64 VST3 com MSVC + CTest + `pluginval` strictness 8 ao abrir o PR.
- **Outras plataformas**: macOS e Linux VST3 **não** fazem parte deste pipeline nem são declarados como compatíveis neste Beta 1.
- **Pacote privado gerado (não versionado no git, `/build/` e `*.zip` no `.gitignore`)**:
  - Arquivo: `build/ui-3-1/package/LumniVibe-Beta1-Windows-x64.zip`
  - Tamanho: **`7.385.618 B`** (~`7,04 MiB`)
  - SHA-256: **`fb8f486878beacc4781060d4bf51f412deaa42f3784525aa97061e45c2076b61`**
  - Integridade: `zipfile.testzip() == None` (`ZIP_TEST=OK`)
  - Estrutura:
    ```text
    LumniVibe-Beta1/
    ├── pico2vibe.vst3/
    │   └── Contents/
    │       ├── Resources/moduleinfo.json       (1.359 B)
    │       └── x86_64-win/pico2vibe.vst3       (16.428.723 B)
    ├── README.md                               (1.570 B)
    ├── BETA_TEST_GUIDE.md                      (9.818 B)
    ├── BETA_FEEDBACK_TEMPLATE.md               (2.195 B)
    └── CHANGELOG.md                            (3.352 B)
    ```
  - **Nota sobre `LICENSE`**: não existe arquivo `LICENSE` neste repositório nem política comercial definida; por isso nenhum arquivo de licença foi inventado ou incluído. O `README.md` do pacote restringe explicitamente o uso à distribuição privada para beta testers convidados.

---

## 7. Documentação para beta testers

- [`docs/BETA_TEST_GUIDE.md`](BETA_TEST_GUIDE.md) — guia voltado a músicos com instalação, controles, 12 presets, 16 voicings, explicação da câmara óptica, A/B, Tempo Sync/Phase Lock, modos de qualidade, aviso explícito de que o Optical Lab ainda não está disponível, limitações conhecidas e roteiro neutro de avaliação musical (8 fontes e 14 pontos).
- [`docs/BETA_FEEDBACK_TEMPLATE.md`](BETA_FEEDBACK_TEMPLATE.md) — modelo estruturado de feedback priorizando impressões musicais e qualitativas além de dados técnicos.
- [`CHANGELOG.md`](../CHANGELOG.md) — registro objetivo do Beta 1 (`M5.2` → `UI-3.1`).

---

## 8. Limitações conhecidas e questões para o Beta 1

- **Nome técnico `pico2vibe`**: o plugin aparece como `pico2vibe` na lista de plugins VST3 da DAW enquanto a interface exibe **LumniVibe**; a renomeação técnica definitiva fica para etapa controlada futura.
- **Optical Lab indisponível**: selo não interativo `OPTICAL LAB · COMING SOON` permanece no rodapé.
- **Custo gráfico software (~`3,92–3,94 ms/frame`)**: acompanhar desempenho gráfico em DAWs reais com múltiplos editores abertos e telas HiDPI; só introduzir mipmap/pré-escala se os testes externos demonstrarem necessidade.
- **Steinberg `vst3 validator` externo**: não configurado neste ambiente Windows; a validação VST3 strictness 8 nativa do `pluginval` (headless e GUI) passou integralmente.
- **ThreadSanitizer / ASan / UBSan em Linux**: executados via GitHub Actions (`.github/workflows/main.yml`) ao abrir o PR (não disponíveis nativamente no MinGW Windows local).
- **Equilíbrio de volume entre presets de fábrica**: `juce_plugin_smoke_test` mantém o aviso existente de que a razão de loudness entre os 12 presets está em `1.41545` (critério `< 1.15`, pendente de masterização futura sem alteração no freeze `M5.2`).
- **Questões abertas para os beta testers**: naturalidade e profundidade da modulação em guitarras limpas/saturadas, baixo, teclados e pads; utilidade prática dos 12 presets; legibilidade e fluidez da câmara óptica em 60 Hz; estabilidade em diferentes DAWs e taxas de amostragem; consumo de CPU com múltiplas instâncias abertas.
