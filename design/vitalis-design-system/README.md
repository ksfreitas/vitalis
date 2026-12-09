Vitalis é um monitor de sistema para Windows e macOS. O mesmo app aparece em duas superfícies pequenas — a bandeja ao lado do relógio e a barra de menus — e em painéis que abrem a partir delas. Uma só linguagem visual cobre as duas.

## Princípios

- **Interface nativa.** O sistema desenha janelas, molduras, menus, caixas de seleção, listas e barras de rolagem. Um painel mais alto que a área de trabalho, e uma lista com mais linhas do que cabem, usam a barra de rolagem do sistema. O Vitalis desenha só duas coisas: os ícones de bandeja e de barra de menus, e o conteúdo gráfico dentro dos painéis (anéis, gráficos, barras de processo).
- **Tudo é configurável.** Cada módulo tem visibilidade, estilo de exibição (rótulo + número, barra ou colunas no Windows; gráfico, colunas, barras, anel, glifo ou texto no Mac), ordem, limiares de alerta e a opção de desligar a cor de alerta. Nenhum ícone existe sem um interruptor em Configurações.
- **Arte própria e vetorial.** Todo desenho é SVG criado para o Vitalis, de tinta única, em grade de 16 px. Veja "Originalidade" abaixo antes de adicionar qualquer arte.
- **Pequeno primeiro.** Se um desenho não lê a 16 px sobre a barra de tarefas, ele não entra no sistema, por mais bonito que fique grande.

## Conteúdo e tom

- Idioma padrão: português do Brasil, com todos os textos traduzíveis. Trate a pessoa por "você" e escreva rótulos como substantivos curtos: "Processador", "Memória", "Rede", "Sensores".
- Unidades sempre separadas do número por espaço e com o separador decimal do idioma do sistema: `14,4 GiB`, `3,82 GHz`, `79°`, `1.513 rpm`, `25 KiB/s`. Unidades de tamanho e de taxa são binárias (KiB, MiB, GiB), com uma exceção: a taxa de rede em bit/s é decimal (kbit/s, Mbit/s, Gbit/s, Tbit/s; ver ADR 0015). Porcentagem sem espaço: `53%`.
- Estados têm palavra: "Normal", "Atenção", "Crítico". Nunca comunique estado só por cor.
- Sem emoji, sem exclamação, sem texto de marketing dentro do painel. Exemplo de linha de lista: `Editor de código — 22,5 GiB`.

## Fundamentos visuais

- **Temas.** Claro e Escuro, trocados pelo tema do sistema. No Windows a bandeja segue o tema da barra de tarefas, não o dos apps.
- **Superfícies.** Conteúdo do painel em `surface`; cartões em `surface-raised`; trilhos de gráfico em `surface-sunken`. Texto `ink` para valores e `ink-muted` para rótulos; nunca `ink-muted` abaixo de `caption` (11 px).
- **Cor de marca.** `brand` identifica o app e o item ativo. Não pinte módulos inteiros de `brand`; a cor dos dados vem de `series-a` a `series-f`.
- **Cor de dados.** Use as séries na ordem. A mesma métrica mantém a mesma série em todos os painéis: CPU usuário `series-a`, CPU sistema `series-b`, memória comprimida `series-c`, rede recebida `series-a` e enviada `series-b`. Séries que precisam ser distinguidas diferem em luminosidade, não só em matiz.
- **Estados.** `status-ok`, `status-warn` e `status-crit` colorem o preenchimento do medidor. No cabeçalho do painel não há linha de estado: o valor grande recebe a cor, `status-ok` mantém `ink`, `status-warn` e `status-crit` pintam o valor, e o estado indisponível fica esmaecido. A palavra do estado fica na leitura de tela e na dica da bandeja. Nenhum outro texto recebe cor de estado. Limiares padrão: atenção a partir de 70%, crítico a partir de 90%.
- **Tipografia.** Fonte do sistema (`sans`: Segoe UI Variable no Windows, SF Pro no Mac). Todo número usa `font-variant-numeric: tabular-nums`. Valores em colunas usam `readout` (mono). Nenhum arquivo de fonte é distribuído.
- **Espaço e forma.** Passos de `space-1` (4 px) a `space-6`. Cartões usam `radius-md`; barras e campos desenhados pelo app, `radius-sm`; anéis e pontos, `radius-round`. A moldura do painel e seus cantos são do sistema.
- **Foco.** Elementos próprios do app usam anel sólido de 2 px em `focus`. Controles nativos mantêm o foco do sistema.
- **Movimento.** Valores mudam sem animação nos ícones de bandeja (cada atualização é um novo bitmap). Dentro do painel, gráficos podem rolar na taxa de amostragem; respeite "reduzir movimento" do sistema.

