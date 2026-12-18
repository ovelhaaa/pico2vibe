# UI-2 — LumniVibe: Photorealistic Optical Chamber

- **Identidade visual**: **LumniVibe** (nome técnico e identificadores VST3 Beta 1 preservados como `pico2vibe` / `pico2vibe.vst3`, `P2vb` / `P2vc`)
- **Base congelada de DSP**: `M5.2` (`LUMNIVIBE_BETA1_BREFIT_V1`, calibração `B_REFIT` / `cand_b_refit`, fingerprint `a13b23431654e7ab`)
- **Escopo**: Substituição da câmara óptica vetorial provisória (UI-1) por composição raster fotorrealista de duas camadas incorporadas via `BinaryData`, mais refinamentos visuais pontuais e harness diagnóstico de luminosidade — zero alterações no motor DSP, parâmetros APVTS, presets, voicings ou referências congeladas.

---

## 1. Assets utilizados e verificação de alinhamento

Os dois assets fotorrealistas fornecidos pelo usuário foram convertidos sem perdas (de RGB JPEG para RGB PNG, sem edição de pixels, recorte, reescala ou deslocamento) para `plugin/juce/assets/`:

| Asset | Arquivo | Dimensões | Modo | Tamanho PNG | Luminância média RGB |
|---|---|---:|---|---:|---:|
| Câmara apagada (`OFF`) | [`plugin/juce/assets/optical_chamber_off.png`](../plugin/juce/assets/optical_chamber_off.png) | `1681 × 936` | `RGB` | `1.556.582 B` (`1,48 MiB`) | `32,7415` |
| Câmara acesa (`ON`) | [`plugin/juce/assets/optical_chamber_on.png`](../plugin/juce/assets/optical_chamber_on.png) | `1681 × 936` | `RGB` | `1.779.293 B` (`1,70 MiB`) | `38,7538` |

Verificações geométricas executadas antes da integração:

- **Dimensões idênticas**: ambos os arquivos possuem exatamente `1681 × 936` px (razão de aspecto `1,7959:1`).
- **Polaridade confirmada**: `mean(ON) > mean(OFF)` (`+6,01` RGB global; **`+28,40` RGB** na região central do bulbo/filamento).
- **Alinhamento estrutural**: correlação cruzada de magnitude de gradiente (invariante à iluminação) entre `OFF` e `ON` nos parafusos, moldura, soquete de latão e quatro células CdS LDR confirmou registro estável sem deslocamento perceptível na escala de exibição (`384 × 214` px a 100%, `768 × 428` px a 200%). Pequena variação sub-pixel residual (`dy ≈ +1 px` na resolução nativa de `936 px`, equivalente a `~0,23 px` na janela em `100%`) e os 4 cantos pretos da moldura metálica arredondada foram auditados visualmente na mistura 50%, sem ghosting perceptível.
- **Raio de canto da moldura metálica**: medido diretamente na imagem `OFF` como `172 px / 936 px = 0,1838` (`kBezelCornerRadiusRatio = 0.184f`), permitindo recorte limpo dos 4 triângulos pretos externos contra o painel `#222222` sem adicionar moldura duplicada.

---

## 2. Arquitetura de composição gráfica

A arquitetura anterior de 6 slots (`LayerSlot` + ~200 linhas de desenho vetorial procedural) em [`plugin/juce/ui/OpticalChamberComponent.h`](../plugin/juce/ui/OpticalChamberComponent.h) e [`.cpp`](../plugin/juce/ui/OpticalChamberComponent.cpp) foi simplificada para o modelo exato de duas imagens completas sobrepostas com interpolação **linear em alpha**:

1. **Sombra de assentamento**: `fillRoundedRectangle(targetBounds.translated(0.0f, 1.0f), bezelCornerRadius)` em `0x70050504`, assentando fisicamente a moldura metálica fotorrealista no painel fosco `#222222`.
2. **Recorte de moldura**: `windowClipPath` pré-calculado apenas em `resized()` / troca de imagem, acompanhando o raio circular da moldura dos assets.
3. **Camada inferior (`OFF`)**: desenhada sempre em opacidade `1.0f` (`juce::RectanglePlacement::centred`, preservando proporção dentro de `targetBounds`).
4. **Camada superior (`ON`)**: desenhada na mesma posição e escala (`targetBounds`, `juce::RectanglePlacement::centred`) com opacidade linear `alpha = getEffectiveLampBrightness()` no intervalo `[0.0, 1.0]`.
5. **Reamostragem**: `juce::Graphics::highResamplingQuality` em ambas as camadas, restaurando `g.setOpacity(1.0f)` ao final.

