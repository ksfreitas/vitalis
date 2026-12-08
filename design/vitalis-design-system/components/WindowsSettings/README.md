Janela de configurações do Windows em WinUI 3: navegação lateral com ícones, páginas de cartões e uma linha por indicador mostrando o próprio ícone da bandeja ao vivo.

O consumidor fornece a janela nativa (Mica, barra de título do sistema), os controles do Windows App SDK e o estado salvo. O Vitalis desenha só os glifos de navegação e o ícone de bandeja dentro de cada linha.

**Estrutura (WinUI 3 + Windows Community Toolkit)**

- `NavigationView` em `PaneDisplayMode="Left"`, com `IconSourceElement` de cada item vindo dos glifos do Vitalis (engrenagem, barras, disco, controles deslizantes, info). Não use ícones de outros apps.
- Cada página: título em `TitleLargeTextBlockStyle`, seções em `BodyStrongTextBlockStyle`, conteúdo em `SettingsCard` e `SettingsExpander` (CommunityToolkit.WinUI.Controls.SettingsControls), 4 px entre cartões e 24 px antes de cada seção.
- Todo cartão tem `HeaderIcon` (glifo de 16 px a 20 px), `Header` e `Description` em uma frase. O controle fica à direita.

**Geral**

- Inicialização: Iniciar com o Windows (`ToggleSwitch`) e Intervalo de atualização (`ComboBox` com 0,5 s, 1 s, 2 s e 5 s, em vez de campo numérico).
- Processos listados: `NumberBox` com número de 1 a 50.
- Bandeja: Várias placas gráficas (`ComboBox`, em vez de botões de opção) e Ícone nítido a 100%.

**Indicadores**

- No topo, a pré-visualização nas barras clara e escura lado a lado, a 150%, com o relógio.
- Uma `SettingsExpander` por indicador. O `HeaderIcon` é o ícone real da bandeja, desenhado a 32 px sobre um quadrado de 40 px na cor da barra de tarefas. A descrição resume o estilo e os limiares, ou diz "Oculto na bandeja".
- No cabeçalho: alça de arrastar à esquerda (`ListView` com `CanReorderItems`), interruptor "Mostrar na bandeja" à direita. Arrastar substitui os botões de subir e descer.
- Dentro: Estilo, Limiares (Atenção e Crítico em `NumberBox` com a unidade), Colorir valor em alerta, Manter histórico enquanto oculto. Download e upload trocam Limiares por Unidade (Automática, KiB/s, MiB/s, bit/s).
- "Restaurar padrão" ao lado do título da seção.

**Discos**

- "Adicionar disco" como botão de destaque no topo, ao lado do título.
- Uma `SettingsExpander` por disco: ícone de bandeja com o rótulo escolhido, volume, porcentagem ocupada com barra fina, e Remover (desativado com dica no disco do sistema). Dentro: Rótulo na bandeja (1 a 4 caracteres, atualiza o ícone enquanto digita) e Volume.

**Opcionais**

- Taxa de quadros: `SettingsCard` com interruptor.
- Latência: `SettingsExpander` com interruptor no cabeçalho; dentro, Destino (`ComboBox`) e Endereço, desativado enquanto o destino for o gateway.

**Sobre**

- Cartão com o ícone do app a 40 px, nome, versão, licença e autor.
- `InfoBar` informativa "Mantenha os indicadores visíveis" com botão que abre `ms-settings:taskbar`.
- Atualizações em cartão com botão; Licenças em `SettingsExpander`.

**Janela estreita**

- Nada é cortado: o controle de um cartão desce para a linha de baixo, alinhado à direita, quando não cabe ao lado do texto (no WinUI, `SettingsCard` faz isso sozinho abaixo de 476 px de largura). A lista de discos rola dentro do próprio cartão.
- Atenção e Crítico quebram como pares, nunca separando o rótulo do campo.
- Abaixo de 780 px a navegação mostra só os ícones (`PaneDisplayMode="LeftCompact"`).

**Não faça**

- Não pinte a janela com as cores do Vitalis: a cor de destaque, o fundo Mica e os controles seguem o Windows.
- Não use texto solto fora de cartões, nem botões de subir e descer para ordenar.
