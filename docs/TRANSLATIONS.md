# Idiomas do Br Resgate

O texto original é em inglês, no código. Cada tradução é um arquivo: `source/po/<idioma>/br-resgate.po`.

## Estado

| Idioma | Código | Estado |
|---|---|---|
| Inglês | en | original |
| Português do Brasil | pt_BR | revisado: avisos aprovados pelo responsável do projeto em 25/12/2026 |
| Espanhol | es | a revisar |
| Francês | fr | a revisar |
| Italiano | it | a revisar |
| Alemão | de | a revisar |
| Indonésio | id | a revisar |
| Russo | ru | a revisar |
| Chinês simplificado | zh_CN | a revisar |
| Japonês | ja | a revisar |
| Hindi | hi | a revisar |
| Bengali | bn | a revisar |
| Marati | mr | a revisar |

"A revisar" quer dizer que a tradução está completa, feita pelo Claude, mas nenhum falante nativo a conferiu. Enquanto isso:

- a primeira tela diz que a tradução ainda não foi conferida;
- os avisos sobre perda de dados aparecem no idioma escolhido e, na linha de baixo, em inglês.

## Revisar um idioma

1. Listar os 31 avisos sobre perda de dados, com o inglês em cima e a tradução embaixo:

   ```bash
   source/tests/check-po.py source/po --warnings ja
   ```

2. Um falante nativo confere se cada aviso diz a mesma coisa que o original, sem amenizar nem exagerar. Correções vão para o `br-resgate.po` do idioma. O resto do arquivo pode ser revisado depois.
3. No mesmo arquivo, trocar o estado de `pending` para `reviewed`, sem traduzir a palavra:

   ```
   msgctxt "state of this translation. Write “reviewed” only after a native speaker checks …"
   msgid "pending"
   msgstr "reviewed"
   ```

4. Atualizar a tabela acima, com o nome de quem revisou e a data, e rodar `packaging/build.sh`.

O aviso da primeira tela e o texto em inglês somem sozinhos.

## Mudar um texto do programa

1. Mudar o texto em inglês no código.
2. `packaging/build.sh --update-pot` leva a mudança para todos os `.po`. O texto que mudou fica sem tradução, e o build para até ele ser traduzido nos 12 arquivos.
3. Se for um aviso sobre perda de dados, o idioma volta para `pending` até alguém conferir a frase nova.

## Acrescentar um idioma

1. `msginit -i source/po/br-resgate.pot -l <idioma> -o source/po/<idioma>/br-resgate.po` e traduzir tudo.
2. Acrescentar o idioma em `source/data/`: os dois `.desktop`, a política do polkit e o `shellprocess_resgate.conf`.
3. Se a escrita não estiver na fonte do Plasma, indicar a fonte em `fontFor()`, no `source/app/preferences.cpp`, e o pacote dela no `deploy.sh`.
4. Atualizar em `source/tests/packaging.sh` o número de idiomas e rodar `packaging/build.sh`.

## O que o build confere

- `check-po.py`: textos sem tradução, `%1` que falta ou sobra, teclas de atalho repetidas na mesma tela, dois-pontos, reticências e quebras de linha.
- `tst_translations`: abre todas as telas em cada idioma, com o estilo e a fonte do Plasma, e acusa texto cortado ou janela maior que uma tela de 1024×768. Com `RESGATE_SCREENSHOTS=<pasta> build/bin/translations`, guarda uma imagem de cada tela.
- `packaging.sh`: cada idioma no menu, no pedido de senha e no Calamares.