Equivalência direta:

```cpp
result = offImage * (1.0f - alpha) + onImage * alpha;
```

Nenhuma curva de gamma, função de transferência artificial, mudança de escala, oscilador visual ou imagem intermediária por frame foi introduzida.

---

## 3. Gerenciamento de recursos binários e memória

Os PNGs foram incorporados diretamente ao binário via `juce_add_binary_data` em [`plugin/juce/CMakeLists.txt`](../plugin/juce/CMakeLists.txt):

```cmake
juce_add_binary_data(LumniVibeAssets
  HEADER_NAME "LumniVibeBinaryData.h"
  NAMESPACE lumnivibe::assets
  SOURCES
    assets/optical_chamber_off.png
    assets/optical_chamber_on.png)
set_target_properties(LumniVibeAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
```

- **Autocontido**: `libLumniVibeAssets.a` é vinculado `PRIVATE` a `Pico2VibePlugin`, embutindo ambos os assets no `pico2vibe.vst3` (`13.916.208 B` / `13,27 MiB` Release x64) e em todos os executáveis de teste, sem qualquer acesso a disco ou dependência de caminhos externos.
- **Decodificação única e compartilhamento entre instâncias**: `loadEmbeddedAssets()` usa `juce::ImageCache::getFromMemory(...)` no construtor de `OpticalChamberComponent`. As imagens são decodificadas uma única vez, compartilhadas com contagem de referência entre múltiplas instâncias simultâneas do editor (validado no smoke test com duas instâncias abertas), mantidas em cache durante reaberturas rápidas e liberadas automaticamente via `DeletedAtShutdown` sem vazamentos.
- **Zero alocações em `paint()`**: `targetBounds`, `windowClipPath` e `bezelCornerRadius` são cacheados em `rebuildGeometry()`.
- **Repaints sob demanda**: `shouldRepaintForAlphaChange(...)` só solicita `repaint()` quando o `alpha` efetivo varia em `>= 1/512` (~meio passo de quantização 8-bit) ou ao entrar/sair exatamente de `0.0f` ou `1.0f`.

---

## 4. Integração com `OpticalChamberComponent` e API

O estado permanece centralizado na única fonte de verdade `OpticalVisualState` (sem estado duplicado):

```cpp
struct OpticalVisualState {
    float lampBrightness = 0.72f;
    std::array<float, 4> ldrConductance { 0.5f, 0.5f, 0.5f, 0.5f };
    bool bypassed = false;
};
```

API pública principal:

| Método | Responsabilidade |
|---|---|
| `void setLampBrightness(float brightness)` | Sanitiza valores não finitos para `0.0f`, faz clamp em `[0.0f, 1.0f]`, exige message thread (`jassert`) e dispara `repaint()` apenas em mudança visual relevante. |
| `float getLampBrightness() const noexcept` | Retorna a luminosidade normalizada subjacente. |
| `float getEffectiveLampBrightness() const noexcept` | Retorna `0.0f` quando `bypassed == true`; caso contrário, `lampBrightness`. |
| `void setBypassed(bool bypassed)` | Atualiza o flag `bypassed` em `OpticalVisualState` sem perder `lampBrightness` subjacente (já conectado ao `timerCallback()` do `PluginEditor`). |
| `void setVisualState(const OpticalVisualState& state)` | Atualiza atomicamente toda a estrutura observacional (lâmpada, 4 LDRs sanitizados e bypass) na message thread. |
| `bool hasValidAssets() const noexcept` | Confirma que ambas as imagens estão válidas, não vazias e possuem dimensões idênticas. |
| `juce::Point<int> getAssetDimensions() const noexcept` | Retorna `{1681, 936}` para os assets incorporados. |
| `juce::Rectangle<float> getRenderedChamberBounds() const noexcept` | Expõe o retângulo exato de composição (útil para testes de razão de aspecto). |
| `void setChamberImages(juce::Image, juce::Image)` / `void reloadEmbeddedAssets()` | Hooks diagnósticos/de teste sem acoplamento ao DSP. |

