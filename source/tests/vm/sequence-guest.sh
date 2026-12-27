#!/bin/busybox sh
# Roda dentro da VM, como /init: instala um Br OS mínimo de verdade (system.py),
# provoca um defeito e pede ao helper os reparos R1 a R5, um ou vários em
# sequência. As linhas com "@@" são lidas pelo sequence.sh.
. /guest-lib.sh
ifconfig lo 127.0.0.1 up
HOMEID=22222222-2222-4222-8222-222222222222; SWAPID=33333333-3333-4333-8333-333333333333; GONE=99999999-9999-4999-8999-999999999999
DISK=/dev/vda; ESP=/dev/vda1; ROOT=/dev/vda2; HOMEDISK=/dev/vda4; SWAP=/dev/vda5; BOOT= VAR= BIOSBOOT=
ALL='"R1","R2","R3","R4","R5"'

# install: como o Calamares do Br OS: ESP, raiz, /home e swap; e /boot, se BOOT for definido.
install() {
    mkfs.ext4 -q -F -b 4096 -U $ROOTID $ROOT; mount -t ext4 $ROOT /t; mkdir -p /t/boot
    printf '# discos do sistema\nUUID=%s\t/\text4  defaults 0 1\n' $ROOTID >/tmp/fstab
    [ -z "$BOOT" ] || { mkfs.ext4 -q -F -b 4096 -L inicio $BOOT; mount -t ext4 $BOOT /t/boot; echo 'LABEL=inicio /boot ext4 defaults 0 2' >>/tmp/fstab; }
    mkfs.vfat -F 32 -i ABCD1234 $ESP >/dev/null; mkdir -p /t/boot/efi; mount -t vfat $ESP /t/boot/efi
    mkfs.ext4 -q -F -b 4096 -U $HOMEID $HOMEDISK; mkswap -U $SWAPID $SWAP >/dev/null
    printf 'UUID=ABCD-1234 /boot/efi vfat defaults 0 2\nUUID=%s /home ext4 defaults 0 2 # pessoal\nUUID=%s none swap sw 0 0\n' $HOMEID $SWAPID >>/tmp/fstab
    tar -x -f /dev/vdd -C /t 2>/tmp/tar || say "vm|setup|tar $(tail -c 300 /tmp/tar | tr '\n' ' ')"
    cp /tmp/fstab /t/etc/fstab
    mkdir -p /h; mount -t ext4 $HOMEDISK /h; cp -r /t/home/ana /h/; chown -R 1000:1000 /h/ana; umount /h; rm -r /t/home/ana
    refresh
    printf '#!/bin/sh\nset -e\nfor k in /boot/vmlinuz-*; do update-initramfs -c -k "${k#/boot/vmlinuz-}"; done\nupdate-grub\n' >/t/root/inicio
    [ $UEFI = 1 ] && no= || no=--no-nvram
    inside grub-install --target=x86_64-efi --efi-directory=/boot/efi --bootloader-id=Br_OS $no
    inside sh /root/inicio
}
broken() { dd if=/dev/vda of=/dev/vde bs=4M 2>/dev/null; sync; } # para iniciar também antes do reparo
# facts <nome>: como o sistema ficou depois do reparo.
facts() {
    mount_all
    say "$1|audit|$(chroot /t dpkg --audit 2>&1 | tr '\n' ' ')$(ls /t/var/lib/dpkg/updates | tr '\n' ' ')"
    say "$1|versions|$(chroot /t dpkg-query -W -f '${Package}=${Version} ' 'teste-*' linux-image-amd64 'linux-image-6*' 2>/dev/null)"
    say "$1|initramfs|$(for k in /t/boot/vmlinuz-*; do [ -s "/t/boot/initrd.img-${k##*vmlinuz-}" ] && echo -n "${k##*vmlinuz-} "; done)"
    say "$1|boot|$(ls /t/boot | tr '\n' ' ')"
    say "$1|config|$(cat /t/etc/teste.conf) $(cat /t/var/lib/teste-frontend 2>/dev/null) dns=$(cat /t/var/lib/teste-dns 2>/dev/null) servico=$(ls /t/var/lib/teste-servico-iniciou 2>/dev/null)"
    say "$1|traces|$(ls /t/usr/sbin/policy-rc.d /t/run /t/tmp /t/sys /t/proc 2>/dev/null | grep -v ':$' | tr '\n' ' ')$(readlink /t/etc/resolv.conf)"
    say "$1|menu|$(grep -o "menuentry '[^']*'" /t/boot/grub/grub.cfg | head -1) $(grep -o 'submenu .[^$]*' /t/boot/grub/grub.cfg | cut -c1-40 | head -1) $(grep -c bootmgfw.efi /t/boot/grub/grub.cfg)"
    say "$1|esp|$(ls /t/boot/efi/EFI | tr '\n' ' ')"
    say "$1|fstab|$(tr '\n\t' '~>' </t/etc/fstab)"
    say "$1|resume|$(cat /t/etc/initramfs-tools/conf.d/resume 2>/dev/null)"
    umount_all
}
# all <nome> [reparos] [opções]: examina, planeja tudo o que é recomendado, executa e examina de novo.
all() { start $1; ask diagnose; plan "${2:-$ALL}" "$3"; execute; await; ask diagnose; finish; }
damage() { debugfs -w -R "set_inode_field $2 links_count 7" $1 >/dev/null 2>&1; } # contagem errada: o início normal não vê, e o modo seguro corrige
ruin() { debugfs -w -R "clri $2" $1 2>/dev/null; } # um inode apagado: o modo seguro não basta
number() { efibootmgr | sed -n 's/^Boot\(....\)\* Br_OS.*/\1/p' | head -1; }

