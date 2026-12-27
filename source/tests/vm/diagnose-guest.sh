#!/bin/busybox sh
# Roda dentro da VM, como /init: cria sistemas com um defeito de cada vez e
# chama o helper. As linhas com "@@" são lidas pelo diagnose.sh.
b=/bin/busybox
for tool in $($b --list); do [ -e /usr/bin/$tool ] || [ -e /usr/sbin/$tool ] || $b ln -s busybox /bin/$tool 2>/dev/null; done
export PATH=/usr/sbin:/usr/bin:/bin LC_ALL=C.UTF-8
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev; mount -t tmpfs run /run
for m in /modules/*.ko; do insmod "$m"; done
UEFI=0
if [ -d /sys/firmware/efi ]; then UEFI=1; mount -t efivarfs efivarfs /sys/firmware/efi/efivars; fi
systemd-udevd --daemon 2>/dev/null
refresh() { udevadm trigger --action=change --subsystem-match=block; udevadm settle --timeout=20; }
udevadm trigger --action=add --subsystem-match=block; udevadm settle --timeout=20
mkdir -p /run/live/medium /t /e /secret
echo segredo-da-live >/secret/file
mkfs.ext4 -q /dev/vdc; mount -t ext4 -o ro /dev/vdc /run/live/medium
stty -F /dev/ttyS0 -opost
say() { echo "@@$*" >/dev/ttyS0; }

ROOTID=11111111-1111-4111-8111-111111111111
BOOTID=22222222-2222-4222-8222-222222222222
SWAPID=33333333-3333-4333-8333-333333333333
BIOSID=44444444-4444-4444-8444-444444444444

# system <pasta> <uuid do /boot>: arquivos de um Br OS mínimo
system() {
    mkdir -p $1/etc $1/var/lib/dpkg/updates $1/boot/grub $1/home/ana
    printf 'NAME="Br OS"\nID=bros\nVERSION_ID="13"\nVERSION="13 (dira)"\n' >$1/etc/os-release
    ln -s /secret/file $1/etc/hostname
    printf 'root:x:0:0::/root:/bin/bash\nana:x:1000:1000::/home/ana:/bin/bash\n' >$1/etc/passwd
    printf 'Package: a\nStatus: install ok installed\n\nPackage: b\nStatus: install ok installed\n' >$1/var/lib/dpkg/status
    echo k >$1/boot/vmlinuz-6; echo i >$1/boot/initrd.img-6
    printf 'search --no-floppy --fs-uuid --set=root %s\n linux /boot/vmlinuz-6 root=UUID=%s ro\n' $2 $2 >$1/boot/grub/grub.cfg
}
# Sistema UEFI em /dev/vda: ESP, raiz e swap.
fresh() {
    mkfs.vfat -F 32 -i ABCD1234 /dev/vda1 >/dev/null
    mkfs.ext4 -q -F -U $ROOTID /dev/vda2
    mkswap -U $SWAPID /dev/vda3 >/dev/null
    mount -t ext4 /dev/vda2 /t; mount -t vfat /dev/vda1 /e
    system /t $ROOTID
    mkdir -p /t/boot/grub/x86_64-efi /e/EFI/Br_OS
    printf 'UUID=ABCD-1234 /boot/efi vfat defaults 0 2\nUUID=%s / ext4 defaults 0 1\nUUID=%s none swap sw 0 0\n' $ROOTID $SWAPID >/t/etc/fstab
    echo s >/e/EFI/Br_OS/shimx64.efi; echo g >/e/EFI/Br_OS/grubx64.efi
    printf 'search.fs_uuid %s root\n' $ROOTID >/e/EFI/Br_OS/grub.cfg
}
done_() { umount /t /e 2>/dev/null; sync; refresh; }
sectors() { awk '{print $5+0 ? $7 : $7}' /sys/block/$1/stat; }
request() { printf '{"version":1,"id":%s,"type":"%s","data":{"device":"%s","uuid":"%s"}}\n' "$1" "$2" "$3" "$4"; }
leftovers() {
    left="$(dmsetup ls 2>/dev/null | grep -v 'No devices'; losetup -a; grep br-resgate /proc/mounts; ls /run/udev/rules.d 2>/dev/null)"
    say "$1|leftovers|$(echo $left)"
}
# examine <caso> <disco> <partição> <uuid>
examine() {
    echo 3 >/proc/sys/vm/drop_caches
    before="$(sectors $2)"
    rm -f /tmp/in /tmp/out; mkfifo /tmp/in
    /bin/helper </tmp/in >/tmp/out 2>/tmp/err &
    pid=$!
    exec 7>/tmp/in
    request 1 scan >&7
    n=0; while ! grep -qE '"id":1,.*"type":"(result|error)"' /tmp/out && [ $n -lt 200 ]; do usleep 50000; n=$((n+1)); done
    request 2 diagnose /dev/$3 $4 >&7
    n=0; while ! grep -qE '"id":2.*"type":"(result|error)"' /tmp/out && [ $n -lt 400 ]; do usleep 50000; n=$((n+1)); done
    exec 7>&-
    wait $pid; code=$?
    sync
    grep -v '"type":"log"' /tmp/out | while read -r line; do say "$1|answer|$line"; done
    say "$1|exit|$code"
    say "$1|stderr|$(tr '\n' ' ' </tmp/err)"
    say "$1|written|$(( $(sectors $2) - before ))"
    leftovers "$1"
}
uefi() { examine "$1" vda vda2 $ROOTID; }

if [ $UEFI = 1 ]; then
    efibootmgr -q -c -d /dev/vda -p 1 -L Br_OS -l '\EFI\Br_OS\shimx64.efi'
fi
# Cada VM roda um grupo de casos, para que terminem juntas.
case " $(cat /proc/cmdline) " in
*" group=1 "*)
    fresh; done_; uefi healthy
    fresh; rm -r /e/EFI/Br_OS; done_; uefi loader
    fresh; sed -i "s/$ROOTID/99999999-9999-4999-8999-999999999999/" /t/etc/fstab; done_; uefi fstab
    fresh; echo 'UUID=dead / x' >/dev/null; echo 'UUID=dead-beef /dados ext4 defaults 0 2' >>/t/etc/fstab; done_; uefi datadisk
    fresh; echo 'UUID=dead-beef /dados ext4 nofail 0 2' >>/t/etc/fstab; done_; uefi nofail
    fresh; sed -i '$s/installed/half-configured/' /t/var/lib/dpkg/status; echo x >/t/var/lib/dpkg/updates/0001; done_; uefi packages
    ;;
*" group=2 "*)
    fresh; rm /t/boot/initrd.img-6; fallocate -l 800M /t/home/ana/filme; done_; uefi full
    fresh; mkdir -p /e/EFI/Microsoft/Boot; echo w >/e/EFI/Microsoft/Boot/bootmgfw.efi; done_; uefi windows
    fresh; printf 'S1SUSPEND\0' | dd of=/dev/vda3 bs=1 seek=4086 conv=notrunc 2>/dev/null; done_; uefi hibernated
    fresh; dd if=/dev/zero of=/t/swapfile bs=4096 count=10 2>/dev/null; printf 'S1SUSPEND\0' | dd of=/t/swapfile bs=1 seek=4086 conv=notrunc 2>/dev/null; done_; uefi swapfile
    fresh; sed -i 's/ID=bros/ID=ubuntu/' /t/etc/os-release; done_; uefi unsupported
    ;;
*" group=3 "*)
    # Desligado à força: journal pendente e um arquivo apagado que ainda estava aberto.
    fresh; umount /e; sync
    echo aberto >/t/home/ana/aberto; exec 9</t/home/ana/aberto; sync; rm /t/home/ana/aberto
    i=0; while [ $i -lt 50 ]; do echo $i >/t/home/ana/f$i; i=$((i+1)); done; sync
    dd if=/dev/vda2 of=/dev/vdd bs=1M 2>/dev/null; sync
    exec 9<&-; umount /t; dd if=/dev/vdd of=/dev/vda2 bs=1M 2>/dev/null; dd if=/dev/zero of=/dev/vdd bs=1M count=4 2>/dev/null; done_
    say "journal|features|$(dumpe2fs -h /dev/vda2 2>/dev/null | grep -E 'features|orphan' | tr '\n' ' ')"
    uefi journal

    # Sistema de arquivos danificado: o inode de uma pasta zerado.
    fresh; done_; debugfs -w -R 'clri /home/ana' /dev/vda2 2>/dev/null; done_; uefi damaged
    ;;
*" group=4 "*)
    # Montado pela sessão, como faz o gerenciador de arquivos.
    fresh; done_; mkdir -p /media/x; mount -t ext4 -o strictatime,noinit_itable /dev/vda2 /media/x
    # O próprio ext4 ainda grava por alguns segundos depois de montar: espera antes de medir.
    sync; sleep 6; sync; uefi mounted; umount /media/x

    # Interface encerrada no meio, e helper morto no meio seguido de outro.
    fresh; done_
    ( request 2 diagnose /dev/vda2 $ROOTID ) | /bin/helper >/tmp/out 2>/tmp/err
    say "interrupted|answer|$(tail -1 /tmp/out)"; leftovers interrupted
    mkfifo /tmp/k; /bin/helper </tmp/k >/dev/null 2>&1 & pid=$!
    exec 7>/tmp/k; request 2 diagnose /dev/vda2 $ROOTID >&7
    n=0; while ! dmsetup ls 2>/dev/null | grep -q br-resgate && [ $n -lt 2000 ]; do usleep 1000; n=$((n+1)); done
    kill -9 $pid; exec 7>&-; wait $pid
    say "killed|snapshot|$(dmsetup ls | grep -c br-resgate)"
    uefi killed

    if [ $UEFI = 1 ]; then
        number="$(efibootmgr | sed -n 's/^Boot\(....\)\* Br_OS.*/\1/p')"; efibootmgr -q -B -b "$number"
        uefi entry
    fi
    ;;
