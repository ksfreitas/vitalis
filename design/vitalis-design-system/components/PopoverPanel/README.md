Conteúdo gráfico de um painel de módulo: cabeçalho, anéis, gráfico de histórico e lista de processos, sobre `surface`.

O consumidor fornece a moldura (flyout no Windows, popover no Mac), os dados e o tema. O painel desenha apenas o conteúdo.

- Cartões em `surface-raised` com `radius-md` e `space-3` de padding; `space-2` entre cartões.
- Valores em `metric-hero` ou `metric-value`; rótulos em `caption`; números tabulares.
- O valor de `metric-hero` usa a cor do estado: `ink` no normal, `status-warn` na atenção, `status-crit` no crítico; indisponível fica esmaecido. Não há linha de estado sob o valor: a palavra do estado fica na leitura de tela (nome do cabeçalho) e na dica da bandeja.
- Séries na ordem de `series-a`; mesma métrica, mesma série em todos os painéis.
- Gráficos têm `aria-label` descrevendo a janela de tempo.
- Não desenhe barra de título, botões de janela ou sombra: são do sistema.
- O corpo do painel rola com a barra de rolagem do sistema quando é mais alto que a área disponível.
- O painel de disco mostra três volumes por vez e rola os demais.
