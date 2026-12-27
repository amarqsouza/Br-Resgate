#!/usr/bin/env bash
# Testa a cópia de arquivos pessoais (specs.md, R7) com o br-resgate-helper de
# verdade, como root, numa VM com um disco USB virtual em vários formatos.
#
# Uso: source/tests/vm/copy.sh [caminho do helper]
#
# Compara o conteúdo copiado com o original, arquivo por arquivo, e confere que
# nenhum setor foi gravado no disco de origem e que nada sobrou montado.

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
HELPER="${1:-$ROOT/dist/libexec/br-resgate-helper}"
require qemu-system-x86_64 busybox cpio sfdisk python3
[[ -x "$HELPER" ]] || die "helper não encontrado: $HELPER"

truncate -s 1000M "$WORK/source.img"
sfdisk -q "$WORK/source.img" <<'T'
label: gpt
size=500MiB, type=L
size=400MiB, type=L
T
truncate -s 32M "$WORK/live.img"
truncate -s 400M "$WORK/spare.img"
truncate -s 400M "$WORK/usb.img"
sfdisk -q "$WORK/usb.img" <<'T'
label: dos
type=7
T
build_initramfs "$HELPER" "$(dirname -- "${BASH_SOURCE[0]}")/copy-guest.sh" \
    "virtio_pci virtio_blk xhci_pci usb_storage sd_mod ext4 vfat exfat ntfs3 btrfs nls_cp437 nls_ascii nls_iso8859-1 nls_utf8 loop dm_mod dm_snapshot" \
    dmsetup losetup e2fsck rsync mkfs.ext4 mkfs.vfat mkfs.exfat mkfs.ntfs ntfsfix mkfs.btrfs btrfs debugfs
jobs=()
for group in 1 2 3 4 5 6 7 8 9; do
    mkdir "$WORK/$group"
    for image in source live spare usb; do cp --sparse=always "$WORK/$image.img" "$WORK/$group/"; done
    speed=0
    # Lento como um pendrive, onde a cópia é interrompida no meio.
    [[ "$group" == [48] ]] && speed=25000000
    (
        trap - EXIT
        USB_DISK="$WORK/$group/usb.img" USB_SPEED="$speed" GUEST_ARGS="group=$group" \
            run_vm bios "$WORK/$group/serial" "$WORK/$group"/{source,live,spare}.img
    ) &
    jobs+=($!)
