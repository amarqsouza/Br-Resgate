#!/bin/busybox sh
# Roda dentro da VM, como /init: cria sistemas com arquivos pessoais e um disco
# USB, e pede a cópia ao helper. As linhas com "@@" são lidas pelo copy.sh.
b=/bin/busybox
for tool in $($b --list); do [ -e /usr/bin/$tool ] || [ -e /usr/sbin/$tool ] || $b ln -s busybox /bin/$tool 2>/dev/null; done
export PATH=/usr/sbin:/usr/bin:/bin LC_ALL=C.UTF-8 PKEXEC_UID=1000
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev; mount -t tmpfs run /run
# Como faz o systemd: o que a sessão monta aparece no helper já aberto.
mount --make-rshared /
echo 1 >/proc/sys/kernel/printk
for m in /modules/*.ko; do insmod "$m"; done
systemd-udevd --daemon 2>/dev/null
refresh() { sync; udevadm trigger --action=change --subsystem-match=block; udevadm settle --timeout=20; }
udevadm trigger --action=add --subsystem-match=block; udevadm settle --timeout=20
n=0; while [ ! -b /dev/sda ] && [ $n -lt 100 ]; do usleep 100000; n=$((n+1)); done
mkdir -p /run/live/medium /t /u
mkfs.ext4 -q /dev/vdb; mount -t ext4 -o ro /dev/vdb /run/live/medium
stty -F /dev/ttyS0 -opost
say() { echo "@@$*" >/dev/ttyS0; }

ROOTID=11111111-1111-4111-8111-111111111111
HOMEID=22222222-2222-4222-8222-222222222222
system() {
    mkdir -p $1/etc
    printf 'NAME="Br OS"\nID=bros\nVERSION_ID="13"\nVERSION="13 (dira)"\n' >$1/etc/os-release
    echo pc-da-ana >$1/etc/hostname
    printf 'ana:x:1000:1000::/home/ana:/bin/bash\n' >$1/etc/passwd
}
personal() { # <pasta dos usuários>
    h=$1/ana; mkdir -p "$h/Documentos/sub" "$h/Área de Trabalho" $h/Vídeos $h/.config/app $h/.cache/x $h/.local/share/Trash/files $h/.var/app/org.x/cache $h/.var/app/org.x/data $1/rui/Música
    echo um >"$h/Documentos/café.txt"; echo dois >"$h/Documentos/sub/# ;nota"; echo tres >"$h/Área de Trabalho/x"
    echo A >$h/Documentos/Igual.txt; echo B >$h/Documentos/igual.TXT
    echo dp >"$h/Documentos/a:b.txt"; echo cu >"$h/Documentos/a[1]*b"; echo nao-excluir >$h/Documentos/a1xb
    printf nl >"$h/Documentos/linha
nova"; echo inv >"$h/Documentos/$(printf 'inv\351lido')"
    echo solto >$h/solto.txt; echo '#' >"$h/#comeca"; echo naoescolhido >$h/Vídeos/v
    echo conf >$h/.config/app/conf; echo c >$h/.cache/x/c; echo l >$h/.local/share/Trash/files/l; echo c >$h/.var/app/org.x/cache/c; echo d >$h/.var/app/org.x/data/d
    ln -s café.txt $h/Documentos/atalho; ln -s /etc $h/Documentos/fora
    echo som >$1/rui/Música/m; chmod 640 $h/solto.txt
    dd if=/dev/urandom of=$h/Documentos/grande bs=1M count=${BIG:-5} 2>/dev/null
    chown -R 1000:1000 $h; chown -R 1001:1001 $1/rui
}
fresh() {
    mkfs.ext4 -q -F -b 4096 -U $ROOTID /dev/vda1; mount -t ext4 /dev/vda1 /t; system /t; mkdir /t/home
    [ -n "$1" ] || personal /t/home
    printf 'UUID=%s / ext4 defaults 0 1\n' $ROOTID >/t/etc/fstab
}
# Origem mantida, disco USB formatado de novo. O arquivo antigo tem de continuar lá.
usb() { # <formato> <dispositivo> <opções do mkfs>
    f=$1; UD=$2; shift 2; mkfs.$f "$@" $UD >/dev/null 2>&1 || say "vm|setup|mkfs.$f"
    refresh; UF=$f; [ $f = ntfs ] && UF=ntfs3
    mount -t $UF $UD /u || say "vm|setup|mount $f"
    echo antigo >/u/antigo; umount /u; refresh; UU=$(lsblk -dno UUID $UD)
}
sectors() { awk '{print $7}' /sys/block/vda/stat; }
start() { CASE=$1; SRC=${2:-/dev/vda1}; SU=${3:-$ROOTID}; id=0; sync; before=$(sectors)
    rm -f /tmp/in /tmp/out; mkfifo /tmp/in; /bin/helper </tmp/in >/tmp/out 2>/tmp/err & pid=$!; exec 7>/tmp/in; }
send() { id=$((id+1)); printf '{"version":1,"id":%s,"type":"%s","data":{%s}}\n' $id "$1" "$2" >&7; }
await() { w=0; while ! grep -qE "\"id\":$id,.*\"type\":\"(result|error)\"" /tmp/out && [ $w -lt 800 ]; do usleep 50000; w=$((w+1)); done; }
S='"selection":[{"home":"ana","folders":["Documentos","Área de Trabalho"],"looseFiles":true},{"home":"rui","folders":["Música"],"looseFiles":false}]'
folders() { send folders "\"device\":\"$SRC\",\"uuid\":\"$SU\""; await; }
plan() { send plan "\"repair\":\"R7\",\"device\":\"$SRC\",\"uuid\":\"$SU\",\"destination\":\"$UD\",\"destinationUuid\":\"$UU\",\"hidden\":${1:-false},\"caches\":${2:-false},$S"; await
    P=$(sed -n 's/.*"plan":"\([^"]*\)".*/\1/p' /tmp/out | tail -1); }
