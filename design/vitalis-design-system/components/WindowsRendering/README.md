Como o ícone de bandeja é desenhado em cada escala do Windows: mestre de pixels a 16 px e vetor com suavização de 20 px para cima, cada um no tamanho exato de pixels; e o erro a evitar (bitmap esticado).

O consumidor fornece o DPI do monitor da barra de tarefas e redesenha quando ele ou o tema mudam.

- Peça ao sistema o tamanho real do ícone pequeno para o DPI e desenhe exatamente nele.
- Texto em tons de cinza, tamanhos e linhas de base inteiros, números tabulares.
- Nunca reaproveite o bitmap de uma escala em outra.
