# LumniVibe Beta 1 — Guia de Testes

Obrigado por testar o **LumniVibe Beta 1**, um efeito digital de modulação óptica (chorus / vibrato) inspirado em circuitos clássicos do tipo Uni-Vibe.

> **Nota de identificação**: nesta fase Beta 1, a interface exibe a marca **LumniVibe**, mas o arquivo e o nome técnico do plugin ainda são **`pico2vibe`** (`pico2vibe.vst3`). Na lista de plugins da sua DAW, procure por **`pico2vibe`**. Isso preserva compatibilidade com sessões anteriores; a migração definitiva do nome técnico será feita futuramente de forma controlada.

---

## 1. Instalação (Windows x64 — VST3)

1. Extraia o arquivo `LumniVibe-Beta1-Windows-x64.zip`.
2. Copie a pasta inteira **`pico2vibe.vst3`** para o diretório padrão de plugins VST3 do Windows:
   ```text
   C:\Program Files\Common Files\VST3\
   ```
3. Abra (ou reinicie) sua DAW e faça uma nova varredura de plugins (*rescan*).
4. Insira **`pico2vibe`** em uma pista ou barramento de áudio mono ou estéreo.

O bundle é autocontido (os assets gráficos da câmara óptica estão embutidos dentro do plugin). Não é necessário instalar runtimes adicionais para a build Beta 1.

> **Aviso de escopo de plataforma**: este pacote privado foi compilado e validado exclusivamente para **Windows x64 (VST3)**. Outras plataformas (macOS/Linux) e formatos (AU/AAX) não fazem parte desta rodada.

---

## 2. Controles da interface

### Barra superior (Header)
- **PRESET**: carrega um dos 12 presets de fábrica. Qualquer edição em um parâmetro musical muda o seletor para **`Custom`**.
- **A / B**: dois slots de comparação instantânea (veja a Seção 4).
- **VOICING**: seleciona o caráter base do circuito óptico (16 voicings disponíveis).
- **QUALITY**: alterna entre `Eco`, `Standard` e `High` (veja a Seção 6).
- **BYPASS**: desativa o processamento com rampa suave de 20 ms para o sinal seco (*dry*), sem cliques. O estado visual da câmara óptica acompanha o bypass imediatamente.

### Módulo `MODULATION`
- **RATE**: velocidade manual do oscilador de modulação (`0.02 Hz` a `12.00 Hz`). Fica desabilitado quando `SYNC` está ativo.
- **DEPTH**: intensidade da varredura óptica (`0.00` a `1.00`).
- **MIX**: equilíbrio entre sinal direto e sinal processado (`0.00` a `1.00`; em `1.00` produz efeito puramente vibrato/úmido).
- **FEEDBACK**: realimentação musical do filtro de fase (`0.00` a `0.65`), reforçando o caráter vocal e ressonante.

### Módulo `CHARACTER`
- **DRIVE**: ganho de entrada e saturação estilo transistor (`0.50x` a `6.00x`).
- **TONE**: inclinação tonal (`-1.00` mais escuro a `+1.00` mais brilhante).
- **WIDTH**: abertura da imagem estéreo (`0.00` a `1.35`).
- **NOISE**: textura sutil de ruído de fundo (`0.00` a `1.00`).

### Módulo `TEMPO`
- **SYNC**: sincroniza a modulação ao andamento da DAW (exibe o BPM do host quando disponível).
- **PHASE LOCK**: alinha o ciclo de modulação à linha do tempo da DAW durante a reprodução (veja a Seção 5).
- **BPM FALLBACK**: andamento usado (`30` a `300 BPM`) quando o `SYNC` está ativo, mas o host não informa BPM.
- **BEATS / CYCLE**: duração de um ciclo completo da modulação em tempos (`0.25` a `16.00` beats).

### Módulo `OUTPUT`
- **OUTPUT**: ganho de saída (`0.25x` a `2.00x`).
- **Medidores estéreo (L / R)**: leitura de pico da saída após o estágio de condicionamento/segurança.

### Parâmetros adicionais via automação da DAW
Além dos controles visíveis no painel principal, o plugin expõe via automação/estado do host os parâmetros finos usados pelos presets: `Sweep Min`, `Sweep Max`, `Drift Amount`, `Drift Rate`, `Pre HPF`, `Saturation Asymmetry`, `Saturation Trim` e `Lamp Lag`.

---

## 3. Presets de fábrica e Voicings

Ao carregar um preset de fábrica, o plugin preserva os controles globais **`Quality`** e **`Bypass`**.

### 12 presets de fábrica
| Preset | Voicing base | Característica geral |
|---|---|---|
| Classic Uni-Vibe | Classic Chorus | Ponto de partida equilibrado |
| Shin-ei Dark | Vintage Uni-Vibe Chorus | Timbre mais escuro, com leve ruído e drift |
| Deja Lead | Trower Lead | Mais drive e presença para solos |
| Voodoo Wide | Wide Stereo Dream | Imagem estéreo ampla |
| Modern Hi-Fi | Modern Hi-Fi Phase Vibe | Resposta mais limpa e controlada |
| Classic Vibrato | Classic Vibrato | `Mix 1.00`, modulação de fase/pitch sem sinal direto |
| Hendrix Deep | Deep Hendrix Swirl | Varredura profunda com feedback elevado e lâmpada mais lenta |
| Gentle Clean | Gentle Clean Vibe | Movimento sutil para acordes limpos |
| Rotary Fast | Fast Rotary-ish Vibe | Velocidade alta (`4.60 Hz`) com resposta térmica mais rápida |
| Bass Anchor | Bass/Synth Friendly | Baixo feedback e corte de graves reduzido |
| Lamp Drift | Lo-Fi Lamp Drift | Assimetria e drift orgânico com leve textura |
| Psychedelic Slow | Psychedelic Slow Sweep | Varredura muito lenta (`0.16 Hz`) e profunda |