execute() { send execute "\"plan\":\"$P\""; }
copying() { w=0; while ! grep -qE "\"done\":[1-9][0-9]{6}" /tmp/out && [ $w -lt 4000 ]; do usleep 5000; w=$((w+1)); done; }
finish() {
    exec 7>&-; wait $pid; code=$?; sync
    grep -vE '"type":"(progress|log)"' /tmp/out | while read -r line; do say "$CASE|answer|$line"; done
    say "$CASE|exit|$code"; say "$CASE|stderr|$(tr '\n' ' ' </tmp/err)"
    say "$CASE|progress|$(grep -oE '"done":[0-9]+' /tmp/out | sort -u | wc -l)"
    say "$CASE|kernel|$(dmesg -c | grep -iE "fat|error|sd[a-z]" | tail -8 | tr "\n" ";")"
    say "$CASE|written|$(( $(sectors) - before ))"
    left="$(dmsetup ls 2>/dev/null | grep -v 'No devices'; losetup -a; grep br-resgate /proc/mounts; ls /run/udev/rules.d 2>/dev/null; [ ! -e /sys/block/sda ] || grep -h 1 /sys/block/sda/bdi/strict_limit)"
    say "$CASE|leftovers|$(echo $left)"
}
manifest() { # <nome> <pasta>
    [ -d "$2" ] && (cd "$2" && find . \( -type f -o -type l \) -exec sh -c 'for p; do if [ -L "$p" ]; then s="-> $(readlink "$p")"; else s=$(md5sum <"$p" | cut -c1-32); fi; printf "@@%s|%s|%s %s %s\n" "'"$CASE"'" "'"$1"'" "$(stat -c %u:%a "$p")" "$s" "$(printf %s "$p" | tr "\n" "^" | tr "\351" "~")"; done' sh {} + >/dev/ttyS0)
}
look() { mount -t $UF -o ro $UD /u && { manifest destination /u; umount /u; } || say "$CASE|look|failed"; }
common() { start $1; folders; plan $2 $3; execute; await; finish; look; }