echo 'nameserver 127.0.0.1' >/etc/resolv.conf
case " $(cat /proc/cmdline) " in
*" case=interrupted "*) # T6: morto ao configurar, com um kernel e o GRUB novos já desempacotados
    install; upgrade configurar; umount_all; broken
    all interrupted '"R4"'; facts interrupted ;; # o R5 vem junto, por causa do GRUB
*" case=unpack "*) # T6: morto ao desempacotar; os pacotes já baixados não podem ser apagados por R2
    install; upgrade desempacotar; fallocate -l 160M /t/var/cache/apt/archives/busybox_$(chroot /t dpkg-query -W -f '${Version}' busybox | sed 's/:/%3a/')_amd64.deb
    dd if=/dev/zero of=/t/cheio bs=1M 2>/dev/null; umount_all
    mount_all; say "unpack|cache|$(ls /t/var/cache/apt/archives | grep -c deb)"; umount_all; all unpack; facts unpack ;;
*" case=bootfull "*) # T7: /boot separado, sem espaço para o initramfs do kernel novo
    BOOT=/dev/vda3; install; tune2fs -m 0 $BOOT >/dev/null 2>&1; fallocate -l $(($(df -m /t/boot | awk 'NR==2 {print $4}') - 18))M /t/boot/outros; echo x >/t/boot/initrd.img-9.new
    upgrade completo; say "bootfull|upgrade|$(grep -c 'No space left' /tmp/upgrade)"; umount_all; broken
    all bootfull; facts bootfull ;;
*" case=fstab "* | *" case=fstabpair "*) # T4 e T5: /home, ESP e swap com UUID antigo, hibernação e disco de dados ausentes
    install; umount_all; mkswap -U 44444444-4444-4444-8444-444444444444 $SWAP >/dev/null
    mount_all; sed -i "s/$HOMEID/$GONE/; s/ABCD-1234/DEAD-BEEF/" /t/etc/fstab; printf 'UUID=%s /dados ext4 defaults 0 2\n' dead-beef >>/t/etc/fstab; mkdir /t/dados
    echo "RESUME=UUID=$SWAPID" >/t/etc/initramfs-tools/conf.d/resume; umount_all; broken; state /tmp/before
    case " $(cat /proc/cmdline) " in *" case=fstab "*)
    all fstab '"R3"'; facts fstab; undone fstabundone
    # O initramfs é refeito ao desfazer, e o dpkg e o APT deixam os próprios registros.
    state /tmp/after; for f in before after; do grep -vE 'initrd.img|/var/(lib/dpkg|cache/apt|log|cache/debconf)/' /tmp/$f >/tmp/$f.s; done; same fstabundone /tmp/before.s /tmp/after.s
    all fstabagain '"R3"'; facts fstabagain ;;
    *)
    # Dois reparos na mesma sequência: cada um é desfeito por vez, do último para o primeiro.
    all fstabpair '"R3","R5"'; undone undofirst; undone undosecond; facts undosecond ;;
    esac ;;
