Popup único da placa gráfica que reúne todas as GPUs do sistema (integrada, dedicada, externa): histórico comum, comparação lado a lado e processos com a GPU de cada um.

O consumidor fornece a lista de GPUs (nome curto, tipo, uso, memória de vídeo, temperatura, frequência, consumo, ventoinha), as séries por intervalo e os processos com o índice da GPU. A janela é nativa.

- Sempre um só popup, com 1 a 4 GPUs. Nunca um popup por GPU.
- Cada GPU tem uma cor de série fixa (`series-d`, `series-a`, `series-c`, `series-f`) e o nome `GPU 0`, `GPU 1`… com o tipo embaixo; a cor nunca é a única pista.
- O cabeçalho mostra o maior uso entre as GPUs e qual é.
- Na bandeja do Windows, o padrão é um ícone `GPU` com o maior uso; a opção "um ícone por GPU" mostra `GPU0`, `GPU1`… E qualquer um deles abre o mesmo popup.
- Histórico em linhas sobrepostas com preenchimento leve, eixo de 0 a 100% e linha guia em 50%; o valor de cada GPU no instante aparece em texto ao passar o mouse.
- Valor ausente (GPU integrada sem ventoinha) aparece como `—`.