case " $(cat /proc/cmdline) " in
*" group=1 "*)
    fresh; truncate -s 5G /t/home/ana/Documentos/filme; CASE=vfat; manifest source /t/home; umount /t
    usb vfat /dev/sda1 -F 32 -n PEN; common vfat
    # Uma segunda cópia no mesmo dia não se mistura com a primeira. Disco inteiro, sem partição.
    common again
    dd if=/dev/zero of=/dev/sda bs=1M count=2 2>/dev/null; n=0; while [ -e /sys/block/sda/sda1 ] && [ $n -lt 50 ]; do blockdev --rereadpt /dev/sda 2>/dev/null; usleep 100000; n=$((n+1)); done; refresh; usb vfat /dev/sda -I -F 32; common whole
    ;;
*" group=2 "*)
    fresh; CASE=exfat; manifest source /t/home; umount /t; usb exfat /dev/sda1; common exfat true false
    ;;
*" group=3 "*)
    fresh; CASE=ntfs; manifest source /t/home; umount /t; usb ntfs /dev/sda1 -Q -F; common ntfs
    # Disco tirado do Windows sem "remover com segurança".
    # Sem opções, o ntfsfix marca o disco para verificação no Windows.
    ntfsfix /dev/sda1 >/dev/null 2>&1; refresh
    common dirty
    ;;
*" group=4 "*)
    # /home em outra partição, destino ext4, cancelada no meio e continuada.
    BIG=100; fresh nohome; mkfs.ext4 -q -F -U $HOMEID /dev/vda2; mount -t ext4 /dev/vda2 /t/home; personal /t/home
    printf 'UUID=%s /home ext4 defaults 0 2\n' $HOMEID >>/t/etc/fstab; CASE=ext4; manifest source /t/home; umount /t/home /t
    usb ext4 /dev/sda1 -q -F
    start cancel; folders; plan true true; execute; copying
    t0=$(cut -d. -f1 /proc/uptime); id=$((id+1)); printf '{"version":1,"id":%s,"type":"cancel"}\n' $id >&7; id=$((id-1)); await
    say "cancel|seconds|$(( $(cut -d. -f1 /proc/uptime) - t0 ))"; finish
    common ext4 true true
    ;;
*" group=5 "*)
    fresh; umount /t
    # Outro sistema no disco externo: nunca é oferecido, nem aceito.
    usb ext4 /dev/sda1 -q -F; mount -t ext4 /dev/sda1 /u; system /u; umount /u; refresh; common foreign
    usb vfat /dev/sda1 -F 32; start usbmounted; folders; mkdir -p /media/x; mount -t vfat /dev/sda1 /media/x; plan; finish; umount /media/x
    start sourcemounted; folders; mount -t ext4 -o ro,noload /dev/vda1 /media/x; folders; plan; finish; umount /media/x
    # O mesmo plano duas vezes, e um disco trocado depois do plano.
    start swapped; plan; OLD=$P; usb vfat /dev/sda1 -F 32; execute; await; plan; P=inventado; execute; await; finish
    # Pedidos inválidos: o próprio disco do sistema, e um caminho no lugar de um nome.
    start hostile; UK=$UD; UU0=$UU; UD=/dev/vda2; mkfs.vfat /dev/vda2 >/dev/null; refresh; UU=$(lsblk -no UUID /dev/vda2); before=$(sectors); plan; UD=$UK; UU=$UU0
    S0="$S"; S='"selection":[{"home":"../etc","folders":["."],"looseFiles":true}]'; plan; S='"selection":[{"home":"ana","folders":["../rui","Documentos/sub",".."],"looseFiles":false}]'; plan; S="$S0"; finish
    ;;
