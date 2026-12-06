Os ícones dinâmicos da bandeja do Windows: rótulo do componente em cima e valor embaixo, nos estilos número, barra e colunas.

O consumidor fornece o componente, o valor (porcentagem, ou taxa com a letra da unidade para rede), o tema da barra, o tamanho real em pixels e, para `colunas`, as últimas cinco amostras. Cada atualização gera um novo bitmap; não anime.

- Rótulos: `CPU`, `GPU`, `MEM`, `SSD`, `TMP`, `BAT`; rede `↓DN`/`↑UP` com o valor e a unidade juntos (`25K`).
- A 16 px reais use o mestre de pixels; acima disso, o vetor com suavização (ver `WindowsRendering`).
- Cor de estado só no número ou no preenchimento: `status-warn` a partir de 70, `status-crit` a partir de 90; o ajuste pode ser desligado.
- Não coloque dois valores num ícone.