## Iconografia

**Glifos de painel e de Mac.** Os glifos de `assets/Icons` vivem numa grade de 16 × 16 px, com traço de 1 px sobre coordenadas de meio pixel (`x.5`) e preenchimentos em coordenadas inteiras. Tinta única preta `#000000` (máscara): o app aplica `ink`, `tray-ink` ou a tinta do sistema. Sem gradiente, sombra ou cor embutida.

**Ícone de bandeja do Windows: rótulo em cima, número embaixo.** A bandeja é pequena e precisa ser lida de relance, então cada ícone diz *o quê* e *quanto* sempre no mesmo lugar:

- Rótulo curto em caixa alta: `CPU`, `GPU` (com o índice `GPU0`, `GPU1`… quando há uma por GPU), `MEM`, `SSD`, `TMP`. Rede: na linha do rótulo, uma seta sólida seguida de `DN` (download) ou `UP` (upload); na linha do número, o valor com a letra da unidade colada, no mesmo tamanho: K, M, G para bytes (`25K`, `181K`, `2M`; K, M, G = KiB/s, MiB/s, GiB/s) e k, m, g, t para bit/s, em passos decimais de 1000 (`850k`, `12m`, `12t`; k, m, g, t = kbit/s, Mbit/s, Gbit/s, Tbit/s; ver ADR 0015). Seta no vetor: 30% da altura e 26% da largura do ícone, haste fina (18% da largura da seta, mínimo 1 px) e ponta longa (60% da altura), com a base na linha de base do rótulo. Com quatro caracteres (`181K`) o número cai para 50% da altura do ícone. A 16 px no mestre de pixels: seta de 5 × 5 (haste de 1 px, ponta de 5 × 3) mais `DN`/`UP` em 3 × 5; número em dígitos de 4 × 7, ou de 3 × 5 quando tem quatro caracteres. Nunca use o caractere de seta da fonte.
- Número grande: dois dígitos, ou três quando preciso, sempre tabulares. Porcentagem sem o sinal de %.
- Fonte igual à do relógio da barra de tarefas: Segoe UI Variable Text (no Windows 10, Segoe UI). O número usa peso regular (400), como a hora e a data; o rótulo usa seminegrito (600) por ser bem menor. As duas linhas do ícone espelham as duas linhas do relógio.
- Estado: só o número muda de cor, para `status-warn` (≥70) ou `status-crit` (≥90), e a dica escreve o estado em palavra. O rótulo fica sempre em `tray-ink`.
- Download e upload são dois ícones. Um ícone nunca mostra dois valores.
- Estilos alternativos com o mesmo rótulo: `barra` (nível horizontal) e `colunas` (cinco últimas amostras). Ver `LiveMeters`.

## Renderização no Windows

O tamanho do ícone na bandeja depende da escala da tela. Numa tela 4K a 150% ou 200% ele tem 24 ou 32 pixels reais, não 16. O app **desenha o ícone de novo, no tamanho exato de pixels pedido, a cada mudança de valor, de escala ou de tema**, e nunca estica um bitmap (ver `WindowsRendering`).

- **100% · 16 px** (`icon-tray-100`): vetor com a fonte do sistema e hinting do DirectWrite. O mestre de pixels (fonte 3 × 5, dígitos 4 × 9) fica como opção "Ícone nítido" em Configurações.
- **125% · 20 px** (`icon-tray-125`): vetor com suavização (antialiasing) em tons de cinza.
- **150% · 24 px** (`icon-tray-150`): vetor com suavização.
- **200% · 32 px** (`icon-tray-200`): vetor com suavização.
- **250% ou mais · 40, 48 px…**: vetor com suavização.

