Janela de ajustes do Vitalis no macOS 27, no estilo dos Ajustes do Sistema: barra lateral de borda a borda com ícones coloridos, campo de busca em vidro, barra de ferramentas uniforme com voltar e avançar, e grupos de formulário arredondados.

O consumidor fornece a janela nativa (SwiftUI `NavigationSplitView` com `Form` em estilo `.grouped`), os controles do sistema e o estado salvo. O Vitalis desenha só os glifos dos ícones da barra lateral e os itens da barra de menus dentro das linhas.

**Estrutura**

- Barra lateral: `List` com `Label`, cada ícone num quadrado arredondado colorido (Geral cinza, Barra de menus verde-água do Vitalis, Discos azul, Opcionais laranja, Sobre o Vitalis cinza), glifo branco do Vitalis por cima. Campo `.searchable` no topo da barra lateral.
- Conteúdo: título da seção na barra de ferramentas, ao lado dos botões voltar e avançar. Formulário centralizado, com no máximo 560 px de largura (640 px em Barra de menus).
- Cada grupo tem cabeçalho em negrito, linhas de no mínimo 40 px, separadores recuados e nota de rodapé em texto secundário quando precisa.
- Controles nativos, sempre à direita: `Toggle` em estilo interruptor pequeno, `Picker` em menu, `Stepper` com campo, `Button`.

**Seções**

- **Geral:** Abrir ao iniciar sessão (`SMAppService`), Mostrar no Dock (desligado por padrão: o app vive na barra de menus), Intervalo de atualização, Várias placas gráficas, Espaço entre itens.
- **Barra de menus:** cabeçalho com ícone grande e uma frase; pré-visualização da barra de menus clara e escura com o relógio; lista de itens. Cada linha tem alça de arrastar, o item real da barra de menus, nome e formato, o menu de formato, o interruptor e o botão ⓘ. O ⓘ abre uma folha (`.sheet`) com limiares, Colorir valor em alerta e Manter histórico (ou Unidade, na rede), e os botões Restaurar padrão e OK.
- **Discos:** lista com o item de cada disco, nome do volume, tamanho, uso em barra fina e campo de rótulo, que atualiza o item enquanto você digita. Os botões + e − ficam no pé da lista, como no macOS. O − fica desativado para o disco de inicialização.
- **Opcionais:** Taxa de quadros; Medir latência, com Destino e Endereço (desativado enquanto o destino for o roteador).
- **Sobre o Vitalis:** ícone do app a 96 px, nome, versão e licença; Atualizar automaticamente; Licenças… e Abrir site.

**Janela estreita**

- Nada é cortado: o controle desce para a linha de baixo, alinhado à direita.
- A barra lateral nunca vira só ícones: como nos Ajustes do Sistema, ela mantém ícone e nome e a janela tem largura mínima.
- A pré-visualização da barra de menus rola na horizontal, como a barra real esconde itens que não cabem.

**Não faça**

- Não pinte a janela com as cores do Vitalis: o destaque, o vidro e os controles seguem o macOS.
- Não reproduza ícones de apps da Apple: os glifos da barra lateral são os do Vitalis.
- Não use tabelas para os ajustes: use grupos de formulário.
