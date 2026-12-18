# UI-1 — LumniVibe: Rebranding & Rack Interface Foundation

- **Produto visual**: **LumniVibe** (identidade de distribuição/host Beta 1 preservada como `pico2vibe` / `pico2vibe.vst3` para compatibilidade; ver [Seção 6](#6-decisões-relacionadas-à-compatibilidade))
- **Base congelada de DSP**: `M5.2` (`LUMNIVIBE_BETA1_BREFIT_V1`, calibração `B_REFIT` / `cand_b_refit`, fingerprint `a13b23431654e7ab`)
- **Escopo**: Rebranding visual e nova fundação modular da interface gráfica em JUCE (`1000 × 480` px lógicos), com zero alterações no motor DSP, parâmetros APVTS, presets ou referências congeladas.

---

## 1. Resumo do trabalho

A etapa **UI-1** inaugura a remodelação visual do plugin em JUCE com estética de equipamento de rack vintage-industrial (carcaça metálica off-white, módulos em preto fosco, acentos em laranja/âmbar, controles esqueumórficos e câmara óptica central de destaque):

1. Adoção da identidade visual **`/// lumnivibe`** no cabeçalho (letras minúsculas inclinadas, `lumni` em grafite escuro `#242424` e `vibe` em laranja `#E98632`, centralizado verticalmente, sem o subtítulo redundante `"Optical Modulation"`).
2. Decomposição da interface em componentes reutilizáveis sob `plugin/juce/ui/`, separando tokens de design, `LookAndFeel`, painéis de rack, controles rotativos, câmara óptica e medidores estéreo.
3. Reorganização espacial para `1000 × 480` px lógicos com redimensionamento proporcional e suporte HiDPI (`100%` até `200%`, `2000 × 960` px).
4. Preservação integral dos 24 parâmetros do APVTS, 12 presets de fábrica + `Custom`, slots A/B, regras de sincronização com o host, acessibilidade, navegação por teclado (`explicitFocusOrder` 1–19) e política de congelamento M5.2 (`AGENTS.md`).

---

## 2. Arquitetura adotada

A interface foi separada da lógica de áudio (`PluginProcessor`) e organizada em módulos especializados sob `plugin/juce/ui/` (`namespace lumnivibe::ui`):

| Componente / Arquivo | Responsabilidade |
|---|---|
| [`plugin/juce/ui/LumniVibeTheme.h`](../plugin/juce/ui/LumniVibeTheme.h) | Tokens centralizados de cor, dimensões lógicas (`1000 × 480`), tipografia (`Segoe UI`), desenho do logotipo `/// lumnivibe` e parafusos de rack (`drawRackScrew`). |
| [`plugin/juce/ui/LumniVibeLookAndFeel.h`](../plugin/juce/ui/LumniVibeLookAndFeel.h) / [`.cpp`](../plugin/juce/ui/LumniVibeLookAndFeel.cpp) | `LookAndFeel_V4` customizado: knobs metálicos escuros com 21 graduações e arco indicador laranja, readouts em formato *pill* editável, combos foscos, botões `A`/`B`/`SYNC` iluminados em laranja e chaves alavanca metálicas (`bypass` e `phase_lock`) com LED âmbar. |
| [`plugin/juce/ui/RackPanelComponent.h`](../plugin/juce/ui/RackPanelComponent.h) / [`.cpp`](../plugin/juce/ui/RackPanelComponent.cpp) | Painel modular em preto fosco com chanfros, 4 parafusos de canto, título em caixa alta, linha horizontal laranja de acento e divisores verticais opcionais. |
| [`plugin/juce/ui/RotaryControlComponent.h`](../plugin/juce/ui/RotaryControlComponent.h) / [`.cpp`](../plugin/juce/ui/RotaryControlComponent.cpp) | Encapsulamento reutilizável de `juce::Slider` + `juce::Label` + `SliderAttachment` (`TopLabel` e `LeftLabel`), preservando formatação compacta, sufixo de unidade, edição numérica, duplo clique para default, tooltips e acessibilidade. |
| [`plugin/juce/ui/OpticalChamberComponent.h`](../plugin/juce/ui/OpticalChamberComponent.h) / [`.cpp`](../plugin/juce/ui/OpticalChamberComponent.cpp) | Janela de inspeção central da câmara óptica (`componentID = "optical_chamber"`). Em UI-1 renderiza representação vetorial estática pré-computada (lâmpada incandescente central, 4 células CdS LDR e resistores axiais), com zero alocações no `paint()` e API pronta para camadas raster (UI-2) e estado visual observacional (UI-3). |
| [`plugin/juce/ui/StereoMeterComponent.h`](../plugin/juce/ui/StereoMeterComponent.h) / [`.cpp`](../plugin/juce/ui/StereoMeterComponent.cpp) | Medidor de pico estéreo horizontal segmentado (28 segmentos por canal `L` e `R`) em âmbar/laranja, com decaimento `0.82f`, descrições dBFS para acessibilidade e `repaint()` sob demanda apenas quando o nível varia. |
| [`plugin/juce/PluginEditor.h`](../plugin/juce/PluginEditor.h) / [`.cpp`](../plugin/juce/PluginEditor.cpp) | Coordenação de layout (`ChassisContentComponent` escalado por `AffineTransform`), attachments de combos/botões, ordem de foco e sincronização de estado a `30 Hz` com cache para evitar repaints desnecessários. |

---

## 3. Design tokens

Todos os tokens definidos na especificação estão centralizados em `lumnivibe::ui::ThemeTokens` ([`LumniVibeTheme.h`](../plugin/juce/ui/LumniVibeTheme.h)), sem nenhum acento em verde, azul ou ciano:

### Paleta principal (Seção 6)

| Token | Código Hex | Uso |
|---|---|---|
| `kChassis` | `#E8E3D7` | Carcaça metálica off-white |
| `kPanel` | `#222222` | Superfície base dos módulos de rack preto fosco |
| `kKnob` | `#3A3A38` | Corpo dos knobs metálicos escuros |
| `kAccent` | `#E98632` | Acentos laranja (logotipo `vibe`, botões ativos, linhas de módulo, arco de valor) |
| `kOpticalAmber` | `#FFBC65` | Âmbar óptico (filamento, LEDs ativos, segmentos do medidor) |
| `kTextOnDark` | `#E8E3D7` | Texto primário sobre painéis escuros e readouts |
| `kTextOnLight` | `#242424` | Texto primário sobre carcaça clara (`lumni` e rótulos do cabeçalho) |
| `kTextSecondary` | `#A9A49A` | Texto secundário e legenda inativa |
| `kInactiveControl` | `#545454` | Borda/escala de controles desabilitados (combinado com `alpha = 0.38`) |

### Tokens complementares de material e profundidade

| Categoria | Tokens principais |
|---|---|
| Carcaça off-white | `kChassisTop` (`#EDE8DC`), `kChassisBottom` (`#E0DACD`), `kChassisHighlight` (`#F7F4EC`), `kChassisShadow` (`#B8B0A0`), `kHeaderDivider` (`#C4BDB0`), `kLetterboxBg` (`#1A1A19`) |
| Módulos foscos | `kPanelTop` (`#262625`), `kPanelBottom` (`#1D1D1C`), `kPanelBorder` (`#343432`), `kPanelDivider` (`#323230`), `kRecessWell` (`#141413`) |
| Controles e hardware | `kKnobSkirt` (`#1A1A19`), `kKnobCapHighlight` (`#474744`), `kKnobCapShadow` (`#282826`), `kKnobPointer` (`#F0EBE0`), `kPillBorder` (`#C8722B`), `kMeterHot` (`#D95826`), `kSteelLight` (`#D6D1C7`), `kSteelMid` (`#7D7971`), `kSteelDark` (`#2E2D2A`) |
| Câmara óptica estática | `kFilamentCore` (`#FFE2A8`), `kBrassLight` (`#A68754`), `kBrassDark` (`#4D3B20`), `kLdrCopper` (`#B5864D`) |

---

## 4. Organização espacial (`1000 × 480`)

A geometria lógica adota **`1000 × 480` px**, com razão de aspecto fixa (`25:12`) e limites de redimensionamento de **`1000 × 480` (`100%`)** até **`2000 × 960` (`200%`)**:

- **Header (`y = 0..60`, `1000 × 60`)**:
  - Logotipo `/// lumnivibe` centralizado verticalmente (`16, 8, 244 × 44`).
  - `PRESET` (`presetBox`, `278, 22, 192 × 28`), slots `A` / `B` (`480..550`), `VOICING` (`570, 22, 182 × 28`), `QUALITY` (`772, 22, 108 × 28`), `BYPASS` (`900, 20, 84 × 32`).
- **Faixa principal (`y = 68..324`, altura `256`, largura útil dos painéis `944 px`)**:
  - **MODULATION** (`16, 68, 272 × 256`): grade 2 × 2 com `RATE`, `DEPTH`, `MIX`, `FEEDBACK`.
  - **OPTICAL CHAMBER** (`300, 68, 400 × 256`): ocupa **`400 / 944 = 42.37%`** da largura dos módulos principais (~42% conforme especificação), abrigando o `OpticalChamberComponent`.
  - **CHARACTER** (`712, 68, 272 × 256`): grade 2 × 2 com `DRIVE`, `TONE`, `WIDTH`, `NOISE`.
- **Faixa inferior (`y = 334..448`, altura `114`)**:
  - **TEMPO** (`16, 334, 478 × 114`): botão `SYNC` + legenda dinâmica (`MANUAL Hz` / `HOST SYNC` / `FALLBACK BPM`), chave `PHASE LOCK`, `BPM FALLBACK`, `BEATS / CYCLE`.
  - **OUTPUT** (`506, 334, 478 × 114`): knob `OUTPUT` (`LayoutMode::LeftLabel`) + `StereoMeterComponent` (`L` e `R` segmentados).
- **Rodapé Optical Lab (`y = 448..480`, altura `32`)**:
  - Selo discreto e **não interativo** `OPTICAL LAB · COMING SOON` (`385, 453, 230 × 22`) com tooltip explicativo, evitando simular um botão funcional antes da UI-4.

---

## 5. Parâmetros contemplados

Todos os **24 parâmetros do APVTS** (`20` de `VibeParamId` + `voicing`, `quality`, `bypass`, `phase_lock`) permanecem intactos.

### Controles expostos na interface (16 parâmetros + presets/A-B + medidores)

| Controle UI | Parameter ID / Ação | Tipo / Range / Unidade | Região |
|---|---|---|---|
| Preset | `setCurrentProgram` / `selectProgramFromEditor` | 12 presets de fábrica + `Custom` | Header |
| A / B | `selectComparisonSlot(0/1)` | 2 snapshots musicais independentes | Header |
| Voicing | `voicing` | Choice (16 voicings) | Header |
| Quality | `quality` | Choice (`Eco`, `Standard`, `High`) | Header |
| Bypass | `bypass` | Bool (20 ms exact-dry ramp) | Header |
| Rate | `lfo_rate_hz` | Float `0.02..12.0 Hz` (log-skew) | Modulation |
| Depth | `depth` | Float `0.0..1.0` | Modulation |
| Mix | `mix` | Float `0.0..1.0` | Modulation |
| Feedback | `feedback` | Float `0.0..0.65` | Modulation |
| Drive | `input_drive` | Float `0.5..6.0x` | Character |
| Tone | `tone_tilt` | Float `-1.0..1.0` | Character |
| Width | `stereo_width` | Float `0.0..1.35` | Character |
| Noise | `noise_amount` | Float `0.0..1.0` | Character |
| Sync | `tempo_sync` | Bool (exibe `<bpm> BPM` quando ativo com host) | Tempo |
| Phase Lock | `phase_lock` | Bool (habilitado quando `tempo_sync` ativo) | Tempo |
| BPM Fallback | `tempo_bpm` | Float `30..300 BPM` (habilitado quando sync ativo sem BPM do host) | Tempo |
| Beats / Cycle | `tempo_division_beats` | Float `0.25..16.0 beats` (habilitado quando sync ativo) | Tempo |
| Output | `output_gain` | Float `0.25..2.0x` | Output |
| Medidores L/R | `getOutputMeterLeft/Right()` | Pico linear `[0..1]`, 28 segmentos âmbar/laranja + dBFS acessível | Output |

### Parâmetros preservados apenas para automação/presets (8 parâmetros internos de voicing)

`sweep_min`, `sweep_max`, `drift_amount`, `drift_rate_hz`, `pre_hpf_hz`, `sat_asymmetry`, `sat_out_trim` e `lamp_lag` permanecem registrados no APVTS com IDs, ranges e defaults inalterados.

---

## 6. Decisões relacionadas à compatibilidade

Após auditoria do build, testes congelados e pipeline de CI:

1. **Preservação do nome técnico e identificadores VST3 (`pico2vibe`)**:
   - `plugin/juce/CMakeLists.txt` mantém `Pico2VibePlugin`, `PRODUCT_NAME "pico2vibe"`, `COMPANY_NAME "pico2vibe"`, `PLUGIN_MANUFACTURER_CODE P2vb` e `PLUGIN_CODE P2vc`.
   - `plugin/juce/tests/ProductionCalibrationTest.cpp:300` verifica explicitamente `proc.getName() == "pico2vibe"` (teste protegido pela política de freeze M5.2 em [`AGENTS.md`](../AGENTS.md)).
   - `.github/workflows/vst.yml` valida e publica o artefato `pico2vibe.vst3`.
   - Portanto, na **UI-1**, o rebranding **LumniVibe** aplica-se à identidade visual da interface (`/// lumnivibe`), ao título de acessibilidade do editor (`"LumniVibe optical phase chorus / vibrato"`), ao SVG de referência e à documentação, garantindo 100% de compatibilidade com sessões DAW anteriores, CI e suítes M5.2. Uma eventual transição de `PRODUCT_NAME` para `LumniVibe` exige atualização coordenada de CI, política de compatibilidade VST3/DAW e autorização explícita fora de UI-1.
2. **Núcleo DSP e testes M4/M5 intactos**: zero arquivos alterados em `src/dsp/`, `docs/regression/m5-2/`, `plugin/juce/PluginProcessor.*` e `plugin/juce/tests/*`.

---

## 7. Screenshots da interface

Screenshots gerados via `Pico2VibePluginTests.exe` a partir do editor real em [`docs/screenshots/ui-1/`](screenshots/ui-1/):

- **Estado padrão (`1000 × 480`, 100%)**: [`editor-default.png`](screenshots/ui-1/editor-default.png)
- **Tempo Sync habilitado com host a `137.0 BPM` + medidores ativos**: [`editor-sync-enabled.png`](screenshots/ui-1/editor-sync-enabled.png)
- **Tempo Sync sem BPM do host (fallback ativo) + Bypass habilitado**: [`editor-sync-fallback-bypass.png`](screenshots/ui-1/editor-sync-fallback-bypass.png)
- **Bypass habilitado (`1000 × 480`)**: [`editor-bypass.png`](screenshots/ui-1/editor-bypass.png)
- **Escala 125% (`1250 × 600`)**: [`editor-scale-125.png`](screenshots/ui-1/editor-scale-125.png)
- **Escala 150% (`1500 × 720`)**: [`editor-scale-150.png`](screenshots/ui-1/editor-scale-150.png)
- **Escala 200% (`2000 × 960`)**: [`editor-scale-200.png`](screenshots/ui-1/editor-scale-200.png)

---

## 8. Testes realizados

| Suíte / Ferramenta | Escopo | Resultado |
|---|---|---|
| Compilação `build/ui-1/vst` (Ninja + GCC 14.2.0 Release, `-Wall -Wextra`) | Plugin VST3 + 11 executáveis de teste + `m4_benchmark` | **Sucesso** (zero warnings nos arquivos `PluginEditor.cpp` e `plugin/juce/ui/*`) |
| `ctest --test-dir build/ui-1/vst -C Release --output-on-failure` | 11 suítes JUCE (`juce_plugin_smoke_test`, `host_sync_invariance_test`, `host_phase_convergence_test`, `host_transport_discontinuity_test`, `preset_transition_test`, `mono_layout_test`, `bypass_transition_test`, `automation_stress_test`, `state_restore_stress_test`, `realtime_allocation_test`, `production_calibration_test`) | **11/11 aprovados** (`51.40 s`) |
| `ctest --test-dir build/m5-2/desktop --output-on-failure` | 35 suítes DSP desktop (incluindo `production_b_refit_equivalence_test` e `studio_compatibility_test`) | **35/35 aprovados** (`107.33 s`) |
| `pluginval.exe` strictness level 8 (`--skip-gui-tests`, seed `0x7f78bbf`) | Validação headless VST3 equivalente ao CI | **SUCCESS** (código de saída `0`) |
| `pluginval.exe` strictness level 8 (com testes de GUI, seed `0x7f78bbf`) | Abertura/fechamento de editor durante processamento + Editor Automation | **SUCCESS** (código de saída `0`) |

---

## 9. Limitações conhecidas

- **Câmara óptica estática**: em UI-1, a câmara usa desenho vetorial estático como placeholder de alta clareza até a produção dos assets fotorrealistas na **UI-2** e integração da telemetria observacional na **UI-3**.
- **Optical Lab indisponível**: o selo `OPTICAL LAB · COMING SOON` é intencionalmente não interativo até a etapa **UI-4**.
- **`vst3 validator` externo (Steinberg)**: no ambiente Windows local, o `pluginval` ignora a sub-etapa opcional `vst3 validator` por ausência de caminho configurado para o binário standalone da Steinberg; todas as verificações nativas VST3 strictness 8 do `pluginval` (incluindo GUI) foram executadas e aprovadas.
- **Métricas de escala**: testado por renderização real em `100%` (`1000 × 480`), `125%` (`1250 × 600`), `150%` (`1500 × 720`) e `200%` (`2000 × 960`), além de proporção forçada `1000 × 510` e `1260 × 765` no smoke test; verificação visual interativa em monitor físico HiDPI de DAW específica fica pendente para inspeção manual em host.

---

## 10. Preparação para UI-2

`OpticalChamberComponent` já expõe o contrato necessário para substituição direta dos elementos gráficos sem refatoração do editor:

- `OpticalChamberComponent::LayerSlot`: `Background`, `LdrCells`, `LampBase`, `LampBulb`, `GlowOverlay`, `GlassOverlay`.
- `setLayerImage(LayerSlot, juce::Image)` e `clearLayerImages()`: quando ao menos uma camada válida é fornecida, o `paint()` compõe as imagens em ordem com `highResamplingQuality` dentro da cavidade da janela de inspeção; caso contrário, renderiza o placeholder vetorial estático.
- `OpticalChamberComponent::OpticalVisualState` e `setVisualState(...)`: estrutura puramente observacional preparada para **UI-3**, sem timers internos nem acoplamento direto ao DSP em UI-1.

---

## 11. Diferenças em relação à referência conceitual e justificativas

1. **Remoção do subtítulo `"OPTICAL MODULATION"`**: removido explicitamente conforme Seção 5 da especificação UI-1 para centralizar verticalmente o logotipo `/// lumnivibe` e evitar redundância com o módulo `MODULATION`.
2. **Valores numéricos e unidades reais do APVTS**: enquanto a imagem conceitual exibia valores ilustrativos (`1.20 Hz`, `0.70`, `1.25x`, `0.60`, `1.20`, `0.02`, `1.00x`), a interface implementa os valores reais do preset default `Classic Uni-Vibe` (`0.78 Hz`, `0.76`, `0.50`, `0.25`, `1.55x`, `-0.10`, `0.46`, `0.00`, `1.07x`) e os sufixos reais dos parâmetros (`beats` em `BEATS / CYCLE`, `BPM` em `BPM FALLBACK`).
3. **Leitura de BPM do host no botão `SYNC`**: quando `tempo_sync` está ativo e o host fornece BPM (ex.: `137.0 BPM`), o botão exibe o andamento ativo do host enquanto `BPM FALLBACK` permanece desabilitado sem sobrescrever o parâmetro automatizável, preservando o contrato existente de sincronização.
4. **Placeholder não interativo para Optical Lab**: em vez de um botão expansível aparentemente clicável (`▼ OPTICAL LAB` da referência), foi adotado um selo rebaixado não clicável `OPTICAL LAB · COMING SOON` com tooltip informativo, conforme Seção 7.7.
5. **Câmara óptica vetorial estática**: implementada via `juce::Path` pré-computado como fundação procedural limpa e livre de alocações, aguardando os assets em camadas fotorrealistas da **UI-2** e a modulação visual da **UI-3**.