done
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
cat "$WORK"/*/serial >"$WORK/serial"
[[ -n "${KEEP_SERIAL:-}" ]] && cp "$WORK/serial" "$KEEP_SERIAL"
[[ "$failed" == 0 ]] || die "uma das VMs falhou"

python3 - "$WORK/serial" <<'T'
import datetime, json, re, sys
cases, ended, failures = {}, 0, []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    if "@@" not in line:
        continue
    parts = line[line.index("@@") + 2:].rstrip("\r\n").split("|", 2)
    if parts == ["end"]:
        ended += 1
        continue
    case = cases.setdefault(parts[0], {"answers": [], "source": {}, "destination": {}})
    if parts[1] == "answer":
        case["answers"].append(json.loads(parts[2]))
    elif parts[1] in ("source", "destination"):
        mode, rest = parts[2].split(" ", 1)
        digest, path = re.fullmatch(r"(-> \S+|\S+) \./(.*)", rest).groups()
        case[parts[1]][path] = (digest, mode)
    else:
        case[parts[1]] = parts[2]

def verify(name, condition, detail):
    if not condition:
        failures.append(f"{name}: {detail}")

verify("vm", ended == 9, "um dos roteiros não chegou ao fim")
verify("vm", "setup" not in cases.get("vm", {}), cases.get("vm"))
names = ["vfat", "again", "whole", "exfat", "ntfs", "dirty", "cancel", "ext4", "foreign", "usbmounted", "sourcemounted",
         "swapped", "hostile", "nospace", "badfile", "unplug", "replug", "verify", "damaged", "btrfs"]
for name in names:
    case = cases.get(name)
    if not case:
        failures.append(f"{name}: caso ausente")
        cases[name] = {"answers": [], "source": {}, "destination": {}}
        continue
    verify(name, case.get("written") == "0", f"setores gravados na origem: {case.get('written')}")
    verify(name, case.get("exit") == "0", f"saída {case.get('exit')}")
    verify(name, case.get("leftovers") == "", f"sobras: {case.get('leftovers')}")
    verify(name, case.get("stderr") == "", f"erros: {case.get('stderr')}")

def data(name, index):
    a = answer(name, index)
    return a if isinstance(a, dict) else {}

def answer(name, index):
    answers = cases[name]["answers"]
    a = answers[index] if -len(answers) <= index < len(answers) else {}
    return a.get("code") or a.get("data") or {}

HIDDEN = re.compile(r"[^/]+/\.")
CACHE = re.compile(r"ana/(\.cache|\.thumbnails|\.local/share/Trash|\.var/app/[^/]+/cache)/")
WINDOWS = {"ana/Documentos/a:b.txt": "name", "ana/Documentos/a[1]*b": "name", "ana/Documentos/linha^nova": "name",
           "ana/Documentos/inv~lido": "name", "ana/Documentos/igual.TXT": "sameName"}
LINKS = {"ana/Documentos/atalho", "ana/Documentos/fora"}
date = r"\d{4}-\d\d-\d\d"

def expect(name, index, code):
    verify(name, answer(name, index) == code, f"resposta {index}: {answer(name, index)}, esperado {code}")

def copied(name, source, linux=False, hidden=False, caches=False, large=False, number="", extra=()):
    original = dict(cases[source]["source"])
    verify(name, len(original) > 15, "a origem do teste está vazia")
    plan, result = answer(name, 1), answer(name, 2)
    if not isinstance(plan, dict) or not isinstance(result, dict) or not result:
        failures.append(f"{name}: plano {plan}, resultado {result}")
        return
    folder = result["folder"]
    verify(name, re.fullmatch(rf"Resgate pc-da-ana {date}{re.escape(number)}", folder), folder)
    out = dict() if linux else dict(WINDOWS)
    if large:
        out["ana/Documentos/filme"] = "tooLarge"
    want = {}
    for path, value in original.items():
        if path.startswith("ana/Vídeos/") or path in out or (not linux and path in LINKS):
            continue
        if (HIDDEN.match(path) and not hidden) or (CACHE.match(path) and not caches):
            continue
        want[path] = value
    found = {p.removeprefix(folder + "/"): v for p, v in cases[name]["destination"].items() if p.startswith(folder + "/")}
    others = {p for p in cases[name]["destination"] if not p.startswith("Resgate ")}
    verify(name, "antigo" in others and others <= {"antigo", *extra}, f"arquivos que já estavam no disco: {others}")
    compare = (lambda v: v) if linux else (lambda v: v[0])
    verify(name, {p: compare(v) for p, v in found.items()} == {p: compare(v) for p, v in want.items()},
           f"faltam {sorted(set(want) - set(found))}, sobram {sorted(set(found) - set(want))}, "
           f"diferentes {sorted(p for p in want.keys() & found.keys() if compare(want[p]) != compare(found[p]))}")
    listed = {re.sub("\ufffd", "~", i["path"]).replace("\n", "^"): i["reason"] for i in plan["skipped"]["items"]}
    verify(name, listed == out, f"avisos do plano {listed}")
    verify(name, plan["linksLost"] == (0 if linux else 2), f"atalhos {plan['linksLost']}")
    verify(name, plan["files"] == sum(not v[0].startswith("->") for v in want.values()), f"plano com {plan['files']} arquivos")
    verify(name, result["failed"]["count"] == 0, result["failed"])
    print(f"  {name:12} {len(found)} arquivos iguais, {len(out)} avisados")

copied("vfat", "vfat", large=True)
copied("again", "vfat", large=True, number=" (2)")
copied("whole", "vfat", large=True)
copied("exfat", "exfat", hidden=True)
copied("ntfs", "ntfs")
copied("ext4", "ext4", linux=True, hidden=True, caches=True)
copied("btrfs", "btrfs")
copied("verify", "verify")
verify("verify", data("verify", 1).get("resuming") is True, "não continuou a cópia inacabada")
expect("damaged", 2, "E_DESTINATION_DAMAGED")
# Conforme o instante, a desconexão danifica o FAT: aí o programa tem de recusar, e não dizer que terminou.
if answer("replug", 2) != "E_DESTINATION_DAMAGED":
    copied("replug", "replug")
verify("replug", data("replug", 1).get("resuming") is True, "não continuou a cópia interrompida")
verify("ext4", data("ext4", 1).get("resuming") is True, "não continuou a cópia cancelada")
verify("ext4", int(cases["ext4"].get("progress", 0)) >= 3, f"progresso: {cases['ext4'].get('progress')} valores")
for case in ("vfat", "exfat"):
    if not isinstance(answer(case, 0), dict) or "homes" not in answer(case, 0):
        failures.append(f"{case}: pastas {answer(case, 0)}")
        continue
    homes = answer(case, 0)["homes"]
    verify(case, [h["name"] for h in homes] == ["ana", "rui"] and "Vídeos" in homes[0]["folders"], homes)
    verify(case, [d["device"] for d in answer(case, 0)["destinations"]] == ["/dev/sda1"], answer(case, 0)["destinations"])

expect("cancel", -1, "E_CANCELLED")
verify("cancel", int(cases["cancel"].get("seconds", 99)) <= 6, f"demorou {cases['cancel'].get('seconds')} s para cancelar")
expect("dirty", 2, "E_DESTINATION")
verify("foreign", data("foreign", 0).get("destinations") == [], answer("foreign", 0))
expect("foreign", 1, "E_PLAN_OUTDATED"); expect("foreign", 2, "E_PLAN_OUTDATED")
expect("usbmounted", 1, "E_MOUNTED")
verify("sourcemounted", isinstance(answer("sourcemounted", 1), dict), answer("sourcemounted", 1)); expect("sourcemounted", 2, "E_MOUNTED")
expect("swapped", 1, "E_PLAN_OUTDATED"); expect("swapped", 3, "E_PLAN_OUTDATED")
expect("hostile", 0, "E_PLAN_OUTDATED"); expect("hostile", 1, "E_PLAN_OUTDATED")
verify("hostile", data("hostile", 2).get("files") == 0, answer("hostile", 2))
verify("nospace", data("nospace", 0).get("enough") is False and data("nospace", 0).get("plan") == "", answer("nospace", 0))
bad = answer("badfile", 2)
verify("badfile", isinstance(bad, dict) and [i["path"] for i in bad.get("failed", {}).get("items", [])] == ["ana/Documentos/ruim"], bad)
expect("unplug", -1, "E_COPY_STOPPED")
for failure in failures:
    print("FALHA", failure)
sys.exit(bool(failures))
T
printf 'OK: cópias iguais aos originais, origem intocada, nenhuma sobra\n'
