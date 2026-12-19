# Changelog

Todas as mudanças relevantes do **LumniVibe Beta 1** (nome técnico VST3: `pico2vibe` `0.9.0`).

## LumniVibe Beta 1 (`0.9.0`) — Preparação para testes externos

### UI-3.1 — Hardening de telemetria e empacotamento Beta 1
- Corrigida a leitura do seqlock `OpticalTelemetryChannel` em `plugin/juce/OpticalTelemetry.h`: removida a API `read()` (que podia retornar snapshots misturados após esgotar 16 tentativas) e substituída por `tryRead(OpticalTelemetrySnapshot&)`, que retorna `false` sem modificar o destino em caso de contenção.
- Movida a atualização de `cellMaxOhms` durante `prepareToPlay()` para dentro da mesma transação atômica do seqlock via `publishWithCellMaxOhms()`, garantindo coerência entre resistências brutas, limites escuros e `sampleRateHz`.
- `initializeDark()` endurecido para publicar `sequence = 0` com `memory_order_release` após todos os campos (documentado como uso exclusivo de construção pré-concorrente).
- `Pico2VibeAudioProcessorEditor` agora mantém o último snapshot óptico válido na message thread (`lastValidOpticalSnapshot`), evitando flickering, apagamento artificial ou zeragem de LDRs sob contenção, mantendo `bypass` imediato via parâmetro APVTS.
- Expandida a suíte `optical_telemetry_test` com testes determinísticos de contenção (`ScopedWriteTransactionForTesting`, hook mid-read), coerência de `cellMaxOhms`, estresse multi-leitor sintético, fallback de editor e cenários representativos de uso.
- Adicionado `desktop_tools/src/optical_telemetry_sync_test.cpp` (portável e integrado ao step ThreadSanitizer do CI em `.github/workflows/main.yml`).
- Build Windows x64 VST3 MinGW configurado com link estático de `libgcc`, `libstdc++` e `libwinpthread` para gerar bundle `pico2vibe.vst3` autocontido.
- Adicionados `docs/BETA_TEST_GUIDE.md`, `docs/BETA_FEEDBACK_TEMPLATE.md` e `docs/UI-3.1_TELEMETRY_HARDENING_BETA1.md`.
- Sem alterações em `src/dsp/`, calibração `B_REFIT`, presets, voicings, parâmetros APVTS, identificadores VST3 ou referências congeladas de regressão.

### UI-3 — Telemetria óptica em tempo real (`df55ede`)
- Canal observacional lock-free (`OpticalTelemetryChannel`) conectando `Vibe::optical_frame(0).brightness` do motor congelado `M5.2` / `B_REFIT` à câmara óptica em ~60 Hz.
- Correção do acúmulo de repaints sub-threshold (`< 1/512`) em `OpticalChamberComponent`.
- Validação de equivalência bit a bit de áudio com/sem editor, reabertura repetida e leitura concorrente intensiva.

### UI-2 — Câmara óptica fotorrealista (`3fd2269`)
- Substituição da representação vetorial provisória por composição raster linear de duas camadas (`OFF` + `ON`) embutidas via `BinaryData` (`1681 × 936` px).

### UI-1 — Fundação da interface LumniVibe (`13201f6`, `9111713`)
- Interface modular vintage-industrial `1000 × 480` (escalável até `200%`), identidade visual **LumniVibe**, medidores estéreo e selo informativo `OPTICAL LAB · COMING SOON`.

### M5.2 — Congelamento da calibração de produção `B_REFIT` (`7448989`)
- Adoção e congelamento de `cand_b_refit` (`LUMNIVIBE_BETA1_BREFIT_V1`, fingerprint `a13b23431654e7ab`) como calibração única de produção para o Beta 1.
- 0 amostras de latência reportadas, 20 parâmetros DSP / 24 parâmetros APVTS, 12 presets de fábrica e 16 voicings.
