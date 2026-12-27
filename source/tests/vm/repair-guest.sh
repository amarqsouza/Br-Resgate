#!/bin/busybox sh
# Roda dentro da VM, como /init: instala um sistema, estraga a inicialização dele
# e pede o reparo ao helper. As linhas com "@@" são lidas pelo repair.sh.
. /guest-lib.sh

# install: como faz o instalador do Br OS.
install() {
    mkfs.ext4 -q -F -b 4096 -U $ROOTID $ROOT; mount -t ext4 $ROOT /t; mkdir -p /t/boot /t/var
    printf 'UUID=%s / ext4 defaults 0 1\n' $ROOTID >/tmp/fstab
    [ -z "$BOOT" ] || { mkfs.ext4 -q -F -b 4096 -L inicio $BOOT; mount -t ext4 $BOOT /t/boot; echo 'LABEL=inicio /boot ext4 defaults 0 2' >>/tmp/fstab; }
    [ -z "$VAR" ] || { mkfs.ext4 -q -F -b 4096 -L variavel $VAR; mount -t ext4 $VAR /t/var; echo 'LABEL=variavel /var ext4 defaults 0 2' >>/tmp/fstab; }
    [ -z "$ESP" ] || { mkfs.vfat -F 32 -i ABCD1234 $ESP >/dev/null; mkdir -p /t/boot/efi; mount -t vfat $ESP /t/boot/efi; echo 'UUID=ABCD-1234 /boot/efi vfat defaults 0 2' >>/tmp/fstab; }
    tar -x -f /dev/vdd -C /t 2>/dev/null; cp /tmp/fstab /t/etc/fstab; refresh
    if [ -n "$ESP" ]; then
        [ $UEFI = 1 ] || no=--no-nvram
        inside grub-install --target=x86_64-efi --efi-directory=/boot/efi --bootloader-id=Br_OS $no
        # Vizinhos na mesma partição, que não podem mudar.
        E=/t/boot/efi/EFI; mkdir -p $E/ubuntu $E/Microsoft/Boot
        echo outro >$E/ubuntu/grubx64.efi; echo 'search.fs_uuid 99999999-9999-4999-8999-999999999999 root' >$E/ubuntu/grub.cfg
        echo w >$E/Microsoft/Boot/bootmgfw.efi; printf 'W\0i\0n\0d\0o\0w\0s\0 \0001\0001\0' >$E/Microsoft/Boot/BCD
    else
        inside grub-install --target=i386-pc $DISK
    fi
    inside update-grub
}
repair() { start $1; ask diagnose; plan '"R5"' "$2"; execute; await; ask diagnose; finish; }
uefi_disk() { DISK=/dev/vda; ESP=/dev/vda1; ROOT=/dev/vda2; BOOT= VAR=; BIOSBOOT=; }
bios_disk() { DISK=/dev/vda; ROOT=/dev/vda1; ESP= BOOT= VAR= BIOSBOOT=; }
number() { efibootmgr | sed -n 's/^Boot\(....\)\* Br_OS.*/\1/p' | head -1; }

case " $(cat /proc/cmdline) " in
*" case=loader "*) # T1
    uefi_disk; install; neighbours original; mount_all; rm -r /t/boot/efi/EFI/Br_OS; umount_all
    repair loader; neighbours loader ;;
*" case=secure "*) # T1 e T2 juntos, com o Secure Boot ligado na live e depois
    say "secure|secureboot|$(tail -c1 /sys/firmware/efi/efivars/SecureBoot-* | od -An -tu1 | tr -d ' ')"
    uefi_disk; install; rm -r /t/boot/efi/EFI/Br_OS; umount_all; efibootmgr -q -B -b "$(number)"; refresh
    repair secure; mount_all; if [ -e /t/boot/efi/EFI/BOOT ]; then say "secure|fallback|yes"; else say "secure|fallback|no"; fi; umount_all ;;
*" case=entry "*) # T2, com outro sistema de mesmo nome em outro disco
    uefi_disk; install; umount_all; efibootmgr -q -B -b "$(number)"
    mkfs.vfat -F 32 /dev/vdb1 >/dev/null; refresh; efibootmgr -q -c -d /dev/vdb -p 1 -L Br_OS -l '\EFI\Br_OS\shimx64.efi'; refresh
    repair entry; say "entry|names|$(efibootmgr | grep -c ' Br_OS')" ;;
*" case=undo "*) # /boot e /var separados, Windows fora do menu, desfazer e reparar de novo
    uefi_disk; BOOT=/dev/vda3 VAR=/dev/vda4; install; rm -r /t/boot/efi/EFI/Br_OS /t/boot/grub/grub.cfg; umount_all; efibootmgr -q -B -b "$(number)"
    state /tmp/before; repair undo; mount_all; say "undo|windows|$(grep -c bootmgfw.efi /t/boot/grub/grub.cfg)"; say "undo|menu|$(grep -o "menuentry '[^']*'" /t/boot/grub/grub.cfg | head -1)"; umount_all
    undone undone; state /tmp/after; same undone /tmp/before /tmp/after
    repair again
    # Usado depois do reparo: o desfazer tem de recusar, sem mudar nada.
    mount_all; echo '# novo kernel' >>/t/boot/grub/grub.cfg; umount_all; state /tmp/before; undone changed; state /tmp/after; same changed /tmp/before /tmp/after ;;
