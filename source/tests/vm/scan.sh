#!/usr/bin/env bash
# Testa o br-resgate-helper de verdade, como root e com boot=live, numa VM com
# discos virtuais. Não precisa de root nem de ISO, e nunca usa discos reais.
#
# Uso: source/tests/vm/scan.sh bios|uefi [caminho do helper]
#
# Confere a resposta do scan, a exclusão do pendrive da live e que nenhum byte
# do disco examinado muda (specs.md, seções 11.1 e 12).

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

FIRMWARE="${1:-bios}"
HELPER="${2:-$ROOT/dist/libexec/br-resgate-helper}"
[[ "$FIRMWARE" == bios || "$FIRMWARE" == uefi ]] || die "use bios ou uefi"
require qemu-system-x86_64 busybox cpio sfdisk mkfs.ext4 mkfs.vfat mkswap cryptsetup mkfs.btrfs python3
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"

# ---- discos: um sistema com ESP, ext4, LUKS e swap; e o "pendrive da live"
part() { truncate -s "$2" "$WORK/$1"; chmod 600 "$WORK/$1"; }
part esp 40M; mkfs.vfat -F 32 "$WORK/esp" >/dev/null
part root 32M; mkfs.ext4 -q -L "Raiz São" "$WORK/root"
part luks 16M; printf senha-de-teste | cryptsetup luksFormat --batch-mode --type luks1 --pbkdf-force-iterations 1000 "$WORK/luks" -
part swap 16M; mkswap "$WORK/swap" >/dev/null
# T11: raiz em Btrfs e em LVM, que a v1.0 só identifica.
mkdir -p "$WORK/other/@"/{etc,usr,home,var/lib/dpkg}
printf 'NAME="Br OS"\nID=bros\nVERSION_ID="13"\n' >"$WORK/other/@/etc/os-release"; : >"$WORK/other/@/var/lib/dpkg/status"
part btrfs 112M; mkfs.btrfs -q --rootdir "$WORK/other" --subvol rw:@ "$WORK/btrfs"
part lvm 8M
python3 - "$WORK/lvm" <<'T'
# O rótulo de um volume físico do LVM, como o pvcreate escreve (sem precisar de root).
import struct, sys, zlib
body = struct.pack("<I8s", 32, b"LVM2 001") + b"0123456789abcdefghijklmnopqrstuv"
body = body.ljust(512 - 20, b"\0")
crc = zlib.crc32(body, 0xF597A6CF ^ 0xFFFFFFFF) ^ 0xFFFFFFFF
with open(sys.argv[1], "r+b") as disk:
    disk.seek(512)
    disk.write(b"LABELONE" + struct.pack("<QI", 1, crc) + body)
T
truncate -s 260M "$WORK/disk"
sfdisk -q "$WORK/disk" <<'T'
label: gpt
start=2048, size=40MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B
size=32MiB, type=L
size=16MiB, type=L
size=16MiB, type=S
size=112MiB, type=L
size=8MiB, type=V
T
offset=1
for item in esp:40 root:32 luks:16 swap:16 btrfs:112 lvm:8; do
    dd if="$WORK/${item%:*}" of="$WORK/disk" bs=1M seek="$offset" conv=notrunc,sparse status=none
    offset=$((offset + ${item#*:}))
done
truncate -s 32M "$WORK/live"; mkfs.ext4 -q -L live "$WORK/live"

cat >"$WORK/init" <<'T'
#!/bin/busybox sh
b=/bin/busybox
$b mount -t proc proc /proc; $b mount -t sysfs sys /sys; $b mount -t devtmpfs dev /dev
for m in /modules/*.ko; do $b insmod "$m"; done
/usr/bin/systemd-udevd --daemon 2>/dev/null
/usr/bin/udevadm trigger --action=add --subsystem-match=block; /usr/bin/udevadm settle --timeout=20
$b mkdir -p /run/live/medium
$b mount -t ext4 -o ro,noload /dev/vdb /run/live/medium
{ echo '{"version":1,"id":1,"type":"scan"}'; echo '{"version":1,"id":2,"type":"answer"}'; $b sleep 2; } | /bin/helper >/out 2>/err
echo "EXIT=$?" >>/out
$b stty -F /dev/ttyS0 -opost
$b grep -v '"type":"log"' /out | $b sed 's/^/@@/' >/dev/ttyS0
$b sed 's/^/##/' /err >/dev/ttyS0
$b sync; $b poweroff -f
T
build_initramfs "$HELPER" "$WORK/init" "virtio_pci virtio_blk ext4 btrfs loop dm_mod" dmsetup

before="$(sha256sum <"$WORK/disk")"
run_vm "$FIRMWARE" "$WORK/serial" "$WORK/disk" "$WORK/live"
after="$(sha256sum <"$WORK/disk")"

grep -a '@@' "$WORK/serial" | sed 's/.*@@//' | tr -d '\r' >"$WORK/answer" || { tail -30 "$WORK/serial"; die "sem resposta do helper"; }
cat "$WORK/answer"
if grep -a "##" "$WORK/serial"; then die "o helper escreveu na saída de erros"; fi
[[ "$before" == "$after" ]] || die "o disco examinado foi alterado"
FIRMWARE="$FIRMWARE" python3 - "$WORK/answer" <<'T'
import json, os, sys
lines = open(sys.argv[1], encoding="utf-8").read().splitlines()
answers = {answer["id"]: answer for answer in map(json.loads, lines[:2])}
scan, answer, code = answers[1], answers[2], lines[2]
data = scan["data"]
assert scan["type"] == "result" and scan["id"] == 1
assert data["firmware"] == os.environ["FIRMWARE"], data["firmware"]
assert data["liveMediumFound"] is True
assert [d["path"] for d in data["disks"]] == ["/dev/vda"], "o pendrive da live não pode aparecer"
assert [v["kind"] for v in data["disks"][0]["volumes"]] == ["efi", "ext4", "luks", "swap", "btrfs", "lvm"], [v["kind"] for v in data["disks"][0]["volumes"]]
assert data["disks"][0]["volumes"][1]["label"] == "Raiz São"
assert [s["unsupported"] for s in data["systems"]] == ["filesystem", "encrypted", "lvm"], [s["unsupported"] for s in data["systems"]]
assert data["systems"][0]["name"] == "Br OS"
assert answer["code"] == "E_NO_QUESTION"
assert code == "EXIT=0"
T
printf 'OK (%s): resposta correta e disco intacto\n' "$FIRMWARE"