*" group=9 "*)
    # Cópia inacabada, com um arquivo de tamanho e data certos e conteúdo errado, e um temporário esquecido.
    fresh; CASE=verify; manifest source /t/home; usb vfat /dev/sda1 -F 32
    unfinished() {
        mount -t vfat /dev/sda1 /u; r="/u/Resgate pc-da-ana $(date +%F)"; mkdir -p "$r/ana/Documentos" "$r/.br-resgate-temp"; echo $ROOTID >"$r/.br-resgate-copy"
        echo NAO-excluir | tr 'a-z' 'X' >"$r/ana/Documentos/a1xb"; touch -r /t/home/ana/Documentos/a1xb "$r/ana/Documentos/a1xb"
        dd if=/dev/zero of="$r/.br-resgate-temp/.grande.x" bs=1000 count=200 2>/dev/null; umount /u; }
    unfinished; umount /t; refresh; common verify
    # O mesmo, com a tabela do FAT danificada no arquivo temporário.
    mount -t ext4 -o ro,noload /dev/vda1 /t; usb vfat /dev/sda1 -F 32; unfinished; umount /t
    dd if=/dev/zero of=/dev/sda1 bs=4 seek=$((4096+40)) count=20 conv=notrunc 2>/dev/null; refresh; common damaged
    ;;
*" group=6 "*)
    # Sem espaço, e arquivo ilegível no disco de origem.
    BIG=2; fresh; truncate -s 5G /t/home/ana/Documentos/filme; umount /t; usb exfat /dev/sda1; start nospace; plan; finish
    fresh; h=/t/home/ana/Documentos/ruim; i=0; while [ $i -lt 20 ]; do dd if=/dev/urandom of=$h bs=4096 count=1 seek=$((i*3)) conv=notrunc 2>/dev/null; sync; i=$((i+1)); done; umount /t
    leaf=$(debugfs -R 'ex /home/ana/Documentos/ruim' /dev/vda1 2>/dev/null | awk '$1=="0/"{print $(NF-1)}'); say "badfile|leaf|$leaf"
    [ -n "$leaf" ] && dd if=/dev/zero of=/dev/vda1 bs=4096 seek=$leaf count=1 conv=notrunc 2>/dev/null; refresh
    common badfile
    ;;
*" group=8 "*)
    # Disco externo desconectado no meio.
    BIG=80; fresh; umount /t; usb vfat /dev/sda1 -F 32
    start unplug; plan; execute; copying; echo 1 >/sys/block/sda/device/delete; await; finish
    # Ligado de novo, com um arquivo de tamanho e data certos, mas conteúdo perdido.
    port=$(basename /sys/bus/usb/drivers/usb-storage/*:*); echo $port >/sys/bus/usb/drivers/usb-storage/unbind; echo $port >/sys/bus/usb/drivers/usb-storage/bind
    n=0; while ! ls /dev/sd?1 >/dev/null 2>&1 && [ $n -lt 100 ]; do usleep 100000; n=$((n+1)); done; refresh; UD=$(ls /dev/sd?1)
    mount -t ext4 -o ro,noload /dev/vda1 /t; mount -t vfat $UD /u; d="$(echo /u/Resgate*)/ana/Documentos"; mkdir -p "$d/sub"
    echo XXXX >"$d/a1xb"; cp /t/home/ana/Documentos/a1xb /tmp/a1xb; tr 'a-z' 'X' </tmp/a1xb >"$d/a1xb"; touch -r /t/home/ana/Documentos/a1xb "$d/a1xb"
    CASE=replug; manifest source /t/home; umount /u /t; refresh; common replug
    ;;
*" group=7 "*)
    # Btrfs com subvolumes: sem reparos, mas os arquivos podem ser copiados.
    mkfs.btrfs -q -f -U $ROOTID /dev/vda1; mount -t btrfs /dev/vda1 /t; btrfs -q subvolume create /t/@; btrfs -q subvolume create /t/@home
    system /t/@; printf 'UUID=%s / btrfs subvol=@ 0 0\nUUID=%s /home btrfs subvol=@home 0 0\n' $ROOTID $ROOTID >/t/@/etc/fstab
    personal /t/@home; CASE=btrfs; manifest source /t/@home; umount /t; usb exfat /dev/sda1; common btrfs
    ;;
esac
say "end"
sync; poweroff -f
