Glifos de módulo para a bandeja do Windows e a barra de menus do Mac, em grade de 16 px, tinta única.

O consumidor fornece o tema da barra (claro ou escuro) e escolhe o glifo; a tinta vem de `tray-ink`.

- Use um glifo por módulo: processador, placa gráfica, memória, disco, rede, sensores, bateria, ventoinhas, energia, relógio, clima.
- Desenhe novos glifos em coordenadas de meio pixel para traços de 1 px e inteiras para preenchimentos.
- Valide cada glifo a 16 px sobre `taskbar` claro e escuro, e ampliado com grade.
- Não estique bitmaps para 125% ou 150%: rasterize do SVG e retoque os pixels.
- Não adicione cor, gradiente ou sombra ao glifo.
