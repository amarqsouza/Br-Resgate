#!/usr/bin/env bash
# Testa os reparos R1 a R4 e a execução em sequência (specs.md, seção 6) com o
# helper de verdade, em um Br OS mínimo feito com os pacotes deste computador
# (system.py): atualização interrompida de verdade, disco cheio, fstab errado,
# sistema de arquivos danificado, perguntas, e o sistema iniciado depois.
#
# Uso: source/tests/vm/sequence.sh [caminho do helper]
#
# ONLY="caso caso" roda só estes; KEEP_SERIAL=pasta guarda a saída de cada VM.

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
HELPER="${1:-$ROOT/dist/libexec/br-resgate-helper}"
require qemu-system-x86_64 busybox cpio sfdisk python3 dpkg-deb
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"
HERE="$(dirname -- "${BASH_SOURCE[0]}")"

python3 "$HERE/system.py" "$WORK/system.tar" "$WORK/extra/repo"
truncate -s 2100M "$WORK/disk.img"
sfdisk -q "$WORK/disk.img" <<'T'
label: gpt
size=64MiB, type=U
size=1500MiB, type=L
size=200MiB, type=L
size=64MiB, type=L
size=32MiB, type=S
size=64MiB, type=L
T
truncate -s 80M "$WORK/other.img"; truncate -s 32M "$WORK/live.img"; truncate -s 2100M "$WORK/before.img"
EXTRA_FILES="$WORK/extra" build_initramfs "$HELPER" "$HERE/sequence-guest.sh" \
    "virtio_pci virtio_blk ext4 vfat nls_cp437 nls_ascii nls_iso8859-1 nls_utf8 loop dm_mod dm_snapshot efivarfs" \
    dmsetup losetup e2fsck efibootmgr mkfs.ext4 mkfs.vfat mkswap debugfs tune2fs journalctl du blkid

# caso:firmware da live:inicia depois do reparo:inicia antes dele
CASES="interrupted:uefi:yes:yes unpack:uefi:yes: bootfull:uefi:yes:yes fstab:uefi:yes:yes fstabpair:uefi:: choose:uefi:yes: disk:uefi:: everything:uefi:yes:yes questions:uefi:: packages:uefi:yes: killed:uefi:yes: biossession:bios:yes: space:uefi:: password:uefi:: hibernated:uefi:yes: forced:uefi:yes:"
if [[ -n "${ONLY:-}" ]]; then
    chosen=""
    for entry in $CASES; do [[ " $ONLY " == *" ${entry%%:*} "* ]] && chosen+="$entry "; done
    CASES="$chosen"
fi
jobs=()
for entry in $CASES; do
    IFS=: read -r name firmware after before <<<"$entry"
    d="$WORK/$name"
    mkdir "$d"
    cp --sparse=always "$WORK"/{disk,other,live,before}.img "$d/"
    (
        trap - EXIT
        started=$SECONDS
        DISK_SERIAL=SERIESECRETA77 GUEST_ARGS="case=$name" VM_TIMEOUT=${VM_LIMIT:-200} run_vm "$firmware" "$d/serial" "$d"/{disk,other,live}.img "ro:$WORK/system.tar" "$d/before.img"
        echo "$name: reparos em $((SECONDS - started)) s" >>"$WORK/times"
        vars=""
        [[ "$firmware" == uefi ]] && vars="$d/serial.vars"
        for moment in ${after:+after} ${before:+before}; do
            image="$d/disk.img"; [[ "$moment" == before ]] && image="$d/before.img"
            # Antes do reparo, o esperado em alguns casos é não iniciar: não espera tanto.
            BOOT_TIMEOUT=$([[ "$moment" == before ]] && echo 25 || echo 60) boot_disk uefi "$d/serial-$moment" "$image" "$vars" || true
            echo "@@$name|$moment|$(grep -ao '@@\(started\|emergency\)|.*' "$d/serial-$moment" | head -1 | tr -d '\r' | sed 's/^@@//; s/|/,/g')" >>"$d/serial"
        done
    ) &
    jobs+=($!)
done
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
cat "$WORK"/*/serial >"$WORK/serial"
if [[ -n "${KEEP_SERIAL:-}" ]]; then
    mkdir -p "$KEEP_SERIAL"
    for entry in $CASES; do n="${entry%%:*}"; for f in "$WORK/$n"/serial*; do [[ "$f" == *vars ]] || cp "$f" "$KEEP_SERIAL/$n-$(basename "$f")"; done; done
fi
sort "$WORK/times" || true
[[ "$failed" == 0 ]] || die "uma das VMs falhou"
[[ -z "${KEEP_SERIAL:-}" ]] || cp "$WORK/serial" "$KEEP_SERIAL/todos"
python3 "$HERE/sequence-check.py" "$WORK/serial" "$(wc -w <<<"$CASES")"
printf 'OK: R1 a R4, sequência, perguntas e desfazer; sistemas iniciados e nenhuma sobra\n'
