#!/usr/bin/env bash
# Testa o diagnóstico do br-resgate-helper de verdade, como root, com um defeito
# de cada vez (specs.md, seções 5 e 11), numa VM com discos virtuais.
#
# Uso: source/tests/vm/diagnose.sh bios|uefi [caminho do helper]
#
# Em todos os casos confere também que nenhum setor foi gravado no disco
# examinado, pelo contador do kernel, e que não sobrou montagem nem dispositivo.

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

FIRMWARE="${1:-bios}"
HELPER="${2:-$ROOT/dist/libexec/br-resgate-helper}"
[[ "$FIRMWARE" == bios || "$FIRMWARE" == uefi ]] || die "use bios ou uefi"
require qemu-system-x86_64 busybox cpio sfdisk
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"

truncate -s 1400M "$WORK/uefi.img"
sfdisk -q "$WORK/uefi.img" <<'T'
label: gpt
size=64MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B
size=1200MiB, type=L
size=16MiB, type=S
T
truncate -s 1000M "$WORK/bios.img"
sfdisk -q "$WORK/bios.img" <<'T'
label: dos
size=200MiB, type=83, bootable
size=700MiB, type=83
size=64MiB, type=83
T
truncate -s 32M "$WORK/live.img"
truncate -s 1300M "$WORK/copy.img"

build_initramfs "$HELPER" "$(dirname -- "${BASH_SOURCE[0]}")/diagnose-guest.sh" \
    "virtio_pci virtio_blk ext4 vfat nls_cp437 nls_ascii nls_iso8859-1 nls_utf8 loop dm_mod dm_snapshot efivarfs" \
    dmsetup losetup e2fsck smartctl efibootmgr mkfs.ext4 mkfs.vfat mkswap debugfs dumpe2fs
# Uma VM por grupo de casos, ao mesmo tempo, cada uma com os seus discos.
GROUPS_COUNT=5
jobs=()
for group in $(seq "$GROUPS_COUNT"); do
    mkdir "$WORK/$group"
    for image in uefi bios live copy; do cp --sparse=always "$WORK/$image.img" "$WORK/$group/"; done
    # Num subshell, sem o trap que apaga a pasta de trabalho.
    (
        trap - EXIT
        GUEST_ARGS="group=$group" run_vm "$FIRMWARE" "$WORK/$group/serial" "$WORK/$group"/{uefi,bios,live,copy}.img
    ) &
    jobs+=($!)
done
for job in "${jobs[@]}"; do wait "$job" || die "uma das VMs falhou"; done
cat "$WORK"/*/serial >"$WORK/serial"
[[ -n "${KEEP_SERIAL:-}" ]] && cp "$WORK/serial" "$KEEP_SERIAL"

FIRMWARE="$FIRMWARE" python3 - "$WORK/serial" <<'T'
import json, os, sys
uefi = os.environ["FIRMWARE"] == "uefi"
cases, ended = {}, 0
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    if "@@" not in line:
        continue
    parts = line[line.index("@@") + 2:].rstrip("\r\n").split("|", 2)
    if parts == ["end"]:
        ended += 1
        continue
    case = cases.setdefault(parts[0], {"answers": []})
    if parts[1] == "answer":
        case["answers"].append(json.loads(parts[2]))
    else:
        case[parts[1]] = parts[2]

# Problemas esperados em cada caso; o resto tem de estar certo ou não verificável.
expected = {
    "healthy": {}, "nofail": {}, "journal": {}, "killed": {}, "bios": {},
    "loader": {"D8": "noLoader"}, "fstab": {"D5": "missing"}, "datadisk": {"D5": "missing"},
    "packages": {"D6": "incomplete"}, "full": {"D4": "full", "D7": "noInitramfs"},
    "windows": {"D10": "notInMenu"}, "hibernated": {"D2": "hibernated"}, "swapfile": {"D2": "hibernated"},
    "damaged": {"D3": ("fixable", "needsAttention")},
    "mbr": {"D8": "noLoader"}, "bootfull": {"D4": "full"},
}
if uefi:
    expected["entry"] = {"D9": "noEntry"}
# Um disco virtual não informa a saúde; na VM em BIOS, o firmware não é acessível.
unknown = {"D1": "unavailable"} | ({} if uefi else {"D9": "biosSession"})

failures = []
def verify(name, condition, detail):
    if not condition:
        failures.append(f"{name}: {detail}")

verify("vm", ended == 5, "um dos roteiros não chegou ao fim")
for name in [*expected, "unsupported", "mounted"]:
    case = cases.get(name)
    if not case:
        failures.append(f"{name}: caso ausente")
        continue
    verify(name, case.get("written") == "0", f"setores gravados: {case.get('written')}")
    verify(name, case.get("exit") == "0", f"saída {case.get('exit')}")
    verify(name, case.get("leftovers") == "", f"sobras: {case.get('leftovers')}")
    verify(name, case.get("stderr") == "", f"erros: {case.get('stderr')}")
    last = {a["id"]: a for a in case["answers"] if a["type"] != "progress"}
    scan, diagnosis = last.get(1), last.get(2)
    if not scan or not diagnosis or scan["type"] != "result":
        failures.append(f"{name}: respostas {case['answers']}")
        continue
    systems = {s["device"]: s for s in scan["data"]["systems"]}
    if name in ("unsupported", "mounted"):
        verify(name, diagnosis.get("code") == {"unsupported": "E_UNSUPPORTED", "mounted": "E_MOUNTED"}[name], diagnosis)
        continue
    if diagnosis["type"] != "result":
        failures.append(f"{name}: {diagnosis}")
        continue
    found = systems.get(diagnosis["data"]["system"]["device"])
    if not found:
        failures.append(f"{name}: o scan não listou o sistema")
        continue
    verify(name, (found["name"], found["version"], found["users"], found["unsupported"]) == ("Br OS", "13 (dira)", ["ana"], ""), found)
    verify(name, found["computer"] == "", "leu um arquivo da live por link simbólico")
    checks = diagnosis["data"]["checks"]
    problems = {c["id"]: c["code"] for c in checks if c["status"] == "problem"}
    unknowns = {c["id"]: c["code"] for c in checks if c["status"] == "unknown"}
    want = expected[name]
    same = problems.keys() == want.keys() and all(problems[i] in (c if isinstance(c, tuple) else (c,)) for i, c in want.items())
    verify(name, same, f"problemas {problems}, esperado {want}")
    verify(name, all(unknown.get(i) == c for i, c in unknowns.items()), f"não verificados {unknowns}")
    verify(name, diagnosis["data"]["repairsBlocked"] == ("D2" in want), "bloqueio por hibernação")
    print(f"  {name:12} {problems or 'sem problemas'}")

journal = cases.get("journal", {}).get("features", "")
verify("journal", "needs_recovery" in journal, f"o teste não deixou journal pendente: {journal}")
verify("killed", cases.get("killed", {}).get("snapshot") == "1", "o helper não foi morto no meio")
interrupted = cases.get("interrupted", {})
verify("interrupted", interrupted.get("leftovers") == "", f"sobras: {interrupted.get('leftovers')}")
verify("interrupted", interrupted.get("answers", [{}])[-1].get("code") == "E_CANCELLED", interrupted)
for failure in failures:
    print("FALHA", failure)
sys.exit(bool(failures))
T
printf 'OK (%s): diagnósticos corretos, nenhum setor gravado, nenhuma sobra\n' "$FIRMWARE"
