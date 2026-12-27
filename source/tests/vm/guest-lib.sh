# Partes comuns dos roteiros que rodam dentro das VMs de reparo, como root e com
# boot=live. Carregado com "."; quem chama define o sistema em ROOT, ESP, BOOT, VAR…
b=/bin/busybox
for tool in $($b --list); do [ -e /usr/bin/$tool ] || [ -e /usr/sbin/$tool ] || $b ln -s busybox /bin/$tool 2>/dev/null; done
export PATH=/usr/sbin:/usr/bin:/bin LC_ALL=C.UTF-8
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev; mount -t tmpfs run /run; mkdir -p /dev/pts; mount -t devpts pts /dev/pts
mount --make-rshared /
echo 1 >/proc/sys/kernel/printk
for m in /modules/*.ko; do insmod "$m"; done
UEFI=0
if [ -d /sys/firmware/efi ]; then UEFI=1; mount -t efivarfs efivarfs /sys/firmware/efi/efivars; fi
systemd-udevd --daemon 2>/dev/null
refresh() { sync; udevadm trigger --action=change --subsystem-match=block; udevadm settle --timeout=20; }
udevadm trigger --action=add --subsystem-match=block; udevadm settle --timeout=20
mkdir -p /run/live/medium /t
mkfs.ext4 -q /dev/vdc; mount -t ext4 -o ro /dev/vdc /run/live/medium
stty -F /dev/ttyS0 -opost
say() { echo "@@$*" >/dev/ttyS0; }
ROOTID=11111111-1111-4111-8111-111111111111

# mount_all: o sistema em /t, com as partições que ele tem.
mount_all() { mount -t ext4 $ROOT /t; [ -z "$BOOT" ] || mount -t ext4 $BOOT /t/boot; [ -z "$VAR" ] || mount -t ext4 $VAR /t/var; [ -z "$ESP" ] || mount -t vfat $ESP /t/boot/efi; }
umount_all() { sync; for f in /t/boot/efi /t/var /t/boot /t; do umount $f 2>/dev/null; done; refresh; }
inside() { for f in dev dev/pts proc sys; do mount --bind /$f /t/$f; done; mount -t tmpfs run /t/run; mount -t tmpfs tmp /t/tmp; [ $UEFI = 0 ] || mount --bind /sys/firmware/efi/efivars /t/sys/firmware/efi/efivars
    chroot /t "$@" >/tmp/inside 2>&1 || say "vm|setup|$* $(tail -c 300 /tmp/inside | tr '\n' ' ')"
    [ $UEFI = 0 ] || umount /t/sys/firmware/efi/efivars; for f in tmp run sys proc dev/pts dev; do umount /t/$f; done; }
# server <on|off>: o repositório dos pacotes novos, como se fosse a internet.
server() { [ $1 = off ] && { kill $http 2>/dev/null; http=; return; }; httpd -f -p 127.0.0.1:8000 -h /repo 7>&- & http=$!; usleep 200000; }
# upgrade <configurar|desempacotar|completo>: uma atualização do sistema, morta no
# meio de um script de pacote, ou que chega ao fim (com ou sem sucesso).
upgrade() {
    server on
    mount --bind /dev /t/dev; mount --bind /dev/pts /t/dev/pts; mount -t proc proc /t/proc; mount -t sysfs sys /t/sys; mount -t tmpfs run /t/run; mount -t tmpfs tmp /t/tmp
    [ $1 = completo ] || touch /t/run/teste-espera-$1
    DEBIAN_FRONTEND=noninteractive setsid chroot /t sh -c 'apt-get update && apt-get -y -o Dpkg::Options::=--force-confold dist-upgrade' >/tmp/upgrade 2>&1 </dev/null & up=$!
    if [ $1 = completo ]; then wait $up; else
        w=0; while [ ! -e /t/run/teste-esperando ] && [ $w -lt 1200 ]; do usleep 50000; w=$((w+1)); done
        [ -e /t/run/teste-esperando ] || say "vm|setup|a atualização não chegou ao ponto: $(tail -c 300 /tmp/upgrade | tr '\n' ' ')"
        for p in /proc/[0-9]*; do [ "$(readlink $p/root)" = /t ] && kill -9 ${p#/proc/}; done 2>/dev/null; wait $up 2>/dev/null
    fi
    for f in tmp run sys proc dev/pts dev; do umount /t/$f; done
    server off
}
# state <arquivo>: tudo o que o reparo pode mudar, menos os próprios backups.
state() {
    mount_all
    (cd /t; find . \( -path ./var/backups -o -path ./var/log/br-resgate -o -path ./lost+found \) -prune -o -type f -exec sh -c 'for p; do echo "$(stat -c "%a %u %g" "$p") $(md5sum <"$p") $p"; done' sh {} +; find . \( -path ./var/backups -o -path ./var/log/br-resgate \) -prune -o -type d -print | sed 's/^/pasta /') | grep -v 'grubenv\|/var/backups' | sort >$1
    umount_all
    dd if=$DISK bs=512 count=2048 2>/dev/null | md5sum >>$1; [ -z "$BIOSBOOT" ] || md5sum <$BIOSBOOT >>$1
    [ $UEFI = 0 ] || efibootmgr -v | grep -v 'BootCurrent\|Timeout' >>$1
}
same() { cmp -s $2 $3 && say "$1|same|yes" || { say "$1|same|$(diff $2 $3 | head -8 | tr '\n' ';')"; }; }
total() { n=0; for f in /sys/block/vda/vda*/stat /sys/block/vdb/vdb*/stat; do [ ! -e $f ] || n=$((n + $(awk '{print $7}' $f))); done; echo $n; }