---

## 5. Integração estética e refinamentos complementares

Mantendo a organização geral da UI-1 (`1000 × 480` px lógicos, razão `25:12`, escala `100%`–`200%`), sem subtítulo `"Optical Modulation"` e com o selo não interativo `OPTICAL LAB · COMING SOON`:

- **Encaixe da câmara óptica (`PluginEditor.cpp`)**: `opticalChamberPanel` permanece em `(300, 68, 400, 256)` — **`42,37%`** da largura útil da faixa principal (dentro do alvo `40–45%`). O `OpticalChamberComponent` recebeu bounds internos de `386 × 224 px`, resultando em renderização proporcional de **`384 × 213,8 px`** com margens mínimas e folga limpa em relação aos 4 parafusos de rack do painel.
- **Aumento dos 8 knobs de `MODULATION` e `CHARACTER` (~+15%)**:
  - Células 2×2 expandidas de `122 × 105 px` para `125 × 110 px` (`colGap = 6`, `rowGap = 4`).
  - `kLabelHeight` reduzido de `16` para `15 px` em `RotaryControlComponent.cpp`.
  - Em `LumniVibeLookAndFeel::drawRotarySlider`, `outerTickRadius = minDim * 0.472f` e `knobRadius = outerTickRadius - 6.2f`: o diâmetro dos knobs sobe de **`~48,9 px`** para **`~57,5 px`** (**+17,5% visual de raio/diâmetro útil**, sem sobreposições).
- **Legibilidade e contraste**:
  - Novo token `kTextOnDarkBright` (`#F2EEE4`) para rótulos de knobs, readouts *pill* e texto de `PHASE LOCK`.
  - Borda dos *pills* elevada para `#E08332` (`1.25 px`), fonte `11.0f` bold.
  - Arco laranja ativo dos knobs reforçado (`#F39C4F`, `alpha = 0.94`, espessura `2.2 px`) e ponteiro `2.4 px` em `#F7F3EA`.
  - Botões ativos (`A`, `B`, `SYNC`) com gradiente `#F6A252` → `#CE6A1E` e texto `#161513`; LEDs âmbar de `BYPASS` e `PHASE LOCK` com halo mais definido e ponto especular `#FFE5A8`.
  - Rótulos de cabeçalho (`PRESET`, `VOICING`, `QUALITY`, `BYPASS`) e `tempoModeLabel` aumentados de `9.5f` para `10.0f` bold; `PHASE LOCK` para `11.0f` bold.
- **Destaque do logotipo `/// lumnivibe` (`LumniVibeTheme.h`)**: wordmark elevado de `31.0f` para `34.5f` bold, barras inclinadas de `20 × 4,2 px` para `23 × 4,6 px` (`pitch = 8,0 px`) e sombra sutil (`0x22000000`, offset `+0,6 / +0,9`), preservando folga confortável antes do divisor vertical em `x = 268`.

---

## 6. Validação diagnóstica da composição alpha

Um harness exclusivamente de teste/diagnóstico foi adicionado a [`plugin/juce/PluginSmokeTest.cpp`](../plugin/juce/PluginSmokeTest.cpp) (zero novos parâmetros ou controles na UI de produção), exercitando os 7 níveis obrigatórios:

| Nível | `mean_rgb` (câmara inteira) | `bulb_rgb` (região central do bulbo) | Screenshot |
|---:|---:|---:|---|
| `0%` | `31,4633` | `36,1773` | [`editor-lamp-off.png`](screenshots/ui-2/editor-lamp-off.png) |
| `10%` | `31,2619` * | `38,2240` | [`editor-lamp-10.png`](screenshots/ui-2/editor-lamp-10.png) |
| `25%` | `32,2290` | `42,5235` | [`editor-lamp-25.png`](screenshots/ui-2/editor-lamp-25.png) |
| `50%` | `33,8489` | `49,7808` | [`editor-lamp-50.png`](screenshots/ui-2/editor-lamp-50.png) |
| `75%` | `34,8760` | `56,3204` | [`editor-lamp-75.png`](screenshots/ui-2/editor-lamp-75.png) |
| `90%` | `35,7734` | `60,6277` | [`editor-lamp-90.png`](screenshots/ui-2/editor-lamp-90.png) |
| `100%` | `37,1235` | `64,3316` | [`editor-lamp-on.png`](screenshots/ui-2/editor-lamp-on.png) |

