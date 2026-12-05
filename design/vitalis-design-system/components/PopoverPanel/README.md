Conteúdo gráfico de um painel de módulo: cabeçalho, anéis, gráfico de histórico e lista de processos, sobre `surface`.

O consumidor fornece a moldura (flyout no Windows, popover no Mac), os dados e o tema. O painel desenha apenas o conteúdo.

- Cartões em `surface-raised` com `radius-md` e `space-3` de padding; `space-2` entre cartões.
- Valores em `metric-hero` ou `metric-value`; rótulos em `caption`; números tabulares.
- Séries na ordem de `series-a`; mesma métrica, mesma série em todos os painéis.
- Gráficos têm `aria-label` descrevendo a janela de tempo.
- Não desenhe barra de título, botões de janela ou sombra: são do sistema.
