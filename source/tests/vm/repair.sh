#!/usr/bin/env bash
# Testa o reparo da inicialização (specs.md, R5) e o desfazer com o helper de
# verdade: instala um sistema com o GRUB deste computador em um disco virtual,
# estraga, repara e inicia a VM por esse disco, em BIOS, UEFI e Secure Boot.
#
# Uso: [GRUB_PC=pasta] source/tests/vm/repair.sh [caminho do helper]

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
HELPER="${1:-$ROOT/dist/libexec/br-resgate-helper}"
require qemu-system-x86_64 busybox cpio sfdisk python3 grub-install os-prober
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"
[[ -d /usr/lib/grub/i386-pc || -d "${GRUB_PC:-}/usr/lib/grub/i386-pc" ]] || die "falta o grub-pc-bin: defina GRUB_PC (veja lib.sh)"

truncate -s 1900M "$WORK/uefi.img"
sfdisk -q "$WORK/uefi.img" <<'T'
label: gpt
size=64MiB, type=U
size=800MiB, type=L
size=250MiB, type=L
size=600MiB, type=L
size=16MiB, type=S
T
truncate -s 900M "$WORK/mbr.img"
printf 'label: dos\nsize=800MiB, type=83, bootable\n' | sfdisk -q "$WORK/mbr.img"
truncate -s 900M "$WORK/gpt.img"
printf 'label: gpt\nsize=1MiB, type=21686148-6449-6E6F-744E-656564454649\nsize=800MiB, type=L\n' | sfdisk -q "$WORK/gpt.img"
truncate -s 80M "$WORK/other.img"
printf 'label: gpt\nsize=64MiB, type=U\n' | sfdisk -q "$WORK/other.img"
truncate -s 32M "$WORK/live.img"
build_initramfs "$HELPER" "$(dirname -- "${BASH_SOURCE[0]}")/repair-guest.sh" \
    "virtio_pci virtio_blk ext4 vfat nls_cp437 nls_ascii nls_iso8859-1 nls_utf8 loop dm_mod dm_snapshot efivarfs" \
    dmsetup losetup e2fsck efibootmgr mkfs.ext4 mkfs.vfat mkswap debugfs sfdisk
build_target "$WORK/target.tar"

# caso:firmware da live:disco:como iniciar depois
CASES="loader:uefi:uefi:uefi entry:uefi:uefi:uefi undo:uefi:uefi:uefi failure:uefi:uefi:uefi secure:secure:uefi:secure biossession:bios:uefi:uefi,secure mbr:bios:mbr:bios gpt:bios:gpt:bios refusals:uefi:uefi:"
# ONLY="caso caso": só estes, para investigar; a conferência final acusa os ausentes.
if [[ -n "${ONLY:-}" ]]; then
    chosen=""
    for entry in $CASES; do [[ " $ONLY " == *" ${entry%%:*} "* ]] && chosen+="$entry "; done
    CASES="$chosen"
