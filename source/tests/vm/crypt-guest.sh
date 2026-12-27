#!/bin/busybox sh
# Roda dentro da VM, como /init: instala um Br OS mínimo em disco criptografado, como o
# Calamares do Br OS deixa, estraga e pede ao helper o reparo. Lido pelo crypt.sh.
. /guest-lib.sh
ifconfig lo 127.0.0.1 up
LUKSID=44444444-4444-4444-8444-444444444444; HOMELUKS=55555555-5555-4555-8555-555555555555; SWAPLUKS=66666666-6666-4666-8666-666666666666
DISK=/dev/vda; ESP=/dev/vda1; PART=/dev/vda2; HOMEPART=/dev/vda4; SWAPPART=/dev/vda5; BOOT= VAR= BIOSBOOT=
ROOT=/dev/mapper/luks-$LUKSID; PASS=ZEBRA7senha; OTHER=outra; KEY=/crypto_keyfile.bin
TYPE=luks1; KDF="--pbkdf-force-iterations 1000"; FAST="--pbkdf pbkdf2 --pbkdf-force-iterations 1000"
c() { cryptsetup "$@"; }
open_() { printf %s "$PASS" | c open --key-file - $PART luks-$LUKSID; refresh; }
close_() { umount_all; for m in luks-$LUKSID luks-$HOMELUKS luks-$SWAPLUKS; do [ ! -e /dev/mapper/$m ] || c close $m; done; refresh; }
enter() { open_; mount_all; }

# install: ESP, raiz, /home e swap criptografados; e /boot aberto, se BOOT for definido.
install() {
    printf %s "$PASS" | c luksFormat -q --type $TYPE $KDF --uuid $LUKSID $PART -
    printf $OTHER | c luksFormat -q --type $TYPE $FAST --uuid $HOMELUKS $HOMEPART -
    printf $OTHER | c luksFormat -q --type $TYPE $FAST --uuid $SWAPLUKS $SWAPPART -
    open_; printf $OTHER | c open --key-file - $HOMEPART luks-$HOMELUKS; printf $OTHER | c open --key-file - $SWAPPART luks-$SWAPLUKS
    mkfs.ext4 -q -F -b 4096 -U $ROOTID $ROOT; mount -t ext4 $ROOT /t; mkdir -p /t/boot
    printf '/dev/mapper/luks-%s / ext4 defaults 0 1\n' $LUKSID >/tmp/fstab
    [ -z "$BOOT" ] || { mkfs.ext4 -q -F -b 4096 -L inicio $BOOT; mount -t ext4 $BOOT /t/boot; echo 'LABEL=inicio /boot ext4 defaults 0 2' >>/tmp/fstab; }
    if [ -n "$ESP" ]; then mkfs.vfat -F 32 -i ABCD1234 $ESP >/dev/null; mkdir -p /t/boot/efi; mount -t vfat $ESP /t/boot/efi; echo 'UUID=ABCD-1234 /boot/efi vfat defaults 0 2' >>/tmp/fstab; fi
    mkfs.ext4 -q -F -b 4096 /dev/mapper/luks-$HOMELUKS; mkswap /dev/mapper/luks-$SWAPLUKS >/dev/null
    printf '/dev/mapper/luks-%s /home ext4 defaults 0 2\n/dev/mapper/luks-%s swap swap defaults 0 0\n' $HOMELUKS $SWAPLUKS >>/tmp/fstab
    tar -x -f /dev/vdd -C /t 2>/tmp/tar || say "vm|setup|tar $(tail -c 300 /tmp/tar | tr '\n' ' ')"
    cp /tmp/fstab /t/etc/fstab
    mkdir -p /h; mount -t ext4 /dev/mapper/luks-$HOMELUKS /h; cp -r /t/home/ana /h/; chown -R 1000:1000 /h/ana; umount /h; rm -r /t/home/ana
    # Como o luksbootkeyfile, o fstab e o initramfscfg do Calamares.
    dd if=/dev/urandom of=/t$KEY bs=512 count=4 2>/dev/null; chmod 400 /t$KEY
    printf %s "$PASS" | c luksAddKey $FAST --key-file - $PART /t$KEY
    for p in $HOMEPART $SWAPPART; do printf $OTHER | c luksAddKey $FAST --key-file - $p /t$KEY; done
    for id in $LUKSID $HOMELUKS $SWAPLUKS; do printf 'luks-%s UUID=%s     %s luks,discard,keyscript=/bin/cat\n' $id $id $KEY; done >/t/etc/crypttab
    cp /encrypt_hook /t/usr/share/initramfs-tools/hooks/encrypt_hook; chmod 755 /t/usr/share/initramfs-tools/hooks/encrypt_hook
    echo UMASK=0077 >/t/etc/initramfs-tools/conf.d/calamares-safe-initramfs.conf
    echo 'GRUB_ENABLE_CRYPTODISK=y' >>/t/etc/default/grub
    refresh
    printf '#!/bin/sh\nset -e\nfor k in /boot/vmlinuz-*; do update-initramfs -c -k "${k#/boot/vmlinuz-}"; done\n' >/t/root/inicio
    inside sh /root/inicio
    if [ -n "$ESP" ]; then
        [ $UEFI = 1 ] && no= || no=--no-nvram
        inside grub-install --target=x86_64-efi --efi-directory=/boot/efi --bootloader-id=Br_OS $no
    else
        inside grub-install --target=i386-pc $DISK
    fi
    inside update-grub
}
# again: o initramfs refeito, já com o defeito, como em qualquer atualização.
again() { inside sh -c 'for k in /boot/vmlinuz-*; do update-initramfs -u -k "${k#/boot/vmlinuz-}" || exit 1; done'; }
broken() { dd if=/dev/vda of=/dev/vde bs=4M 2>/dev/null; sync; }

