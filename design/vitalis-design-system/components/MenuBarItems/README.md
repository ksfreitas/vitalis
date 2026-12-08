Itens da barra de menus do Mac, sem limite de largura: glifo e valor, rótulo empilhado com gráfico, anel, texto e subida e descida de rede.

O consumidor fornece os módulos ativos, o formato escolhido para cada um, os valores e as últimas amostras. A arte é desenhada pelo app na cor `tray-ink` da aparência da barra de menus (ADR 0014); o macOS não a tinge.

- Formatos por módulo: glifo + valor, rótulo + gráfico, anel + valor, só texto; o disco desenha o gráfico espelhado de gravação (acima) e leitura (abaixo); a rede, quando subida e descida estão visíveis, é um só item de duas linhas com um gráfico espelhado. Todo gráfico tem a mesma largura (32 pt) e a mesma resolução (30 pontos); no estilo texto não há gráfico nem espaço reservado para ele.
- O rótulo empilhado usa 8 px em caixa alta e o valor 11 px; nunca coloque mais de duas linhas.
- Cor de estado (`status-warn`, `status-crit`) só no preenchimento; o valor continua em texto.
- Espaço de 14 px entre itens; a altura útil é `icon-menubar` (18 px).
- Não imite a aparência dos itens do próprio macOS nem de outros monitores.
