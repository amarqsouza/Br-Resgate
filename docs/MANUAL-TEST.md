# Roteiro de teste manual

O que as VMs não cobrem (specs.md, seções 11.2 e 11.3). Os testes automáticos ficam em `source/tests/` e estão no [README](../README.md).

Use um computador de teste ou um disco sem nada importante: os passos abaixo estragam o sistema instalado de propósito.

## 1. Na ISO

1. Gere a ISO com o Br Resgate, como em [packaging/iso/LEIAME.md](../packaging/iso/LEIAME.md). No chroot, o `deploy.sh` termina com "Calamares: o Br Resgate será removido do sistema instalado".
2. Inicie a live. O atalho "Reparar um sistema instalado" está na área de trabalho, ao lado do instalador.
3. Abra o atalho. O programa abre sem pedir confirmação nem senha.
4. Troque as cores e depois o idioma: o programa fecha e abre no idioma escolhido, com as mesmas cores. Abra também em hindi e em chinês: as letras aparecem inteiras, sem quadrados vazios.
5. Clique em "Procurar sistemas". Nenhuma senha é pedida, e o pendrive da live não aparece na lista.
6. Instale o Br OS. No sistema instalado, `ls /opt/br-resgate` diz que a pasta não existe, e o programa não está no menu.

Repita em cada ISO: Br OS 13 e Br OS 14.

## 2. Em computadores UEFI

Pelo menos dois fabricantes, porque o comportamento do firmware varia. Antes de cada caso, o Br OS instalado inicia normalmente. Depois de estragar, reinicie, confirme que ele não inicia, abra a live e repare.

| Caso | Como estragar, no Br OS instalado | Esperado |
|---|---|---|
| T1 | `sudo rm -r /boot/efi/EFI/Br_OS /boot/efi/EFI/br /boot/efi/EFI/BOOT` (alguma pode não existir) | "Reparar tudo que é recomendado"; o sistema inicia |
| T2 | `efibootmgr` mostra o número da entrada `Br_OS`; `sudo efibootmgr -B -b NÚMERO` | A entrada volta e o sistema inicia |
| T9 | O mesmo que T1, em um computador com Windows e Br OS. Não apague a pasta `Microsoft`, nem a `BOOT` | O Windows aparece no menu e inicia; o Br OS também |
| T14 | O mesmo que T1, com o Secure Boot ligado no firmware | O sistema inicia sem desligar o Secure Boot |

## 3. Em um computador com BIOS

| Caso | Como estragar | Esperado |
|---|---|---|
| T3 | `sudo dd if=/dev/zero of=/dev/sdX bs=440 count=1`, no disco do sistema. **Exatamente 440:** um número maior apaga a tabela de partições | O sistema inicia e as partições estão intactas |

## 4. Disco criptografado (versão 1.1)

Instale o Br OS pela ISO com a opção de criptografar o disco, uma vez no 13 e outra no 14. Antes de estragar, anote o que `sudo cryptsetup luksDump /dev/sdXN` mostra em "Version" e "PBKDF", e se o sistema inicia normalmente.

| Caso | Como estragar, no Br OS instalado | Esperado |
|---|---|---|
| Abertura | Nada. Na live, examine o sistema e erre a senha uma vez | A senha é pedida de novo; depois da certa, nenhum problema na criptografia |
| T15 | Troque `/crypto_keyfile.bin` por `none` na primeira linha de `/etc/crypttab`; `sudo update-initramfs -u -k all` | O R8 corrige; o sistema inicia pedindo a senha uma vez |
| T18 | `sudo mv /crypto_keyfile.bin /root/`; `sudo update-initramfs -u -k all` | O R8 pede um pendrive para a cópia, registra outra chave, e o sistema inicia |
| Teclado | Use uma senha com `ç` ou `;` | O programa abre o disco e avisa que o teclado do menu de inicialização é americano |

Guarde ou apague a cópia do cabeçalho (`br-resgate-….luks`) depois do teste.

## 5. O que só se vê em uma instalação completa

1. **Nova senha.** Redefina a senha pela live. Na tela de entrada do sistema instalado, a senha nova funciona e a antiga não. Na primeira entrada, a carteira do KDE pode pedir a senha antiga.
2. **Reiniciar.** Depois de um reparo, o botão "Reiniciar…" reinicia o computador.
3. **Desfazer.** Depois do T1, "Desfazer o último reparo…" volta ao estado anterior; repare de novo.
4. **Relatório.** "Salvar relatório…" em um pendrive. O texto não tem nenhuma senha.
5. **Atualização interrompida (T6).** Desligue o computador da tomada durante um `sudo apt full-upgrade`. A live conclui a atualização e o sistema inicia.
6. **Pessoa leiga** (critério 5): alguém que nunca usou o programa resolve T1 e o `fstab` com UUID errado (T4), sem ajuda.

## Registro

| Data | Versão | ISO | Computador | Casos | Resultado |
|---|---|---|---|---|---|
| 25/12/2026 | 1.1.0 | Br OS 13.8.1 | VirtualBox | Atalho e abertura do programa na live; instalação com o disco criptografado e com internet; remoção do programa | Certo: o sistema instalado iniciou, e o programa não ficou nele. O Calamares caiu uma vez no particionamento manual (specs.md, seção 15, item 8) |
