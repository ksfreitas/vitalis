Painel de detalhe que abre ao passar o mouse (ou ao focar com o teclado) sobre um indicador da bandeja do Windows ou da barra de menus do Mac.

O consumidor fornece a posição do indicador e o painel do módulo; o sistema decide o limite da tela.

- Abra ao entrar com o mouse ou ao receber foco; feche 200 ms depois de sair do indicador e do painel, para dar tempo de alcançá-lo.
- No Mac o painel desce da barra de menus; no Windows sobe da barra de tarefas. Centralize no indicador e mantenha 8 px de margem da tela.
- O painel tem 340 px de largura e mostra o mesmo conteúdo de `ModuleDetails`.
- Todo indicador tem `aria-label` com o nome do módulo e o valor.
- Não abra o painel por temporizador sem interação.
