# Br Resgate

Conserta, pela sessão live do **Br OS**, um sistema instalado que não inicia, sem formatar e sem usar o terminal.

O programa fica na área de trabalho da live, com o nome "Reparar um sistema instalado". Ele procura os sistemas nos discos, explica em linguagem simples por que não iniciam e mostra o que vai fazer. Nada é alterado antes da confirmação.

## O que ele faz

- **Inicialização:** reinstala o GRUB em UEFI ou BIOS, inclusive com Secure Boot, e recoloca o Windows no menu.
- **Discos criptografados (LUKS):** abre com a senha e corrige a abertura do disco ao iniciar.
- **Atualização interrompida:** conclui a instalação dos pacotes e recria os arquivos de inicialização.
- **Lista de discos (`fstab`):** corrige discos trocados ou que não existem mais.
- **Erros no disco:** verifica e corrige a organização dos arquivos.
- **Falta de espaço:** remove pacotes baixados, registros e kernels antigos.
- **Senha esquecida:** define uma nova senha para um usuário.
- **Arquivos pessoais:** copia para um disco externo, sem gravar nada no sistema com defeito.

As mudanças no `fstab`, na inicialização e na configuração da criptografia podem ser desfeitas. Há um relatório para salvar e um modo avançado, que mostra os comandos. A interface tem 13 idiomas.

**Suporta:** Br OS 13 e 14, em amd64, com ext4. **Ainda não suporta:** LVM, RAID, Btrfs, XFS e outras distribuições. Nesses casos, ele avisa e não altera nada.

## Estado

Versão 1.1.1, em testes.

- Testado em máquinas virtuais, com pacotes do Br OS 13.
- Na ISO 13.8.1, em máquina virtual, abriu e diagnosticou uma instalação criptografada feita pelo Calamares.
- Falta testar os reparos pela ISO, o Br OS 14 e computadores de verdade. O roteiro está em [docs/MANUAL-TEST.md](docs/MANUAL-TEST.md).
- O português foi revisado. Os outros idiomas precisam da revisão de falantes nativos: [docs/TRANSLATIONS.md](docs/TRANSLATIONS.md).

Antes de reparar um sistema importante, copie os arquivos pessoais para outro disco. O próprio programa faz isso.

## Compilar

Compile no Br OS 13 ou no Debian 13, para o mesmo binário servir também no Br OS 14.

```bash
sudo apt install cmake ninja-build g++ extra-cmake-modules qt6-base-dev libkf6colorscheme-dev libkf6config-dev libkf6coreaddons-dev libkf6i18n-dev gettext python3
```

```bash
packaging/build.sh
```

O script compila, confere as traduções, roda os testes e monta a pasta `dist/`, com o programa pronto. Com `--release`, gera também o `.tar.gz`.

## Instalar na ISO

No chroot do live-build, como root e sem modo gráfico:

1. Copie a pasta `dist/` para o chroot, por exemplo em `/tmp/br-resgate`.
2. Rode `/tmp/br-resgate/deploy.sh`. Ele instala as dependências e o programa em `/opt/br-resgate`. Se encontrar o Calamares, acrescenta o passo que remove o programa do sistema recém-instalado, porque ele só serve na live.
3. Apague a pasta copiada.

Os detalhes estão em [packaging/iso/LEIAME.md](packaging/iso/LEIAME.md).

Em um sistema já em execução, `sudo dist/deploy.sh` instala e `sudo dist/deploy.sh --uninstall` remove tudo. Fora da live, o programa apenas explica isso e fecha.

## Organização

| Pasta | Conteúdo |
|---|---|
| `source/app` | interface, em Qt 6 e KDE Frameworks 6 |
| `source/helper` | executor com privilégio de administrador, chamado pelo polkit |
| `source/core` | leitura de arquivos e lógica comum aos dois |
| `source/po` | traduções |
| `source/data` | atalhos, ícones, política do polkit e módulo do Calamares |
| `source/tests` | testes automáticos; os de máquina virtual ficam em `vm/` |
| `packaging` | scripts de compilação e instalação |
| `docs` | roteiro de testes manuais e guia de tradução |

Os comentários do código citam seções de `specs.md`, a especificação interna do projeto, que não é publicada.

## Testes

O `packaging/build.sh` já roda estes:

- **Unidade e interface:** com o `ctest`.
- **`build/bin/translations`:** abre as telas em cada idioma e acusa texto cortado. Com `RESGATE_SCREENSHOTS=<pasta>`, guarda as imagens.
- **`source/tests/packaging.sh`:** instala, atualiza e remove o `dist/` em uma pasta temporária e confere o passo do Calamares.

Os de máquina virtual são rodados à parte, depois do build. Usam QEMU e KVM, com discos virtuais, e nunca tocam nos discos do computador. Todos ficam em `source/tests/vm/`:

| Script | O que testa | Precisa também de |
|---|---|---|
| `scan.sh bios\|uefi` | busca dos sistemas instalados | |
| `diagnose.sh bios\|uefi` | um defeito de cada vez, e que nada é gravado | |
| `copy.sh` | cópia de arquivos para FAT32, exFAT, NTFS e ext4 | `exfatprogs`, `ntfs-3g`, `btrfs-progs` |
| `repair.sh` | reparo da inicialização em UEFI, BIOS e Secure Boot, e o desfazer | `grub-pc-bin` |
| `sequence.sh` | atualização interrompida, disco cheio, `fstab` e troca de senha | três kernels instalados |
| `crypt.sh` | sistema em disco criptografado, em UEFI, BIOS e Secure Boot | `calamares`, `grub-pc-bin` e os pacotes de criptografia |
| `live.sh [pasta]` | sessão live com Plasma, do atalho à remoção pelo Calamares | `calamares`, `socat` |

- O `grub-pc-bin` pode estar instalado ou só extraído em uma pasta indicada em `GRUB_PC`.
- O `crypt.sh` usa os arquivos `.deb` de `cryptsetup`, `cryptsetup-initramfs` e `systemd-cryptsetup`, baixados com `apt-get download` para uma pasta indicada em `CRYPT_DEBS`.
- `ONLY="caso caso"` limita o `sequence.sh` e o `crypt.sh` a alguns casos.

## Traduções

Cada idioma é um arquivo em `source/po/`. O guia para revisar, corrigir ou acrescentar um idioma está em [docs/TRANSLATIONS.md](docs/TRANSLATIONS.md).

## Licença

Br Resgate é software livre, sob a [GNU GPL, versão 3](LICENSE) ou, se você preferir, qualquer versão posterior (`GPL-3.0-or-later`).

Você pode usar, estudar, modificar e distribuir o programa. Quem distribuir uma versão modificada deve oferecer o código-fonte dela sob a mesma licença. O programa é oferecido sem nenhuma garantia.
