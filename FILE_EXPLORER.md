# File Explorer (promptOS 2000)

O File Explorer usa uma identidade visual clássica do Windows 2000, com Tahoma, barra de menus, toolbar, campo de endereço, modo Detalhes, ícones próprios de pastas/arquivos e barra de estado. O atalho, a janela e o menu Start usam o ícone exclusivo `assets/explorer.ico`.

## Armazenamento e FAT32

- Procura e monta até oito volumes FAT32 válidos nos discos ATA/IDE detectados.
- Permite alternar entre volumes pelo seletor à direita do campo Address ou com F6.
- Lê diretórios encadeados e arquivos que ocupam vários clusters.
- Exibe nomes VFAT longos de até 255 caracteres (caracteres Unicode fora do ASCII são apresentados como `?` nesta versão).
- Ordena pastas antes dos arquivos e, dentro de cada grupo, por nome sem diferenciar maiúsculas/minúsculas.
- Limita a listagem visível a 128 itens por diretório e informa quando há mais entradas.
- Mantém navegação por pilha até 16 níveis, evitando reconstruir o diretório pai por busca de texto.
- A pré-visualização é somente leitura e aceita arquivos de até 2 KiB.

## Controles

- Abrir: ícone File Explorer na área de trabalho ou Start > File Explorer.
- Selecionar: clique uma vez.
- Abrir pasta/arquivo: clique novamente no item selecionado ou pressione Enter.
- Subir um nível: botão Up, Backspace ou seta esquerda.
- Atualizar: F5.
- Alternar volume: F6 ou clique no seletor de unidade.
- Navegar na lista: setas para cima/baixo, Home e End.
- Fechar a pré-visualização: Esc, Backspace ou seta esquerda.

## Preparar o disco de teste

Depois de `make disk`, formate e preencha as duas partições de teste:

```sh
make format-disk
```

O alvo usa `dosfstools` (`mkfs.fat`) e privilégios de root para criar os volumes SYSTEM e DATA e alguns arquivos de demonstração. **Não execute `make disk` novamente depois de formatar**, pois esse alvo recria a imagem e apaga os dados.

## Executar

```sh
make run
```

O `run` não recria o disco e inicia o QEMU com a ISO e a imagem FAT32.

## Limitações atuais

A interface ainda é somente leitura: criar, copiar, mover, renomear e excluir arquivos ainda não está implementado. O suporte a nomes longos converte caracteres não ASCII em `?`; a próxima etapa para fidelidade completa é implementar Unicode/UTF-8 e os comandos de manipulação de arquivos com atualização segura da FAT.