### 16 voicings disponíveis
`Classic Chorus`, `Classic Vibrato`, `Deep Throb`, `Modern Wide`, `Vintage Uni-Vibe Chorus`, `Deep Hendrix Swirl`, `Trower Lead`, `Gentle Clean Vibe`, `Wide Stereo Dream`, `Vintage Vibrato`, `Shallow Always-On`, `Psychedelic Slow Sweep`, `Fast Rotary-ish Vibe`, `Bass/Synth Friendly`, `Lo-Fi Lamp Drift`, `Modern Hi-Fi Phase Vibe`.

---

## 4. Comparação A/B

- Clique em **`A`** ou **`B`** na barra superior para alternar entre duas configurações independentes.
- Os slots A e B guardam apenas o estado musical (preset/voicing e parâmetros de som).
- **`Quality`** e **`Bypass`** são controles globais: permanecem inalterados ao alternar entre A e B, facilitando comparações justas.
- Ambos os slots são salvos e restaurados junto com o projeto da DAW.

---

## 5. Tempo Sync e Phase Lock

- Com **`SYNC` desligado** (`MANUAL Hz`), a velocidade é controlada por **`RATE`** (`0.02`–`12 Hz`).
- Com **`SYNC` ligado**:
  - Se a DAW informar andamento (`HOST SYNC`), o plugin segue o BPM do projeto (faixa efetiva sincronizada de até `20 Hz` em subdivisões rápidas e BPM alto).
  - Se a DAW não informar andamento (`FALLBACK BPM`), o plugin usa o controle **`BPM FALLBACK`**.
- Com **`PHASE LOCK` ligado** durante a reprodução em `HOST SYNC`, o ciclo de modulação se alinha à posição PPQ da timeline (incluindo saltos de loop ou reposicionamento do cursor). Quando o transporte para ou não há BPM do host, o travamento de fase é liberado automaticamente.

---

## 6. Câmara óptica animada e Optical Lab

A janela central (**`OPTICAL CHAMBER`**) é uma visualização em tempo real do estado real da lâmpada virtual do motor de áudio:
- A intensidade luminosa acompanha diretamente o brilho térmico do filamento (incluindo aquecimento e resfriamento assimétricos), sem animação artificial independente.
- Com **`BYPASS`** ativado, a janela escurece imediatamente, embora o modelo óptico interno continue evoluindo em segundo plano para retomar em fase ao desativar o bypass.
- Em processamento suspenso pela DAW (quando o host interrompe chamadas de áudio), a imagem permanece estacionada no último estado válido.
- A barra inferior exibe o aviso **`OPTICAL LAB · COMING SOON`**. O **Optical Lab** (painel avançado de inspeção óptica) ainda **não está disponível** nesta versão Beta 1.

---

## 7. Modos de qualidade

Os três modos reportam **`0` amostras de latência** ao host:
- **`Eco`**: menor uso de CPU.
- **`Standard`** (padrão): equilíbrio recomendado para uso geral.
- **`High`**: estágio adicional de antialiasing na seção não linear; maior uso de CPU.

---

## 8. Roteiro sugerido de avaliação musical

Se possível, experimente o plugin em diferentes fontes e contextos:

**Fontes sugeridas**
- Guitarra limpa
- Guitarra com overdrive
- Guitarra com fuzz
- Baixo
- Teclados e sintetizadores
- Piano elétrico
- Pads estéreo
- Sinais mono e estéreo

**Pontos para observar (use suas próprias palavras, inclusive críticas ou problemas)**
1. Naturalidade da modulação
2. Sensação de pulsação orgânica
3. Presença de médios
4. Profundidade da modulação
5. Articulação de acordes
6. Comportamento com distorções (overdrive/fuzz)
7. Musicalidade em diferentes velocidades (lentas, médias e rápidas)
8. Imagem estéreo (incluindo checagem em mono)
9. Utilidade dos presets de fábrica
10. Clareza e ergonomia da interface
11. Utilidade da câmara óptica animada
12. Estabilidade na DAW (abertura/fechamento, automação, salvar/reabrir sessão)
13. Consumo de CPU (incluindo múltiplas instâncias e redimensionamento da janela)
14. Artefatos sonoros ou comportamentos inesperados (cliques, ruídos, saltos de fase, travamentos)

---

## 9. Limitações conhecidas do Beta 1

- Nome técnico na DAW ainda aparece como **`pico2vibe`** (`pico2vibe.vst3`).
- **`Optical Lab`** ainda não está disponível (selo informativo não interativo no rodapé).
- Atualização visual da câmara óptica em **~60 Hz** (~5 quadros por ciclo no máximo manual de `12 Hz`).
- Renderização de software da câmara óptica (~`3,95 ms` por quadro no benchmark offline); em máquinas modestas com muitos editores abertos simultaneamente, vale observar o impacto de CPU gráfica e relatar no feedback.
- Pacote restrito a **Windows x64 VST3** para testes privados.

---

## 10. Como reportar problemas e enviar feedback

Use o arquivo **`BETA_FEEDBACK_TEMPLATE.md`** incluído no pacote e envie suas impressões (positivas, neutras ou negativas) diretamente ao responsável pelo teste.

Para bugs técnicos, informe sempre que possível:
- Sistema operacional, DAW e versão.
- Sample rate e tamanho de buffer.
- Passos exatos para reproduzir o problema.
- Se ocorreu com `Eco`, `Standard` ou `High`, e se envolvia `SYNC` / `PHASE LOCK`, automação ou reabertura de sessão.
