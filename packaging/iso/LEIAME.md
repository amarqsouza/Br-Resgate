# Br Resgate na ISO do Br OS

Instala-se como em qualquer sistema: um `deploy.sh`, sem modo gráfico.

1. No chroot interativo do live-build, copiar o `dist/` (ou o conteúdo do `.tar.gz`) para uma pasta qualquer, por exemplo `/tmp/br-resgate`.
2. Rodar, como root:

   ```bash
   /tmp/br-resgate/deploy.sh
   ```

3. Apagar a pasta copiada e sair do chroot.

O `deploy.sh` instala as dependências e o programa em `/opt/br-resgate`. Na live, o atalho "Reparar um sistema instalado" aparece na área de trabalho, ao lado do instalador, e abre sem pedir senha.

## Remoção do sistema instalado

O programa só serve na live. Ao encontrar o `/etc/calamares/settings.conf`, o `deploy.sh` acrescenta à instalação um passo que o remove do disco. Por isso ele deve rodar depois que a configuração do Calamares já está no chroot, como acontece no chroot interativo.

A mensagem "Calamares: o Br Resgate será removido do sistema instalado" confirma. Se aparecer um aviso no lugar dela, acrescentar à mão:

```yaml
instances:
  - id: resgate
    module: shellprocess
    config: shellprocess_resgate.conf
```

Em `sequence`, na fase `exec`, logo antes de `umount`:

```yaml
  - shellprocess@resgate
```

E copiar `share/calamares/modules/shellprocess_resgate.conf` para `/etc/calamares/modules/`.

## Opcional: sem abrir o chroot

Copiar o `dist/` para `includes.chroot/opt/br-resgate-dist/` e o `9500-br-resgate.hook.chroot` para `hooks/`, na pasta do BrOS Builder. O hook roda o mesmo `deploy.sh` e apaga a cópia.

## Conferir na ISO pronta

1. Na live, o atalho está na área de trabalho e abre sem pedir senha.
2. Depois de instalar o Br OS, `/opt/br-resgate` não existe no sistema instalado.