*\* Nota técnica sobre `mean_rgb` em `10%`:* o renderer software `PixelARGB::blend` do JUCE realiza deslocamento truncado `>> 8` (equivalente a `255/256` em vez de arredondamento `/ 255`), introduzindo atenuação global de até `~0,8 LSB` sobre pixels escuros quando `0 < alpha < 1`. Na região útil do bulbo/filamento (`+28,15 LSB` de amplitude), o crescimento é estritamente monotônico em todos os 7 níveis e visualmente contínuo em todas as capturas.

Também validados no harness:
- Clamping de `-0.5f → 0.0f` e `1.5f → 1.0f`, sanitização de `NaN` / `+inf` / `-inf` para `0.0f` (em `lampBrightness` e `ldrConductance[0..3]`).
- Propagação de `bypass` para `getEffectiveLampBrightness() == 0.0f` preservando o brilho subjacente.
- Razão de aspecto da câmara preservada com `< 1%` de erro em `100%`, `150%` e `200%`.
- Duas instâncias simultâneas do editor com assets válidos compartilhados.
- Invariância bit a bit do áudio renderizado durante sweep pelos 7 níveis de luminosidade e redimensionamento.

---

## 7. Screenshots e animação

Todos os artefatos abaixo foram renderizados diretamente do editor real em [`docs/screenshots/ui-2/`](screenshots/ui-2/):

- **Lâmpada apagada (`0%`, `1000 × 480`)**: [`editor-lamp-off.png`](screenshots/ui-2/editor-lamp-off.png)
- **Níveis intermediários (`1000 × 480`)**:
  - [`editor-lamp-10.png`](screenshots/ui-2/editor-lamp-10.png) (`10%`)
  - [`editor-lamp-25.png`](screenshots/ui-2/editor-lamp-25.png) (`25%`)
  - [`editor-lamp-50.png`](screenshots/ui-2/editor-lamp-50.png) (`50%`)
  - [`editor-lamp-75.png`](screenshots/ui-2/editor-lamp-75.png) (`75%`)
  - [`editor-lamp-90.png`](screenshots/ui-2/editor-lamp-90.png) (`90%`)
- **Lâmpada acesa (`100%`, `1000 × 480`)**: [`editor-lamp-on.png`](screenshots/ui-2/editor-lamp-on.png)
- **Escalas HiDPI (`lamp = 75%`)**:
  - [`editor-scale-150.png`](screenshots/ui-2/editor-scale-150.png) (`1500 × 720`)
  - [`editor-scale-200.png`](screenshots/ui-2/editor-scale-200.png) (`2000 × 960`)
- **Estados combinados adicionais**:
  - [`editor-sync-host.png`](screenshots/ui-2/editor-sync-host.png) (host sync `137.0 BPM`, `PHASE LOCK`, medidores L/R ativos e `BYPASS` apagando a câmara)
  - [`editor-sync-fallback-bypass.png`](screenshots/ui-2/editor-sync-fallback-bypass.png) (fallback BPM + `BYPASS`)
  - [`editor-large.png`](screenshots/ui-2/editor-large.png) (`1260 × 765`)
- **Animação cíclica real (`0% → 100% → 0%`, 24 frames, `386 × 224`, `90 ms/frame`)**: [`optical-chamber-cycle.gif`](screenshots/ui-2/optical-chamber-cycle.gif)

---

## 8. Resultados dos testes de regressão