fi
jobs=()
for entry in $CASES; do
    IFS=: read -r name firmware disk boots <<<"$entry"
    d="$WORK/$name"
    mkdir "$d"
    cp --sparse=always "$WORK/$disk.img" "$d/disk.img"
    cp --sparse=always "$WORK/other.img" "$WORK/live.img" "$WORK/target.tar" "$d/"
    (
        trap - EXIT
        started=$SECONDS
        GUEST_ARGS="case=$name" VM_TIMEOUT=150 run_vm "$firmware" "$d/serial" "$d"/{disk,other,live}.img "$d/target.tar"
        echo "$name: reparos em $((SECONDS - started)) s" >>"$WORK/times"
        for boot in ${boots//,/ }; do
            vars=""
            # Com a mesma memória do firmware em que o reparo gravou a entrada.
            [[ "$firmware" == bios ]] || vars="$d/serial.vars"
            cp --sparse=always "$d/disk.img" "$d/boot.img"
            started=$SECONDS
            if boot_disk "$boot" "$d/serial-$boot" "$d/boot.img" "$vars"; then result=yes; else result=no; fi
            echo "@@$name|boot-$boot|$result" >>"$d/serial"
            echo "$name: iniciar em $boot levou $((SECONDS - started)) s" >>"$WORK/times"
        done
    ) &
    jobs+=($!)
done
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
cat "$WORK"/*/serial >"$WORK/serial"
[[ -n "${KEEP_SERIAL:-}" ]] && { rm -rf "$KEEP_SERIAL"; mkdir -p "$KEEP_SERIAL"; for entry in $CASES; do n="${entry%%:*}"; for f in "$WORK/$n"/serial*; do case "$f" in *vars | *.usb | *.cfg) ;; *) cp "$f" "$KEEP_SERIAL/$n-$(basename "$f")" ;; esac; done; done; }
sort "$WORK/times" || true
[[ "$failed" == 0 ]] || die "uma das VMs falhou"

python3 - "$WORK/serial" <<'T'
import json, sys
cases, ended, failures = {}, 0, []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    if "@@" not in line:
        continue
    parts = line[line.index("@@") + 2:].rstrip("\r\n").split("|", 2)
    if parts == ["end"]:
        ended += 1
        continue
    case = cases.setdefault(parts[0], {"answers": {}})
    if parts[1] == "answer":
        a = json.loads(parts[2])
        case["answers"][a["id"]] = a
    else:
        case[parts[1]] = parts[2]

def verify(name, condition, detail):
    if not condition:
        failures.append(f"{name}: {detail}")

def get(name, number):
    a = cases.get(name, {}).get("answers", {}).get(number, {})
    return a.get("code") or a.get("data") or {}

def startup(name, number):
    """O R5 dentro do plano, possível ou não, ou do resultado."""
    d = get(name, number)
    if not isinstance(d, dict) or "steps" not in d:
        return d
    found = [s for s in d["steps"] + d.get("refused", []) if s["repair"] == "R5"]
    return {"plan": d.get("plan"), **found[0]} if found else {}

def outcome(name, number):
    d = startup(name, number)
    return d.get("code") or (d["state"], d.get("entryFailed")) if isinstance(d, dict) and "state" in d else d

DONE = ("done", False)

def problems(name, number):
    d = get(name, number)
    return {c["id"]: c["code"] for c in d["checks"] if c["status"] == "problem"} if isinstance(d, dict) and "checks" in d else d

def fact(name, key, expected):
    verify(name, cases.get(name, {}).get(key) == expected, f"{key}: {cases.get(name, {}).get(key)}, esperado {expected}")

verify("vm", ended == 9, f"{ended} de 9 roteiros chegaram ao fim")
verify("vm", "setup" not in cases.get("vm", {}), cases.get("vm"))
for name, case in cases.items():
    if "exit" in case:
        fact(name, "leftovers", "")
        fact(name, "exit", "137" if name == "killed" else "0")
        fact(name, "stderr", "")

def repaired(name, before, after, **plan):
    verify(name, problems(name, 1) == before, f"antes {problems(name, 1)}, esperado {before}")
    p = startup(name, 2)
    verify(name, isinstance(p, dict) and p.get("plan") and p.get("blockers") == [], f"plano {p}")
    for key, value in plan.items():
        verify(name, isinstance(p, dict) and p.get(key) == value, f"plano com {key} = {p.get(key) if isinstance(p, dict) else p}")
    verify(name, outcome(name, 3) == DONE, f"reparo {get(name, 3)}")
    verify(name, problems(name, 4) == after, f"depois {problems(name, 4)}, esperado {after}")
    undo = get(name, 4).get("undo", {}) if isinstance(get(name, 4), dict) else {}
    verify(name, undo.get("state") == "done", f"desfazer {undo}")

# O /etc/default/grub do teste desliga o os-prober: o Windows falta no menu até o reparo.
W = {"D10": "notInMenu"}
repaired("loader", W | {"D8": "noLoader"}, {}, folder="Br_OS", entry=True, windows=True)
fact("loader", "neighbours", cases["original"]["neighbours"]); fact("loader", "esp", "Br_OS Microsoft ubuntu ")
# Sem o caminho alternativo na partição, só a entrada gravada pelo reparo pode iniciar.
repaired("secure", W | {"D8": "noLoader", "D9": "noEntry"}, {}, folder="Br_OS", entry=True)
fact("secure", "secureboot", "1"); fact("secure", "fallback", "no")
repaired("entry", W | {"D9": "noEntry"}, {}, folder="Br_OS"); fact("entry", "names", "2")
broken = {"D8": "noMenu", "D9": "noEntry", "D10": "notInMenu"}
repaired("undo", broken, {}); repaired("again", broken, {})
verify("undo", int(cases["undo"].get("windows", 0)) > 0, "Windows não entrou no menu")
for name in ("undone", "fallbackundone", "mbrundone", "gptundone", "recovered"):
    fact(name, "same", "yes")
    undone = get(name, 2)
    verify(name, isinstance(undone, dict) and undone.get("entryFailed") is False and undone.get("report", "").startswith("/var/log/br-resgate/"), f"desfazer {undone}")
fact("changed", "same", "yes"); verify("changed", get("changed", 2) == "E_UNDO_CHANGED", get("changed", 2))
for name in ("failed", "badmenu"):
    fact(name, "same", "yes")
    verify(name, outcome(name, 3) == "E_REPAIR_FAILED", get(name, 3))
    verify(name, get(name, 4).get("undo") == {}, "ofereceu desfazer o que já foi desfeito")
verify("recovered", get("recovered", 1).get("undo", {}).get("state") == "started", get("recovered", 1))
verify("closed", outcome("closed", 3) == DONE, get("closed", 3))
verify("biosblocked", startup("biosblocked", 2).get("blockers") == ["biosSession"] and get("biosblocked", 3) == "E_PLAN_OUTDATED", cases["biosblocked"]["answers"])
fact("biosblocked", "written", "0")
for name in ("fallback", "fallbackagain"):
    repaired(name, W | {"D8": "noLoader"}, {}, fallback=True, entry=False)
fact("mbr", "same", "yes")
for name in ("mbr", "mbragain", "gpt", "gptagain"):
    repaired(name, {"D8": "noLoader"}, {}, uefi=False)
verify("nobiosboot", startup("nobiosboot", 2).get("blockers") == ["noBiosBoot"], get("nobiosboot", 2)); fact("nobiosboot", "written", "0")
for name in ("hibernated", "nodiagnosis", "outdated", "mounted", "hostile", "missing", "choose", "damaged"):
    if name != "hostile" and name != "outdated":
        fact(name, "written", "0")
verify("hibernated", get("hibernated", 2) == get("hibernated", 3) == "E_HIBERNATED", cases["hibernated"]["answers"])
verify("nodiagnosis", get("nodiagnosis", 1) == "E_PLAN_OUTDATED", get("nodiagnosis", 1))
fact("outdated", "written", "0")
verify("outdated", get("outdated", 2) == get("outdated", 5) == get("outdated", 6) == "E_PLAN_OUTDATED" and get("outdated", 4).get("plan"), [get("outdated", n) for n in (2, 4, 5, 6)])
verify("mounted", get("mounted", 3) == get("mounted", 4) == "E_MOUNTED", [get("mounted", 3), get("mounted", 4)])
verify("hostile", get("hostile", 2) == "E_UNDO_FAILED", get("hostile", 2))
verify("missing", set(startup("missing", 2).get("blockers", [])) == {"noGrub", "noKernel"}, get("missing", 2))
verify("choose", startup("choose", 2).get("blockers") == ["chooseEfi"] and get("choose", 3).get("plan") and startup("choose", 4).get("blockers") == ["chooseEfi"], [get("choose", n) for n in (2, 3, 4)])
verify("damaged", startup("damaged", 2).get("blockers") == ["filesystem"], get("damaged", 2))
for name, case in cases.items():
    for key, value in case.items():
        if key.startswith("boot-"):
            verify(name, value == "yes", f"não iniciou em {key[5:]}")
            print(f"  {name:12} iniciou em {key[5:]}" if value == "yes" else f"  {name:12} NÃO iniciou em {key[5:]}")
verify("vm", sum(k.startswith("boot-") for c in cases.values() for k in c) == 9, "faltam testes de inicialização")
for failure in failures:
    print("FALHA", failure[:900])
sys.exit(bool(failures))
T
printf 'OK: reparado, iniciado, desfeito sem diferenças e nenhuma sobra\n'