*" case=choose "*) # duas pastas pessoais possíveis: perguntar; e o arquivo ausente
    install; umount_all; mkfs.ext4 -q -F -b 4096 -L antiga /dev/vda6; mount -t ext4 /dev/vda6 /h; mkdir -p /h/ana/Fotos; chown -R 1000:1000 /h/ana; umount /h
    mount_all; sed -i "s/$HOMEID/$GONE/" /t/etc/fstab; umount_all
    start choose; ask diagnose; plan '"R3"'; plan '"R3"' ',"choices":{"4":"/dev/vda1"}'; plan '"R3"' ',"choices":{"4":"/dev/vda4"}'; execute; await; ask diagnose; finish; facts choose
    mkfs.ext4 -q -F -b 4096 /dev/vda6; mount_all; rm /t/etc/fstab; umount_all; all nofile '"R3"'; facts nofile
    mount_all; printf 'proc /proc proc defaults 0 0' >/t/etc/fstab; umount_all; all noroot '"R3"'; facts noroot
    mount_all; echo 'linha errada' >>/t/etc/fstab; umount_all; all invalid '"R3"'; facts invalid ;;
*" case=disk "*) # R1 com R5; depois, erros que o modo seguro não corrige
    install; rm -r /t/boot/efi/EFI/Br_OS; umount_all; damage $ROOT /mnt; damage $HOMEDISK /ana; refresh
    # Cancelado durante o R4: ele termina, e o R5 não começa.
    start cancelled; ask diagnose; plan "$ALL"; execute; until_ '"step":"packagesConfigure"'; id=$((id+1)); echo "{\"version\":1,\"id\":$id,\"type\":\"cancel\"}" >&7; await; finish
    all disk; facts disk
    ruin $HOMEDISK /ana; refresh; start homeruined; ask diagnose; plan '"R1"'; plan '"R5"'; execute; await; finish
    ruin $ROOT /usr/share/grub; refresh; start ruined; ask diagnose; plan "$ALL"; execute; await; finish ;;
*" case=everything "*) # tudo de uma vez: disco, espaço, fstab, atualização e inicialização
    install; upgrade configurar; umount_all; efibootmgr -q -B -b "$(number)"
    mount_all; rm -r /t/boot/efi/EFI/Br_OS; sed -i "s/$HOMEID/$GONE/" /t/etc/fstab
    mkdir -p /t/var/log/journal/0123456789abcdef0123456789abcdef; for i in 1 2 3 4; do fallocate -l 60M /t/var/log/journal/0123456789abcdef0123456789abcdef/system@0123456789abcdef0123456789abcdef-000000000000000$i-000600000000000$i.journal; done
    fallocate -l 60M /t/var/cache/apt/archives/busybox_0_amd64.deb; fallocate -l $(($(df -m /t | awk 'NR==2 {print $4}') - 320))M /t/cheio; umount_all; damage $ROOT /mnt; refresh; broken
    all everything; facts everything ;;
*" case=questions "*)
    install; upgrade configurar; server on
    for p in teste-quebrado; do cp /repo/${p}_1.0_amd64.deb /t/root/; inside dpkg -i --force-depends /root/${p}_1.0_amd64.deb; done
    server off; umount_all
    # Sem o servidor, APT propõe remover; a internet é pedida antes. Resposta inválida é recusada.
    start questions; ask diagnose; plan '"R4"'; execute; question network; answer talvez; answer retry 99; server on; answer retry; question removePackages; answer stop; await; finish
    server off; start closed; ask diagnose; plan '"R4"'; execute; question network; finish; facts closed
    server on; start removed; ask diagnose; plan '"R4"'; execute; question removePackages; answer remove; await; ask diagnose; finish; facts removed ;;
*" case=packages "*) # pacotes que falham, protegidos, ou que precisam ser baixados
    install; cp /repo/teste-*_1.0_amd64.deb /repo/plasma-desktop_1.0_amd64.deb /t/root/; rm -r /t/boot/efi/EFI/Br_OS
    printf '#!/bin/sh\ndpkg -i /root/teste-falha_1.0_amd64.deb\nexit 0\n' >/t/root/falha; inside sh /root/falha; umount_all
    all failing; facts failing
    mount_all; printf '#!/bin/sh\ndpkg --purge --force-all teste-falha\ndpkg -i /root/teste-dependente_1.0_amd64.deb\napt-get update\nexit 0\n' >/t/root/baixar; server on; inside sh /root/baixar; server off; umount_all
    start download; ask diagnose; plan '"R4"'; execute; question network; server on; answer retry; await; ask diagnose; finish; facts download
    mount_all; printf '#!/bin/sh\ndpkg -i --force-depends /root/plasma-desktop_1.0_amd64.deb\ndpkg -i /root/teste-falha_1.0_amd64.deb\nexit 0\n' >/t/root/protegido; inside sh /root/protegido; umount_all
    all protected '"R4"'; facts protected
    # No modo avançado, a remoção é possível, com a lista do que o sistema precisa.
    mount_all; inside dpkg --purge --force-all teste-falha; umount_all
    start advanced; ask diagnose; plan '"R4"' ',"advanced":true'; execute; question removePackages; answer remove; await; finish; facts advanced ;;