| Suíte / Ferramenta | Escopo | Resultado |
|---|---|---|
| Build `build/ui-2/vst` (Ninja + GCC 14.2.0 Release, `--parallel 2`) | `LumniVibeAssets`, `pico2vibe.vst3`, 11 executáveis de teste e `m4_benchmark` | **Sucesso** (zero warnings em `PluginEditor.cpp` e `plugin/juce/ui/*`) |
| `ctest --test-dir build/ui-2/vst -C Release --output-on-failure` | 11 suítes JUCE (`juce_plugin_smoke_test`, `host_sync_invariance_test`, `host_phase_convergence_test`, `host_transport_discontinuity_test`, `preset_transition_test`, `mono_layout_test`, `bypass_transition_test`, `automation_stress_test`, `state_restore_stress_test`, `realtime_allocation_test`, `production_calibration_test`) | **11/11 aprovados** (`53,54 s`) |
| `ctest --test-dir build/m5-2/desktop --output-on-failure` | 35 suítes DSP desktop congeladas (incluindo `production_b_refit_equivalence_test` e `studio_compatibility_test`) | **35/35 aprovados** (`110,02 s`) |
| `pluginval.exe` strictness 8 (headless, seed `0x7f78bbf`) | Validação VST3 completa sem GUI (`build/ui-2/pluginval/headless.log`) | **SUCCESS** (`exit code 0`) |
| `pluginval.exe` strictness 8 (com GUI, seed `0x7f78bbf`) | Abertura/fechamento de editor durante processamento + `Editor Automation` (`build/ui-2/pluginval/gui.log`) | **SUCCESS** (`exit code 0`) |

Verificação de integridade `git status` / `git diff`: **zero alterações** em `src/dsp/`, `docs/regression/m5-2/`, `plugin/juce/PluginProcessor.*`, `plugin/juce/RuntimeSync.h` e `plugin/juce/tests/*`.

---

## 9. Limitações conhecidas

- **Acoplamento temporal ao DSP ainda não realizado**: em UI-2, a luminosidade da câmara permanece estática em `0.72f` (ou `0.0f` em `bypass`) durante o uso normal; o ciclo animado é produzido apenas pelo harness diagnóstico. A conexão observacional com o estado real da lâmpada virtual pertence à **UI-3**.
- **Optical Lab indisponível**: o selo `OPTICAL LAB · COMING SOON` permanece intencionalmente não interativo até a **UI-4**.
- **Arredondamento `>> 8` no renderer software do JUCE**: gera diferença de `~0,8 LSB` em pixels escuros quando `0 < alpha < 1` (ver Seção 6). Não há artefato perceptível em inspeção visual normal, e não foram criadas cópias intermediárias por frame nem alterações internas no JUCE.
- **`vst3 validator` externo (Steinberg)**: ignorado pelo `pluginval` neste ambiente Windows por ausência do binário standalone configurado; todas as checagens VST3 strictness 8 nativas do `pluginval` (incluindo GUI) passaram.
- **GIF animado**: `optical-chamber-cycle.gif` usa paleta adaptativa de 256 cores por frame (`1,82 MiB`) para compatibilidade universal em viewers Markdown; a renderização real no plugin opera em 24/32-bit completo.

---

## 10. Orientações técnicas para a UI-3

1. **Canal exclusivamente observacional**: expor no `PluginProcessor` (via `std::atomic<float>` com `memory_order_relaxed` ou snapshot lock-free simples) a luminosidade instantânea da lâmpada virtual e, opcionalmente, os valores normalizados das quatro células CdS LDR — sem alocar memória, sem mutexes na thread de áudio e sem alterar o estado ou evolução temporal do modelo óptico.
2. **Thread da interface**: no `timerCallback()` de `Pico2VibeAudioProcessorEditor` (30 Hz existentes, ou taxa ajustada na UI-3 se desejado), montar um `OpticalChamberComponent::OpticalVisualState` com os valores lidos e chamar `opticalChamber.setVisualState(state)` — o próprio componente já filtra deltas abaixo de `1/512` para evitar repaints redundantes.
3. **Respeito ao freeze `AGENTS.md`**: qualquer leitura adicionada ao processor para telemetria visual deve preservar bit-for-bit a saída de áudio da calibração `B_REFIT` (`cand_b_refit`), passando intactos `production_calibration_test`, `realtime_allocation_test` e os 35 testes DSP desktop.
4. **Sem lógica térmica/oscilatória duplicada na UI**: toda a inércia térmica da lâmpada e resposta assimétrica das LDRs deve continuar vindo unicamente do modelo óptico real do DSP.