# unlock <senha...>: responde a cada pergunta com a senha seguinte.
unlock() {
    asked=$(grep -c '"type":"question"' /tmp/out)
    r=$ROOT; i=$ROOTID; ROOT=${WHICH:-$PART}; ROOTID=${WHICHID:-$LUKSID}; send unlock; ROOT=$r; ROOTID=$i
    for s in "$@"; do
        asked=$((asked+1)); w=0
        while [ $(grep -c '"type":"question"' /tmp/out) -lt $asked ] && [ $w -lt 600 ]; do usleep 50000; w=$((w+1)); done
        answer "$s"
    done
    await
}
ALL='"R1","R2","R3","R8","R4","R5"'
# all <nome> [opções]: abre, examina, repara tudo o que é recomendado e examina de novo.
all() { start $1; unlock "$PASS"; ask diagnose; plan "$ALL" "$2"; execute; await; ask diagnose; finish; facts $1; }
facts() {
    enter
    say "$1|crypttab|$(tr '\n' '~' </t/etc/crypttab)"
    say "$1|slots|$(c luksDump $PART | grep -cE '^Key Slot .: ENABLED|^  [0-9]+: luks2')"
    say "$1|password|$(printf %s "$PASS" | c open --test-passphrase --key-file - $PART && echo yes)"
    say "$1|key|$([ -e /t$KEY ] && c open --test-passphrase --key-file /t$KEY $PART && stat -c '%a %u %s' /t$KEY)"
    say "$1|images|$(for k in /t/boot/initrd.img-*; do lsinitramfs -l $k | grep -cE 'crypto_keyfile.bin|cryptroot/keyfiles/.*key' | tr '\n' ' '; stat -c %a $k | tr '\n' ' '; done)"
    say "$1|hook|$(grep -v '^#' /t/etc/cryptsetup-initramfs/conf-hook 2>/dev/null | tr '\n' ' ')"
    close_
}

case " $(cat /proc/cmdline) " in
*" case=healthy "*) # nada errado: a senha errada é pedida de novo, e nada é gravado
    install; close_
    start examined; unlock errada "$PASS"; ask diagnose; ask folders; ask lock; finish
    start cancelled; r=$ROOT; ROOT=$PART ROOTID=$LUKSID send unlock; question unlock; j=$job; id=$((id+1)); echo "{\"version\":1,\"id\":$id,\"type\":\"cancel\"}" >&7; job=$j; await; finish
    # O mesmo disco já aberto pelo gerenciador de arquivos.
    open_; start busy; unlock; finish; close_
    # Senhas diferentes: a /home abre, mas não há sistema nela.
    WHICH=$HOMEPART; WHICHID=$HOMELUKS; start nosystem; unlock outra; finish; WHICH= WHICHID=
    start user; unlock "$PASS"; ask diagnose; plan '"R6"'; execute; question newPassword; answer nova; await; finish
    all healthy ;;
*" case=keyscript "*) # T15, desfeito e reparado outra vez
    install; sed -i "1s/$(echo $KEY | sed 's/\//\\\//g')/none/" /t/etc/crypttab; again; cp /t/etc/crypttab /tmp/before; close_; broken
    all keyscript
    # O último reparo é o do menu; depois, o da criptografia.
    start undone; unlock "$PASS"; ask diagnose; undo; ask diagnose; undo; ask diagnose; finish; enter; same undone /tmp/before /t/etc/crypttab; say "undone|slots|$(c luksDump $PART | grep -c ENABLED)"; close_
    all repeated ;;
*" case=secure "*) # T1 e T15 juntos, com o Secure Boot ligado na live e depois
    install; sed -i "1s/$(echo $KEY | sed 's/\//\\\//g')/none/" /t/etc/crypttab; again; rm -r /t/boot/efi/EFI/Br_OS; close_; all secure ;;
*" case=uuid "*) # T16
    install; sed -i "1s/UUID=$LUKSID/UUID=99999999-9999-4999-8999-999999999999/" /t/etc/crypttab; again; close_; broken; all uuid ;;
*" case=package "*) # T17
    install; inside env DEBIAN_FRONTEND=noninteractive dpkg --purge --force-depends cryptsetup-initramfs systemd-cryptsetup; again; close_; broken
    server on; all package; server off ;;