*" case=password "*) # T8: senha esquecida, sem que ela apareça em lugar nenhum
    install; printf 'beto:x:1001:1001::/home/beto:/bin/bash\n' >>/t/etc/passwd; printf 'beto:!:20000:0:99999:7::19000:\n' >>/t/etc/shadow; chown 0:42 /t/etc/shadow; chmod 640 /t/etc/shadow
    echo 'ana:senha antiga' >/tmp/antiga; mkdir -p /t/tmp; cp /tmp/antiga /t/root/antiga; inside sh -c 'chpasswd </root/antiga'; rm /t/root/antiga; cp -p /t/etc/shadow /tmp/shadow; umount_all
    # ZEBRA7 é igual em texto, JSON e argumentos: é por ele que se procura a senha.
    S='Nova: ção "1" \ $x ZEBRA7'; printf '%s' "$S" >/tmp/secret; J=$(printf '%s' "$S" | sed 's/[\\"]/\\&/g')
    # chk <pessoa> <arquivo com a senha>: como o login confere. 0: certa; 7: errada.
    chk() { { cat $2; printf '\0'; } | chroot /t /usr/sbin/unix_chkpwd $1 nullok; echo -n "$? "; }
    # watch <arquivo>: guarda os argumentos e o ambiente de todos os processos, até /tmp/fim existir.
    watch_() { rm -f /tmp/fim; ( while [ ! -e /tmp/fim ]; do cat /proc/[0-9]*/cmdline /proc/[0-9]*/environ 2>/dev/null | tr '\0' '\n' | grep '[Z]EBRA7' >>$1; done ) & watcher=$!; }
    watch_ /tmp/vazou
    start password; ask diagnose; plan '"R6"'; plan '"R6"' ',"user":"root"'; plan '"R6"' ',"user":"ana"'; execute; question newPassword; answer ''; answer "$J"; await; ask report; ask diagnose; cp /tmp/out /tmp/tudo; finish; cat /tmp/err >>/tmp/tudo; touch /tmp/fim /tmp/vazou; wait $watcher
    # O vigia enxerga mesmo? Uma senha posta de propósito em um argumento tem de ser vista.
    watch_ /tmp/controle; busybox sh -c 'usleep 700000; :' "$S"; touch /tmp/fim; wait $watcher
    mount_all; printf 'senha antiga' >/tmp/velha
    say "password|login|nova=$(chk ana /tmp/secret)antiga=$(chk ana /tmp/velha)"
    say "password|shadow|$(stat -c '%a %u %g' /t/etc/shadow) $(diff /tmp/shadow /t/etc/shadow | grep -c '^+[^+]') $(diff /tmp/shadow /t/etc/shadow | grep '^+[^+]' | cut -c1-8)"
    say "password|leaks|processos=$(wc -l </tmp/vazou) vigia=$([ -s /tmp/controle ] && echo ok) helper=$(grep -c ZEBRA /tmp/tudo) disco=$(grep -rl ZEBRA /t/etc /t/var /t/root /t/home /t/usr/local 2>/dev/null | wc -l) live=$(grep -rl ZEBRA /run /etc 2>/dev/null | wc -l)"
    say "password|kept|$(for f in /t/var/log/br-resgate/*; do stat -c '%a %u %g' $f; done) $(grep -cE '\bana\b' /t/var/log/br-resgate/*.txt) $(grep -c 'chpasswd' /t/var/log/br-resgate/*.txt)"
    cp /t/etc/shadow /tmp/shadow; umount_all
    start expired; ask diagnose; plan '"R6"' ',"user":"beto"'; execute; question newPassword; answer 'x'; await; finish
    start closedpassword; ask diagnose; plan '"R6"' ',"user":"ana"'; execute; question newPassword; finish
    mount_all; sed -i 's/^password.*unix.*/password requisite pam_deny.so/' /t/etc/pam.d/common-password; umount_all
    start denied; ask diagnose; plan '"R6"' ',"user":"ana"'; execute; question newPassword; answer 'outra'; await; finish
    mount_all; say "denied|login|nova=$(chk ana /tmp/secret)"; umount_all ;;