*" case=failure "*)
    uefi_disk; install; mv /t/usr/sbin/grub-install /t/usr/sbin/grub-install.real; mv /t/usr/sbin/update-grub /t/usr/sbin/update-grub.real
    wrap() { mount_all; printf '#!/bin/sh\n%s\n' "$2" >/t/usr/sbin/$1; chmod 755 /t/usr/sbin/$1; umount_all; }
    rm -r /t/boot/efi/EFI/Br_OS; umount_all; wrap update-grub 'exec update-grub.real'
    wrap grub-install 'grub-install.real "$@"; echo falhou >&2; exit 1'; state /tmp/before; repair failed; state /tmp/after; same failed /tmp/before /tmp/after
    wrap grub-install 'exec grub-install.real "$@"'; wrap update-grub 'echo vazio >/boot/grub/grub.cfg'; state /tmp/before; repair badmenu; state /tmp/after; same badmenu /tmp/before /tmp/after
    # Helper morto no meio, com um programa do sistema ainda em execução: a próxima sessão o encerra e oferece o desfazer.
    wrap update-grub 'echo parcial >/boot/grub/grub.cfg; sleep 60'; state /tmp/before
    start killed; ask diagnose; plan '"R5"'; execute; w=0; while ! grep -q grubMenu /tmp/out && [ $w -lt 600 ]; do usleep 50000; w=$((w+1)); done; sleep 1; kill -9 $pid; finish
    undone recovered; state /tmp/after; same recovered /tmp/before /tmp/after
    # Interface encerrada no meio (T12): o reparo vai até o fim.
    wrap update-grub 'sleep 2; exec update-grub.real'
    start closed; ask diagnose; plan '"R5"'; execute; w=0; while ! grep -q grubMenu /tmp/out && [ $w -lt 600 ]; do usleep 50000; w=$((w+1)); done; finish ;;
*" case=biossession "*) # T13: pendrive em BIOS, sistema em UEFI
    uefi_disk; install; rm -r /t/boot/efi/EFI/Br_OS; mkdir -p /t/boot/efi/EFI/BOOT; echo outro >/t/boot/efi/EFI/BOOT/bootx64.efi; umount_all; state /tmp/before
    start biosblocked; ask diagnose; plan '"R5"'; execute; await; finish
    repair fallback ',"fallback":true'; undone fallbackundone; state /tmp/after; same fallbackundone /tmp/before /tmp/after
    repair fallbackagain ',"fallback":true' ;;
*" case=mbr "*) # T3
    bios_disk; install; umount_all; dd if=$DISK bs=1 skip=440 count=72 2>/dev/null | md5sum >/tmp/table
    dd if=/dev/zero of=$DISK bs=440 count=1 conv=notrunc 2>/dev/null; refresh; state /tmp/before
    repair mbr; dd if=$DISK bs=1 skip=440 count=72 2>/dev/null | md5sum >/tmp/table2; same mbr /tmp/table /tmp/table2
    undone mbrundone; state /tmp/after; same mbrundone /tmp/before /tmp/after; repair mbragain ;;
*" case=gpt "*)
    bios_disk; ROOT=/dev/vda2; BIOSBOOT=/dev/vda1; install; umount_all
    dd if=/dev/zero of=$BIOSBOOT bs=1M count=1 2>/dev/null; dd if=/dev/zero of=$DISK bs=440 count=1 conv=notrunc 2>/dev/null
    sfdisk -q --part-type $DISK 1 L; refresh; start nobiosboot; ask diagnose; plan '"R5"'; finish
    sfdisk -q --part-type $DISK 1 21686148-6449-6E6F-744E-656564454649; refresh; state /tmp/before
    repair gpt; undone gptundone; state /tmp/after; same gptundone /tmp/before /tmp/after; repair gptagain ;;
*" case=refusals "*)
    uefi_disk; install; umount_all; mkswap /dev/vda5 >/dev/null; refresh
    printf 'S1SUSPEND\0' | dd of=/dev/vda5 bs=1 seek=4086 conv=notrunc 2>/dev/null; refresh; start hibernated; ask diagnose; plan '"R5"'; undo; finish; mkswap /dev/vda5 >/dev/null; refresh
    start nodiagnosis; plan '"R5"'; finish
    start outdated; ask diagnose; mount_all; echo x >/t/x; umount_all; plan '"R5"'; ask diagnose; plan '"R5"'; mount_all; echo y >/t/x; umount_all; before=$(total); execute; await; P=inventado; execute; await; finish
    start mounted; ask diagnose; plan '"R5"'; mount -t ext4 -o ro,noload $ROOT /t; execute; await; plan '"R5"'; umount /t; finish
    start hostile; ask diagnose; ask undo ',"backup":"../../../etc"'; finish
    mount_all; mv /t/usr/sbin/grub-install /t/x; mv /t/boot/vmlinuz-* /t/root/; umount_all; start missing; ask diagnose; plan '"R5"'; finish; mount_all; mv /t/x /t/usr/sbin/grub-install; mv /t/root/vmlinuz-* /t/boot/; umount_all
    # Duas partições EFI no disco e nenhuma no fstab.
    mount_all; sed -i /efi/d /t/etc/fstab; umount_all; sfdisk -q --part-type $DISK 5 C12A7328-F81F-11D2-BA4B-00A0C93EC93B; dd if=/dev/zero of=/dev/vda5 bs=1M count=16 2>/dev/null; mkfs.vfat -F 16 /dev/vda5 >/dev/null; refresh; start choose; ask diagnose; plan '"R5"'; plan '"R5"' ',"efi":"/dev/vda1"'; plan '"R5"' ',"efi":"/dev/vda2"'; finish
    debugfs -w -R 'clri /home/ana' $ROOT 2>/dev/null; refresh; start damaged; ask diagnose; plan '"R5"' ',"efi":"/dev/vda1"'; finish ;;
esac
say "end"
sync; poweroff -f