- Leia o tamanho real pedido pelo sistema (`GetSystemMetricsForDpi(SM_CXSMICON, dpi)`) e o DPI do monitor da barra de tarefas. Redesenhe em `WM_DPICHANGED` e quando o tema da barra mudar.
- Desenhe em bitmap ARGB de 32 bits com alfa pré-multiplicado e fundo transparente; o sistema compõe sobre a barra.
- Texto: fonte do sistema em negrito com números tabulares e suavização em tons de cinza (não ClearType, que gera franjas coloridas sobre fundo transparente). Tamanhos e linhas de base sempre em pixels inteiros.
- Proporções no vetor: rótulo a 34% da altura do ícone (seminegrito), número a 64% (56% com três dígitos, peso regular), linha de base do número a 6% da borda inferior.
- Guarde em cache o bitmap por (valor, escala, tema) e atualize no máximo uma vez por segundo.

**Regras.**

- Não redesenhe um glifo ou rótulo para um módulo só.
- Unidades sempre binárias: KiB, MiB, GiB, KiB/s, MiB/s. Nunca KB, MB ou GB. Única exceção: a taxa de rede em bit/s é decimal, com passos de 1000 (kbit/s, Mbit/s, Gbit/s, Tbit/s), também nos painéis de detalhe; ver ADR 0015.
- Antes de aprovar uma arte nova de bandeja: confira a 16, 20, 24, 32 e 48 px, sobre `taskbar` claro e escuro, ampliada com grade de pixels.

## Plataformas

**Windows**

- Superfície: ícones de notificação ao lado do relógio, sempre 16 px lógicos por ícone (`WindowsTray`).
- Janela de detalhe: painel nativo (flyout) ancorado no ícone.
- Cor do ícone: `tray-ink`, pelo tema da barra de tarefas.
- Formatos: rótulo + número, barra ou colunas.
- Várias GPUs: um ícone com o maior uso, ou um por GPU; sempre um só popup (`GpuPanel`).
- Ícones escondidos: o Windows 11 pode ocultar ícones novos; oriente a fixar.
- Configurações: janela WinUI 3 com `NavigationView` e cartões (`WindowsSettings`).

**macOS**

- Superfície: itens na barra de menus, com largura livre (`MenuBarItems`).
- Janela de detalhe: popover nativo ancorado no item.
- Cor do ícone: `tray-ink`, pela aparência da barra de menus; o app desenha o item numa camada (ADR 0014).
- Formatos: gráfico, colunas, barras, anel, glifo + valor ou só texto, por módulo.
- Várias GPUs: um item com o maior uso; mesmo popup.
- Itens escondidos: os que não cabem na barra são ocultados pelo sistema.
- Configurações: janela SwiftUI no estilo dos Ajustes do Sistema do macOS 27 (`MacSettings`).

## Detalhe ao clicar ou pelo teclado

Todo indicador, no Windows e no Mac, abre o painel do módulo com um clique ou pelo teclado (ver `HoverDetail`); passar o mouse mostra só a dica. O painel traz o valor atual, um histórico com seletor de intervalo (1 hora, 6 horas, 12 horas, 24 horas, 7 dias), números secundários e os processos que mais usam o recurso. Há um painel para CPU, memória, disco e rede (ver `ModuleDetails`) e um popup único para todas as GPUs (ver `GpuPanel`). Gráficos de CPU, GPU e memória usam barras empilhadas; disco e rede usam barras espelhadas. Cada série tem legenda com nome e o valor do instante aparece em texto ao passar o mouse no gráfico.

## Originalidade

Este sistema não pode se parecer com outro monitor do mercado nem reproduzi-lo. Para cada arte nova:

- Desenhe do zero (grade de 16 px ou mestre de pixels de bandeja); não trace, não decalque e não exporte arte de outros aplicativos nem de bibliotecas de símbolos dos sistemas operacionais.
- Não use nome, glifo, combinação de cores, disposição de painel ou texto de interface de outro monitor de sistema. Os glifos do Vitalis vêm de formas geométricas simples (quadrado, círculo, seta) e são distintos entre si.
- Use apenas fontes do sistema, sem copiar arquivos de fonte para o produto.
- Guarde cada SVG novo em `assets/Icons` ou `assets/Logo` com uma nota de uso e a data de criação no histórico do arquivo.