*" case=hibernated "*) # sessão hibernada na partição e no arquivo: só o modo avançado a descarta
    install; dd if=/dev/zero of=/t/swapfile bs=1M count=8 2>/dev/null; chmod 600 /t/swapfile; mkswap -U 55555555-5555-4555-8555-555555555555 -L arquivo /t/swapfile >/dev/null; echo '/swapfile none swap sw 0 0' >>/t/etc/fstab
    mark() { printf 'S1SUSPEND\0' | dd of=$1 bs=1 seek=4086 conv=notrunc 2>/dev/null; }
    mark /t/swapfile; umount_all; mark $SWAP; refresh
    start hibernated; ask diagnose; plan '"R5"'; plan '"R6"' ',"user":"ana"'; plan '"R0","R5"'; plan '"R0"'; execute; await; ask diagnose; finish
    mount_all; say "hibernated|swaps|$(blkid -p -s TYPE -s UUID -s LABEL $SWAP /t/swapfile | tr '\n' ' ')"; umount_all ;;
*" case=forced "*) # erros graves: só com a correção forçada, que pode perder arquivos
    install; mkdir -p /t/opt/pasta; echo guardado >/t/opt/pasta/coisa; umount_all; mount -t ext4 $HOMEDISK /h; mkdir /h/ana/Cartas; echo segredo >/h/ana/Cartas/juiz.txt; chown -R 1000:1000 /h/ana; umount /h
    ruin $ROOT /opt/pasta; ruin $HOMEDISK /ana/Cartas; refresh
    start forced; ask diagnose; plan '"R1"'; plan '"R1","R5"' ',"force":true'; execute; await; ask report; ask diagnose; finish
    mount_all; mount -t ext4 $HOMEDISK /h; say "forced|found|$(cat /t/lost+found/* /h/lost+found/* 2>/dev/null | sort | tr '\n' ' ')"; umount /h; umount_all ;;
*" case=killed "*) # helper morto enquanto cria o initramfs, e o seguinte termina
    install; upgrade configurar; umount_all
    start killed; ask diagnose; plan "$ALL"; execute; until_ '"step":"packagesConfigure"'; sleep 1; kill -9 $pid; finish; mount_all; say "killed|policy|$(ls -la /t/usr/sbin/policy-rc.d 2>/dev/null | awk '{print $1,$5}')"; umount_all
    all recovered; facts recovered ;;
*" case=biossession "*) # pendrive em BIOS, sistema em UEFI, com o GRUB inacabado, sem o assinado, e Windows
    install; rm -r /t/usr/lib/grub/x86_64-efi-signed; mkdir -p /t/boot/efi/EFI/Microsoft/Boot; echo w >/t/boot/efi/EFI/Microsoft/Boot/bootmgfw.efi; printf 'W\0i\0n\0d\0o\0w\0s\0 \0001\0001\0' >/t/boot/efi/EFI/Microsoft/Boot/BCD
    upgrade configurar; umount_all
    start bios; ask diagnose; plan "$ALL"; plan "$ALL" ',"fallback":true'; execute; await; ask diagnose; finish; facts bios ;;
*" case=space "*) # raiz cheia: escolher o que apagar, e as maiores pastas pessoais
    HOMEDISK=/dev/vda6; install; umount_all; mount_all; sed -i '/home/d' /t/etc/fstab; mkdir -p /t/home/ana/Vídeos /t/home/ana/Fotos; fallocate -l 300M /t/home/ana/Vídeos/filme; fallocate -l 120M /t/home/ana/imagem.iso; chown -R 1000:1000 /t/home/ana
    j=/t/var/log/journal/0123456789abcdef0123456789abcdef; mkdir -p $j; for i in 1 2 3 4; do fallocate -l 50M $j/system@0123456789abcdef0123456789abcdef-000000000000000$i-000600000000000$i.journal; done; echo x >$j/system.journal
    fallocate -l 90M /t/var/cache/apt/archives/busybox_0_amd64.deb; fallocate -l 20M /t/var/cache/apt/archives/partial/x.deb; dd if=/dev/zero of=/t/cheio bs=1M 2>/dev/null; umount_all
    start space; ask diagnose; plan '"R2"'; plan '"R2"' ',"items":[]'; plan '"R2"' ',"items":["logs"]'; execute; await; ask diagnose; finish; mount_all; say "space|left|$(ls $j | wc -l) $(ls /t/var/cache/apt/archives/*.deb | wc -l) $(ls -d /t/home/ana/Vídeos/filme)"; umount_all
    all spaceall '"R2"'; mount_all; say "spaceall|left|$(ls $j | wc -l) $(find /t/var/cache/apt/archives -name '*.deb' | wc -l) $(ls -d /t/home/ana/Vídeos/filme)"; umount_all ;;
esac
say "end"
sync; poweroff -f