*" case=update "*) # T21 e T24: atualização interrompida, sem o cryptsetup-initramfs, e a senha errada primeiro
    install; inside env DEBIAN_FRONTEND=noninteractive dpkg --purge --force-depends cryptsetup-initramfs; upgrade configurar; rm -r /t/boot/efi/EFI/Br_OS; close_; broken
    server on; start update; unlock errada "$PASS"; ask diagnose; plan "$ALL"; execute; await; ask diagnose; finish; server off; facts update
    enter; say "update|audit|$(chroot /t dpkg --audit 2>&1 | tr '\n' ' ')"; close_ ;;
*" case=key "*) # T18, com a cópia do cabeçalho no pendrive e a senha procurada em toda parte
    install; rm /t$KEY; again; close_; broken
    ( while [ ! -e /tmp/fim ]; do cat /proc/[0-9]*/cmdline /proc/[0-9]*/environ 2>/dev/null | tr '\0' '\n' | grep '[Z]EBRA7' >>/tmp/vazou; done ) & watcher=$!
    start key; unlock "$PASS" outra; ask diagnose; plan "$ALL"; plan "$ALL" ',"encryption":{"backup":"/dev/sda"}'; execute; await; ask report; ask diagnose; cp /tmp/out /tmp/tudo; finish; cat /tmp/err >>/tmp/tudo
    touch /tmp/fim /tmp/vazou; wait $watcher; facts key
    mkdir -p /u; mount -t vfat -o ro /dev/sda /u; say "key|backup|$(ls /u | wc -l) $(for f in /u/*.luks; do printf %s "$PASS" | c open --test-passphrase --header $f --key-file - $PART && echo opens; done)"; umount /u
    enter; say "key|leaks|processos=$(wc -l </tmp/vazou) helper=$(grep -c ZEBRA /tmp/tudo) disco=$(grep -rl ZEBRA /t/etc /t/var /t/root 2>/dev/null | wc -l) live=$(grep -rl ZEBRA /run /etc 2>/dev/null | wc -l)"; close_ ;;
*" case=nokey "*) # T18 sem pendrive: a senha, a mesma em todos, passa a ser pedida mais vezes
    OTHER=$PASS; install; rm /t$KEY; again; close_
    # Escolheu a partição da /home: com a mesma senha, o sistema é achado assim mesmo.
    WHICH=$HOMEPART; WHICHID=$HOMELUKS; start fromhome; unlock "$PASS"; ask diagnose; finish; WHICH= WHICHID=; all nokey ',"encryption":{"withoutKey":true}' ;;
*" case=argon2 "*) # T19
    TYPE=luks2; KDF="--pbkdf argon2id --pbkdf-memory 65536 --pbkdf-parallel 1 --pbkdf-force-iterations 4"; install; close_; broken
    start refused; unlock "$PASS"; ask diagnose; plan "$ALL" ',"encryption":{"backup":"/dev/sda"}'; execute; question convertKey; answer stop; await; finish
    start argon2; unlock "$PASS"; ask diagnose; plan "$ALL" ',"encryption":{"backup":"/dev/sda"}'; execute; question convertKey; answer convert; await; ask diagnose; finish; facts argon2
    say "argon2|kdf|$(c luksDump $PART | sed -n '/^Keyslots:/,/^Tokens:/s/.*PBKDF: *//p' | tr '\n' ' ')" ;;
*" case=openboot "*) # T20: /boot sem criptografia, com a chave exposta nele
    TYPE=luks2; KDF="--pbkdf argon2id --pbkdf-memory 65536 --pbkdf-parallel 1 --pbkdf-force-iterations 4"; BOOT=/dev/vda3; install; close_; broken; all openboot ;;
*" case=hibernated "*) # a sessão hibernada está na swap criptografada
    install; printf 'S1SUSPEND\0' | dd of=/dev/mapper/luks-$SWAPLUKS bs=1 seek=4086 conv=notrunc 2>/dev/null; close_
    start hibernated; unlock "$PASS"; ask diagnose; plan '"R5"'; finish ;;
*" case=killed "*) # helper morto com o disco aberto para escrita: o seguinte fecha e recomeça
    install; sed -i "1s/$(echo $KEY | sed 's/\//\\\//g')/none/" /t/etc/crypttab; again; close_
    start killed; unlock "$PASS"; ask diagnose; plan "$ALL"; execute; until_ '"step":"initramfs"'; sleep 1; kill -9 $pid; exec 7>&-; wait $pid; say "killed|open|$(dmsetup ls | grep -c luks)"
    sleep 1; start recovered; ask scan; finish; all again ;;
*" case=bios "*) # BIOS: o GRUB abre o disco a partir do setor inicial
    ESP=; BIOSBOOT=/dev/vda3; sfdisk -q --part-type $DISK 3 21686148-6449-6E6F-744E-656564454649; refresh; install; close_
    dd if=/dev/zero of=$BIOSBOOT bs=1M count=1 2>/dev/null; dd if=/dev/zero of=$DISK bs=440 count=1 conv=notrunc 2>/dev/null; refresh
    enter; sed -i '/CRYPTODISK/d' /t/etc/default/grub; close_; all bios ;;
esac
say "end"
sync; poweroff -f