*" group=5 "*)
    # Sistema BIOS em /dev/vdb, com /boot e /home separados.
    bios() {
        mkfs.ext4 -q -F -U $BOOTID /dev/vdb1; mkfs.ext4 -q -F -U $BIOSID /dev/vdb2; mkfs.ext4 -q -F -L casa /dev/vdb3
        mount -t ext4 /dev/vdb2 /t; mkdir -p /t/boot /t/home; mount -t ext4 /dev/vdb1 /t/boot; system /t $BOOTID
        mkdir -p /t/boot/grub/i386-pc; echo c >/t/boot/grub/i386-pc/core.img
        printf 'UUID=%s / ext4 defaults 0 1\nUUID=%s /boot ext4 defaults 0 2\nLABEL=casa /home ext4 defaults 0 2\n' $BIOSID $BOOTID >/t/etc/fstab
        printf 'GRUB' | dd of=/dev/vdb bs=1 seek=384 conv=notrunc 2>/dev/null
    }
    undo() { umount /t/boot /t; sync; refresh; }
    bios; undo; examine bios vdb vdb2 $BIOSID
    bios; undo; dd if=/dev/zero of=/dev/vdb bs=440 count=1 conv=notrunc 2>/dev/null; sync; refresh; examine mbr vdb vdb2 $BIOSID
    bios; fallocate -l 120M /t/boot/cheio; undo; examine bootfull vdb vdb2 $BIOSID
    ;;
esac
say "end"
sync; poweroff -f