start() { CASE=$1; id=0; sync; rm -f /tmp/in /tmp/out; mkfifo /tmp/in; before=$(total); /bin/helper </tmp/in >/tmp/out 2>/tmp/err & pid=$!; exec 7>/tmp/in; }
send() { id=$((id+1)); job=$id; printf '{"version":1,"id":%s,"type":"%s","data":{"device":"%s","uuid":"%s"%s}}\n' $id "$1" "$ROOT" "$ROOTID" "$2" >&7; }
# until <expressão> [segundos]: espera uma linha do helper. await: a resposta do último pedido.
until_() { w=0; while ! grep -qE "$1" /tmp/out && [ $w -lt $((${2:-120} * 20)) ]; do usleep 50000; w=$((w+1)); done; }
await() { until_ "\"id\":$job,.*\"type\":\"(result|error)\"" 120; }
ask() { send "$@"; await; }
# plan <reparos> [opções]: plan '"R1","R5"' ',"fallback":true'
plan() { ask plan ",\"repairs\":[$1]$2"; P=$(sed -n 's/.*"plan":"\([^"]*\)".*/\1/p' /tmp/out | tail -1); }
# question <código>: espera a pergunta. answer <opção>: responde a última.
question() { until_ "\"code\":\"$1\".*\"type\":\"question\"" 60; grep -q "\"code\":\"$1\".*\"type\":\"question\"" /tmp/out || say "vm|setup|$CASE: sem a pergunta $1: $(tail -n 2 /tmp/out | cut -c1-500 | tr '\n' ' ')"; }
answer() { id=$((id+1)); q=$(sed -n 's/.*"question":\([0-9]*\).*/\1/p' /tmp/out | tail -1); printf '{"version":1,"id":%s,"type":"answer","data":{"question":%s,"answer":"%s"}}\n' $id "${2:-$q}" "$1" >&7; until_ "\"id\":$id,"; }
execute() { send execute ",\"plan\":\"$P\""; }
undo() { ask undo ",\"backup\":\"$(sed -n 's/.*"undo":{[^}]*"name":"\([^"]*\)".*/\1/p' /tmp/out | tail -1)\""; }
finish() {
    exec 7>&-; wait $pid; code=$?; sync
    grep -vE '"type":"(progress|log)"' /tmp/out | while read -r line; do say "$CASE|answer|$line"; done
    say "$CASE|exit|$code"; say "$CASE|stderr|$(tr '\n' ' ' </tmp/err)"; say "$CASE|written|$(( $(total) - before ))"
    left="$(dmsetup ls 2>/dev/null | grep -v 'No devices'; losetup -a; grep -E 'br-resgate|vda|vdb' /proc/mounts; ls /run/udev/rules.d 2>/dev/null; ls /run/br-resgate 2>/dev/null)"
    say "$CASE|leftovers|$(echo $left)"
    refresh
}
undone() { start $1; ask diagnose; undo; finish; }
neighbours() { mount_all; say "$1|neighbours|$(cat /t/boot/efi/EFI/ubuntu/* /t/boot/efi/EFI/Microsoft/Boot/* | md5sum)"; say "$1|esp|$(ls /t/boot/efi/EFI | tr '\n' ' ')"; umount_all; }

