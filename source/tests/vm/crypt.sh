#!/usr/bin/env bash
# Testa a abertura de discos criptografados, o diagnóstico D11 a D15 e o reparo R8
# (specs.md, seções 5.4 e 6) com o helper de verdade: um Br OS mínimo instalado em LUKS
# como o Calamares deixa, estragado, reparado e iniciado com a senha digitada.
#
# Uso: source/tests/vm/crypt.sh [caminho do helper]
#
# CRYPT_DEBS é uma pasta com os pacotes cryptsetup e cryptsetup-initramfs, que este
# computador pode não ter (apt-get download cryptsetup cryptsetup-initramfs).
# GRUB_PC, como no repair.sh, para o caso em BIOS. ONLY="caso caso" roda só estes;
# KEEP_SERIAL=pasta guarda a saída de cada VM.

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
HELPER="${1:-$ROOT/dist/libexec/br-resgate-helper}"
HERE="$(dirname -- "${BASH_SOURCE[0]}")"
require qemu-system-x86_64 busybox cpio sfdisk python3 dpkg-deb cryptsetup
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"
compgen -G "${CRYPT_DEBS:?pasta com cryptsetup e cryptsetup-initramfs}/cryptsetup-initramfs_*.deb" >/dev/null || die "pacotes não encontrados em $CRYPT_DEBS"
CALAMARES=/usr/lib/x86_64-linux-gnu/calamares/modules/initramfscfg/encrypt_hook
[[ -f "$CALAMARES" ]] || die "falta o calamares, de onde vem o gancho do initramfs"

python3 "$HERE/system.py" "$WORK/system.tar" "$WORK/extra/repo" "$CRYPT_DEBS"/*.deb
if [[ -d "${GRUB_PC:-/usr}/usr/lib/grub/i386-pc" || -d /usr/lib/grub/i386-pc ]]; then
    folder="${GRUB_PC:-}/usr/lib/grub/i386-pc"
    tar -rf "$WORK/system.tar" --owner=0 --group=0 --transform "s|^|usr/lib/grub/|" -C "$(dirname "$folder")" i386-pc
fi
truncate -s 2100M "$WORK/disk.img"
sfdisk -q "$WORK/disk.img" <<'T'
label: gpt
size=64MiB, type=U
size=1500MiB, type=L
size=200MiB, type=L
size=64MiB, type=L
size=48MiB, type=L
T
truncate -s 80M "$WORK/other.img"; truncate -s 32M "$WORK/live.img"; truncate -s 2100M "$WORK/before.img"
truncate -s 64M "$WORK/usb.img"; mkfs.vfat -F 32 "$WORK/usb.img" >/dev/null
cp "$CALAMARES" "$WORK/extra/encrypt_hook"
EXTRA_FILES="$WORK/extra" build_initramfs "$HELPER" "$HERE/crypt-guest.sh" \
    "virtio_pci virtio_blk xhci_pci usb_storage sd_mod ext4 vfat nls_cp437 nls_ascii nls_iso8859-1 nls_utf8 loop dm_mod dm_snapshot dm_crypt xts algif_skcipher aesni_intel efivarfs" \
    dmsetup losetup e2fsck efibootmgr mkfs.ext4 mkfs.vfat mkswap debugfs tune2fs journalctl du blkid cryptsetup sfdisk lsinitramfs unmkinitramfs cpio zstd getopt

# caso:firmware da live:inicia depois do reparo:inicia antes dele
CASES="healthy:uefi:yes: keyscript:uefi:yes:yes uuid:uefi:yes:yes secure:secure:yes: package:uefi:yes:yes update:uefi:yes:yes key:uefi:yes:yes nokey:uefi:yes: argon2:uefi:yes:yes openboot:uefi:yes:yes hibernated:uefi:: killed:uefi:yes: bios:bios:yes:"
if [[ -n "${ONLY:-}" ]]; then
    chosen=""
    for entry in $CASES; do [[ " $ONLY " == *" ${entry%%:*} "* ]] && chosen+="$entry "; done
    CASES="$chosen"
fi
export TYPE_PASSWORD=ZEBRA7senha
jobs=()
for entry in $CASES; do
    IFS=: read -r name firmware after before <<<"$entry"
    d="$WORK/$name"
    mkdir "$d"
    cp --sparse=always "$WORK"/{disk,other,live,before,usb}.img "$d/"
    (
        trap - EXIT
        started=$SECONDS
        USB_DISK="$d/usb.img" GUEST_ARGS="case=$name" VM_TIMEOUT=${VM_LIMIT:-200} run_vm "$firmware" "$d/serial" "$d"/{disk,other,live}.img "ro:$WORK/system.tar" "$d/before.img"
        echo "$name: reparos em $((SECONDS - started)) s" >>"$WORK/times"
        vars=""
        [[ "$firmware" == bios ]] || vars="$d/serial.vars"
        for moment in ${after:+after} ${before:+before}; do
            image="$d/disk.img"; [[ "$moment" == before ]] && image="$d/before.img"
            [[ -z "$vars" ]] || cp "$vars" "$d/vars-$moment"
            BOOT_TIMEOUT=$([[ "$moment" == before ]] && echo 45 || echo 90) boot_disk "$firmware" "$d/serial-$moment" "$image" "${vars:+$d/vars-$moment}" &
        done
        wait || true
        for moment in ${after:+after} ${before:+before}; do
            echo "@@$name|$moment|$(grep -ao '@@\(started\|emergency\)|.*' "$d/serial-$moment" | head -1 | tr -d '\r' | sed 's/^@@//; s/|/,/g') $(grep -ao '@@typed|.*' "$d/serial-$moment" | sed 's/@@typed|//')" >>"$d/serial"
        done
    ) &
    jobs+=($!)
done
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
cat "$WORK"/*/serial >"$WORK/serial"
if [[ -n "${KEEP_SERIAL:-}" ]]; then
    mkdir -p "$KEEP_SERIAL"
    for entry in $CASES; do n="${entry%%:*}"; for f in "$WORK/$n"/serial*; do [[ -d "$f" || "$f" == *vars ]] || cp "$f" "$KEEP_SERIAL/$n-$(basename "$f")"; done; done
    cp "$WORK/serial" "$KEEP_SERIAL/todos"
fi
sort "$WORK/times" || true
[[ "$failed" == 0 ]] || die "uma das VMs falhou"
python3 "$HERE/crypt-check.py" "$WORK/serial" "$(wc -w <<<"$CASES")"
printf 'OK: discos abertos, diagnosticados, reparados e iniciados com a senha; nenhuma sobra\n'
