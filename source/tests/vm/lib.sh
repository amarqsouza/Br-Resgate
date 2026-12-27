# Partes comuns dos testes em VM. Carregado com "source"; não roda sozinho.
#
# A VM usa o kernel deste computador, com boot=live, discos virtuais e nenhum
# disco real. Não precisa de root nem de ISO.

export PATH="$PATH:/usr/sbin:/sbin"
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)"
KERNEL="/boot/vmlinuz-$(uname -r)"
OVMF=/usr/share/OVMF

die() { printf '%s: %s\n' "$(basename -- "$0")" "$*" >&2; exit 1; }

require() {
    local tool
    for tool in "$@"; do command -v "$tool" >/dev/null || die "ferramenta ausente: $tool"; done
}

WORK="$(mktemp -d)"
trap 'rm -rf -- "$WORK"' EXIT
I="$WORK/initramfs"

# build_initramfs <helper> <init> <módulos> [programa...]
# Busybox, udev (de onde o lsblk lê os sistemas de arquivos), o helper, os
# programas pedidos, nos mesmos caminhos, e as bibliotecas deles.
build_initramfs() {
    local helper="$1" init="$2" modules="$3" binary library module kind path name n=10
    shift 3
    mkdir -p "$I"/{bin,usr/bin,usr/sbin,proc,sys,dev,run,tmp,etc,modules} "$I/usr/lib/udev/rules.d" "$I/usr/lib/locale"
    cp "$(command -v busybox)" "$I/bin/busybox"
    cp "$helper" "$I/bin/helper"
    ln -s ../bin/udevadm "$I/usr/bin/systemd-udevd"
    for binary in lsblk udevadm "$@"; do
        path="$(command -v "$binary")" || die "ferramenta ausente: $binary"
        [[ "$path" == /usr/* ]] || path="/usr$path"
        cp -L "$path" "$I$path"
    done
    cp /usr/lib/udev/rules.d/{50-udev-default,60-block,60-persistent-storage}.rules /usr/lib/udev/rules.d/*dm*.rules "$I/usr/lib/udev/rules.d/"
    cp /etc/passwd /etc/group "$I/etc/"
    [[ -f /etc/mke2fs.conf ]] && cp /etc/mke2fs.conf "$I/etc/"
    cp -r /usr/lib/locale/C.utf8 "$I/usr/lib/locale/"
    for binary in "$I"/bin/* "$I"/usr/bin/* "$I"/usr/sbin/*; do
        # Um executável estático ou um script não tem bibliotecas a copiar.
        { ldd "$binary" 2>/dev/null || true; } | { grep -oE '/[^ ]+' || true; } | sort -u | while read -r library; do
            mkdir -p "$I$(dirname "$library")"
            [[ -e "$I$library" ]] || cp -L "$library" "$I$library"
        done
    done
    for module in $modules; do
        while read -r kind path _; do
            [[ "$kind" == insmod ]] || continue
            name="$(basename "$path")"; name="${name%%.ko*}"
            compgen -G "$I/modules/*-$name.ko" >/dev/null && continue
            case "$path" in
                *.xz) xz -dc "$path" ;;
                *.zst) zstd -dqc "$path" ;;
                *) cat "$path" ;;
            esac >"$I/modules/$n-$name.ko"
            n=$((n + 1))
        done < <(modprobe --show-depends "$module")
    done
    cp "$init" "$I/init"
    chmod 755 "$I/init"
    cp "$(dirname -- "${BASH_SOURCE[0]}")/guest-lib.sh" "$I/"
    # EXTRA_FILES, se definida, é uma pasta cujo conteúdo vai para a raiz da live.
    [[ -z "${EXTRA_FILES:-}" ]] || cp -r "$EXTRA_FILES"/. "$I/"
    (cd "$I" && find . | cpio -o -H newc --quiet) >"$WORK/initrd"
}

# signed_usb <pasta> <linha do kernel>: o conteúdo de um pendrive que inicia com o
# Secure Boot. O QEMU mostra a pasta como um disco FAT.
signed_usb() {
    mkdir -p "$1/EFI/BOOT" "$1/EFI/debian"
    cp /usr/lib/shim/shimx64.efi.signed "$1/EFI/BOOT/BOOTX64.EFI"
    cp /usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed "$1/EFI/BOOT/grubx64.efi"
    printf 'set timeout=0\nlinux /vmlinuz %s\ninitrd /initrd\nboot\n' "$2" >"$1/EFI/debian/grub.cfg"
    cp "$KERNEL" "$1/vmlinuz"
    cp "$WORK/initrd" "$1/initrd"
}

# run_vm <bios|uefi|secure> <saída serial> <disco...>: os discos viram /dev/vda, vdb...
# "ro:arquivo" é um disco só de leitura, que várias VMs podem usar ao mesmo tempo.
# USB_DISK, se definida, vira um disco USB (/dev/sda), a no máximo USB_SPEED bytes/s.
# GUEST_ARGS, se definida, vai para a linha de comando do kernel. DISK_SERIAL, se
# definida, é o número de série do primeiro disco.
run_vm() {
    local firmware="$1" serial="$2" disk arguments=()
    shift 2
    if [[ "$firmware" == secure ]]; then
        # Com as chaves da Microsoft. Só um kernel assinado inicia, então a live vem de um
        # pendrive como o de verdade, e não do QEMU: shim, GRUB assinado e kernel.
        cp "$OVMF/OVMF_VARS_4M.ms.fd" "$serial.vars"
        arguments=(-machine q35,smm=on -global driver=cfi.pflash01,property=secure,value=on
            -drive "file=fat:$serial.usb,format=raw,if=none,id=pendrive,readonly=on" -device virtio-blk-pci,drive=pendrive,bootindex=0,addr=0x1e
            -drive "if=pflash,format=raw,readonly=on,file=$OVMF/OVMF_CODE_4M.secboot.fd"
            -drive "if=pflash,format=raw,file=$serial.vars")
    elif [[ "$firmware" == uefi ]]; then
        cp "$OVMF/OVMF_VARS_4M.fd" "$serial.vars"
        arguments=(-machine q35
            -drive "if=pflash,format=raw,readonly=on,file=$OVMF/OVMF_CODE_4M.fd"
            -drive "if=pflash,format=raw,file=$serial.vars")
    fi
    for disk in "$@"; do
        case "$disk" in
            ro:*) arguments+=(-drive "file=${disk#ro:},format=raw,if=virtio,readonly=on") ;;
            *)
                if [[ -n "${DISK_SERIAL:-}" && "$disk" == "$1" ]]; then
                    arguments+=(-drive "file=$disk,format=raw,if=none,id=first,cache=unsafe,discard=unmap,detect-zeroes=unmap" -device "virtio-blk-pci,drive=first,serial=$DISK_SERIAL")
                else
                    arguments+=(-drive "file=$disk,format=raw,if=virtio,cache=unsafe,discard=unmap,detect-zeroes=unmap")
                fi ;;
        esac
    done
    if [[ -n "${USB_DISK:-}" ]]; then
        arguments+=(-device qemu-xhci -device usb-storage,drive=usb
            -drive "file=$USB_DISK,format=raw,if=none,id=usb,cache=unsafe,throttling.bps-write=${USB_SPEED:-0}")
    fi
    local line="boot=live console=ttyS0 quiet panic=-1 ${GUEST_ARGS:-}"
    if [[ "$firmware" == secure ]]; then
        signed_usb "$serial.usb" "$line"
    else
        arguments+=(-kernel "$KERNEL" -initrd "$WORK/initrd" -append "$line")
    fi
    timeout "${VM_TIMEOUT:-90}" qemu-system-x86_64 "${arguments[@]}" -accel kvm -accel tcg -m 1536 -nographic -no-reboot -nic none \
        </dev/null >"$serial" 2>&1 || { tail -40 "$serial"; die "a VM não terminou"; }
}

# build_target <arquivo.tar>: um sistema instalado mínimo, com o GRUB, o shim e o
# kernel deste computador, que ao iniciar só escreve "@@started" na serial.
# GRUB_PC aponta para uma pasta com o conteúdo do pacote grub-pc-bin, se ele não
# estiver instalado (apt-get download grub-pc-bin; dpkg-deb -x ...).
build_target() {
    local t="$WORK/target" m="$WORK/mini" version binary path library module kind
    version="$(uname -r)"
    mkdir -p "$t"/usr/{bin,sbin,lib,lib64,share} "$t"/{etc/default,boot/grub,boot/efi,home/ana,proc,sys,dev,run,tmp,root} "$t"/var/{lib/dpkg/updates,backups,tmp,log}
    for path in bin sbin lib lib64; do ln -s "usr/$path" "$t/$path"; done
    for binary in bash sh sed grep mawk cat chmod chown cp cut dirname basename mktemp mv rm sort tr uname readlink realpath stat ls mkdir rmdir touch \
        head tail tee date find id wc uniq paste sync true test expr printf echo which sleep logger umount mount blkid findmnt lsblk udevadm dmsetup blockdev gettext \
        grub-install grub-mkconfig grub-probe grub-mkrelpath grub-mkimage grub-script-check grub-editenv grub-file update-grub os-prober linux-boot-prober grub-mount; do
        path="$(PATH=/usr/sbin:/usr/bin:/sbin:/bin type -P "$binary")" || die "ferramenta ausente: $binary"
        [[ "$path" == /usr/* ]] || path="/usr$path"
        cp -L "$path" "$t$path"
    done
    ln -sf mawk "$t/usr/bin/awk"
    cp -r /etc/grub.d "$t/etc/"
    for path in /usr/lib/grub /usr/lib/shim /usr/lib/os-probes /usr/lib/os-prober /usr/lib/linux-boot-probes /usr/share/os-prober /usr/share/grub; do
        [[ -e "$path" ]] && cp -r "$path" "$t$path"
    done
    [[ -d "$t/usr/lib/grub/i386-pc" ]] || cp -r "${GRUB_PC:?pasta com o grub-pc-bin}/usr/lib/grub/i386-pc" "$t/usr/lib/grub/"
    { find "$t/usr/bin" "$t/usr/sbin" "$t/usr/lib/os-prober" -type f -exec ldd {} + 2>/dev/null || true; } | grep -oE '/[^ ]+' | grep -E '^/(usr/)?lib' | sort -u | while read -r library; do
        case "$library" in /usr/*) path="$library" ;; *) path="/usr$library" ;; esac
        [[ -f "$library" ]] || continue
        mkdir -p "$t$(dirname "$path")"; cp -L "$library" "$t$path"
    done
    # "Br OS" e o menu em português, como no sistema de verdade.
    printf 'NAME="Br OS"\nID=bros\nVERSION_ID="13"\nVERSION="13 (dira)"\nPRETTY_NAME="Br OS 13"\n' >"$t/etc/os-release"
    printf 'GRUB_DEFAULT=0\nGRUB_TIMEOUT=1\nGRUB_DISTRIBUTOR='"'Br OS'"'\nGRUB_CMDLINE_LINUX_DEFAULT="quiet"\nGRUB_CMDLINE_LINUX="console=ttyS0 panic=-1"\nGRUB_DISABLE_OS_PROBER=true\nGRUB_TERMINAL=console\n' >"$t/etc/default/grub"
    printf 'LANG=pt_BR.UTF-8\n' >"$t/etc/default/locale"
    printf 'root:x:0:0::/root:/bin/bash\nana:x:1000:1000::/home/ana:/bin/bash\n' >"$t/etc/passwd"
    printf 'Package: a\nStatus: install ok installed\n' >"$t/var/lib/dpkg/status"
    echo pessoal >"$t/home/ana/arquivo"
    cp "$KERNEL" "$t/boot/vmlinuz-$version"
    cp "/boot/config-$version" "$t/boot/"

    mkdir -p "$m"/{bin,proc,sys,dev,root,modules}
    cp "$(command -v busybox)" "$m/bin/busybox"
    { ldd "$m/bin/busybox" 2>/dev/null || true; } | grep -oE '/[^ ]+' | while read -r library; do mkdir -p "$m$(dirname "$library")"; cp -L "$library" "$m$library"; done
    cp "$I"/modules/* "$m/modules/"
    cat >"$m/init" <<'T'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
for m in /modules/*.ko; do insmod "$m" 2>/dev/null; done
firmware=bios
if [ -d /sys/firmware/efi ]; then
    firmware=uefi; mount -t efivarfs e /sys/firmware/efi/efivars
    [ "$(tail -c1 /sys/firmware/efi/efivars/SecureBoot-* | od -An -tu1 | tr -d ' ')" = 1 ] && firmware=secure
fi
for word in $(cat /proc/cmdline); do case "$word" in root=UUID=*) uuid="${word#root=UUID=}" ;; esac; done
n=0; while ! device="$(findfs UUID=$uuid)" && [ $n -lt 50 ]; do usleep 100000; n=$((n+1)); done
mount -t ext4 -o ro "$device" /root
echo "@@started|$firmware|$uuid|$(. /root/etc/os-release; echo $NAME)" >/dev/ttyS0
sync; poweroff -f
T
    chmod 755 "$m/init"
    (cd "$m" && find . | cpio -o -H newc --quiet) >"$t/boot/initrd.img-$version"
    tar -C "$t" --owner=0 --group=0 --numeric-owner -cf "$1" .
}

# boot_disk <bios|uefi|secure> <saída serial> <disco> [variáveis UEFI]: inicia o
# computador pelo próprio firmware, sem kernel de fora. Falso se não iniciar.
boot_disk() {
    local firmware="$1" serial="$2" disk="$3" vars="${4:-}" arguments=()
    if [[ "$firmware" != bios ]]; then
        if [[ -z "$vars" ]]; then
            vars="$serial.bootvars"
            if [[ "$firmware" == secure ]]; then cp "$OVMF/OVMF_VARS_4M.ms.fd" "$vars"; else cp "$OVMF/OVMF_VARS_4M.fd" "$vars"; fi
        fi
        local code=OVMF_CODE_4M.fd
        arguments=(-machine q35)
        if [[ "$firmware" == secure ]]; then
            code=OVMF_CODE_4M.secboot.fd
            arguments=(-machine q35,smm=on -global driver=cfi.pflash01,property=secure,value=on)
        fi
        arguments+=(-drive "if=pflash,format=raw,readonly=on,file=$OVMF/$code" -drive "if=pflash,format=raw,file=$vars")
    fi
    # TYPE_PASSWORD, se definida, é digitada cada vez que o sistema pede a senha do disco.
    local typist=()
    [[ -z "${TYPE_PASSWORD:-}" ]] || typist=(python3 "$(dirname -- "${BASH_SOURCE[0]}")/type-password.py" "$TYPE_PASSWORD")
    "${typist[@]}" timeout "${BOOT_TIMEOUT:-60}" qemu-system-x86_64 "${arguments[@]}" -accel kvm -accel tcg -m 1024 -nographic -no-reboot -nic none \
        -drive "file=$disk,format=raw,if=virtio,cache=unsafe" </dev/null >"$serial" 2>&1 || true
    grep -aq "@@started|$firmware|" "$serial"
}
