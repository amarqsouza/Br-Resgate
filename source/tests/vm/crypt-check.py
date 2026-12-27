#!/usr/bin/env python3
"""Confere a saída das VMs do crypt.sh. Uso: crypt-check.py <serial> <casos> [--show]"""
import json, sys

cases, ended = {}, 0
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    if "@@" not in line:
        continue
    parts = line.split("@@", 1)[1].rstrip("\r\n").split("|", 2)
    if parts[0] == "end":
        ended += 1
    if len(parts) < 3:
        continue
    case = cases.setdefault(parts[0], {"answers": [], "questions": []})
    if parts[1] == "answer":
        try:
            message = json.loads(parts[2])
        except ValueError:
            continue
        case["questions" if message.get("type") == "question" else "answers"].append(message)
    else:
        case[parts[1]] = parts[2]


def shown(message):
    d = message.get("data", {})
    if "checks" in d:
        return "diagnose " + " ".join(f"{c['id']}:{c['code']}" for c in d["checks"] if c["status"] != "ok" or c["id"] in ("D11", "D12", "D13", "D14", "D15")) + f" recomendado={d['recommended']} blocked={d['repairsBlocked']}"
    if "steps" in d:
        step = lambda s: f"{s['repair']}:{s.get('state', '')}{s.get('code', '')}{s.get('blockers', '')}"
        return ("plan " if "plan" in d else "execute ") + " ".join(map(step, d["steps"])) + " recusados: " + " ".join(map(step, d.get("refused", [])))
    if "systems" in d:
        return "scan " + str([(s["device"], s["name"], s["unsupported"], s["unlocked"]) for s in d["systems"]]) + " opened=" + str(d.get("opened"))
    return message["type"] + " " + message.get("code", "") + " " + json.dumps(d)[:300]


if "--show" in sys.argv:
    for name, case in cases.items():
        print("==", name)
        for key, value in case.items():
            if key not in ("answers", "questions"):
                print("   ", key, "=", value)
        for q in case["questions"]:
            print("    ?", q["code"], q["data"])
        for a in case["answers"]:
            print("   ", a["id"], shown(a))
    sys.exit()

failures = []


def verify(name, condition, detail):
    if not condition:
        failures.append(f"{name}: {detail}")


def answers(name, kind):
    """Os dados das respostas com este campo, na ordem."""
    return [a["data"] for a in sorted(cases.get(name, {}).get("answers", []), key=lambda a: a["id"]) if kind in a.get("data", {})]


def codes(name, index=0):
    """As verificações da criptografia que não estão certas, e a D2."""
    found = answers(name, "checks")
    if len(found) <= index:
        return f"sem o diagnóstico {index}"
    return {c["id"]: c["code"] for c in found[index]["checks"] if c["id"] in ("D2", "D6", "D8", "D11", "D12", "D13", "D14", "D15") and c["status"] != "ok"}


def fact(name, key, expected):
    verify(name, cases.get(name, {}).get(key) == expected, f"{key}: {cases.get(name, {}).get(key)!r}, esperado {expected!r}")


def executed(name, index=0):
    found = [d for d in answers(name, "steps") if "plan" not in d]
    return " ".join(f"{s['repair']}:{s['state']}{s.get('code', '')}" for s in found[index]["steps"]) if len(found) > index else "nada executado"


def repaired(name, before, steps, boot):
    verify(name, codes(name) == before, f"antes {codes(name)}, esperado {before}")
    verify(name, executed(name) == steps, f"executado {executed(name)}, esperado {steps}")
    verify(name, codes(name, 1) == {}, f"depois {codes(name, 1)}")
    if boot:
        fact(name, "after", boot)
    fact(name, "password", "yes")


only = int(sys.argv[2])
verify("vm", ended == only, f"{ended} de {only} roteiros chegaram ao fim")
verify("vm", "setup" not in cases.get("vm", {}), cases.get("vm"))
for name, case in cases.items():
    if "exit" in case:
        # A do gerenciador de arquivos não é do programa, e fica aberta.
        verify(name, case["leftovers"] == "" or name == "busy", f"sobras: {case['leftovers']}")
        fact(name, "exit", "0")
        fact(name, "stderr", "")

KEY = " /crypto_keyfile.bin luks,discard,keyscript=/bin/cat~"
STARTED = "started,uefi,{},/ /boot/efi /home swap  grub=1 initramfs=0 systemd=0"
kernel = next((c["after"].split(",")[2] for c in cases.values() if c.get("after", "").startswith("started")), "?")
STARTED = STARTED.format(kernel)
BROKEN = " grub=1 initramfs=0 systemd=0"

if "examined" in cases:
    verify("examined", [q["data"]["wrong"] for q in cases["examined"]["questions"]] == [False, True], cases["examined"]["questions"])
    verify("examined", codes("examined") == {}, codes("examined"))
    scans = answers("examined", "systems")
    verify("examined", scans[0]["opened"] == "/dev/mapper/luks-44444444-4444-4444-8444-444444444444" and scans[0]["systems"][0]["unlocked"] and len(scans[0]["systems"]) == 1, scans[0]["systems"])
    verify("examined", [s["unsupported"] for s in scans[1]["systems"]] == ["encrypted"] * 3, scans[1]["systems"])
    verify("examined", answers("examined", "homes")[0]["homes"][0]["name"] == "ana", "pastas pessoais")
    for name in ("examined", "cancelled", "busy", "nosystem"):
        fact(name, "written", "0")
    verify("cancelled", any(a.get("code") == "E_CANCELLED" for a in cases["cancelled"]["answers"]), cases["cancelled"]["answers"])
    verify("nosystem", answers("nosystem", "systems")[0]["opened"] == "", answers("nosystem", "systems"))
    verify("busy", cases["busy"]["answers"][-1].get("code") == "E_MOUNTED", cases["busy"]["answers"])
    verify("user", executed("user") == "R6:done", executed("user"))
    fact("healthy", "after", STARTED)
if "keyscript" in cases:
    repaired("keyscript", {"D12": "noKeyInLine"}, "R8:done R4:done R5:done", None)
    fact("keyscript", "before", BROKEN)
    fact("undone", "same", "yes")
    fact("undone", "slots", "2")
    verify("undone", codes("undone", 2) == {"D12": "noKeyInLine"}, codes("undone", 2))
    repaired("repeated", {"D12": "noKeyInLine"}, "R8:done R4:done R5:done", None)
    fact("keyscript", "after", STARTED)
if "secure" in cases:
    repaired("secure", {"D8": "noLoader", "D12": "noKeyInLine"}, "R8:done R4:done R5:done", STARTED.replace("uefi", "secure"))
if "uuid" in cases:
    repaired("uuid", {"D12": "wrongDevice"}, "R8:done R4:done R5:done", STARTED)
    fact("uuid", "before", BROKEN)
if "package" in cases:
    repaired("package", {"D13": "noPackage"}, "R8:done R4:done R5:done", STARTED)
    fact("package", "before", BROKEN)
if "update" in cases:
    verify("update", [q["data"].get("wrong") for q in cases["update"]["questions"]] == [False, True], cases["update"]["questions"])
    repaired("update", {"D6": "incomplete", "D8": "noLoader", "D13": "noPackage"}, "R8:done R4:done R5:done", STARTED.replace(kernel, cases["update"].get("after", ",,?").split(",")[2]))
    fact("update", "audit", "")
if "key" in cases:
    first = [d for d in answers("key", "steps") if "plan" in d][0]
    verify("key", [s["blockers"] for s in first["refused"] if s["repair"] == "R8"] == [["chooseBackupDisk"]], first["refused"])
    repaired("key", {"D13": "noKey", "D14": "missing"}, "R8:done R4:done R5:done", STARTED)
    fact("key", "key", "400 0 2048")
    fact("key", "slots", "3")
    fact("key", "images", "1 600 ")
    fact("key", "backup", "3 opens")
    fact("key", "leaks", "processos=0 helper=0 disco=0 live=0")
if "nokey" in cases:
    verify("fromhome", codes("fromhome") == {"D13": "noKey", "D14": "missing"} and len(cases["fromhome"]["questions"]) == 1, codes("fromhome"))
    fact("fromhome", "written", "0")
    repaired("nokey", {"D13": "noKey", "D14": "missing"}, "R8:done R4:done R5:done", STARTED.replace("initramfs=0 systemd=0", "initramfs=1 systemd=1"))
    fact("nokey", "slots", "2")
    verify("nokey", "keyscript" not in cases["nokey"]["crypttab"] and cases["nokey"]["crypttab"].count(" none ") == 3, cases["nokey"]["crypttab"])
if "argon2" in cases:
    verify("refused", executed("refused").startswith("R8:failedE_KEY_REFUSED"), executed("refused"))
    repaired("argon2", {"D15": "argon2"}, "R8:done R4:done R5:done", STARTED)
    fact("argon2", "before", BROKEN)
    fact("argon2", "kdf", "pbkdf2 pbkdf2 ")
if "openboot" in cases:
    repaired("openboot", {"D12": "exposedKey"}, "R8:done R4:done R5:done", f"started,uefi,{kernel},/ /boot /boot/efi /home swap  grub=0 initramfs=1 systemd=0")
    fact("openboot", "before", f"started,uefi,{kernel},/ /boot /boot/efi /home swap  grub=0 initramfs=0 systemd=0")
    verify("openboot", set(cases["openboot"]["images"].split()[::2]) == {"0"}, "a chave ficou no /boot aberto")
if "hibernated" in cases:
    verify("hibernated", codes("hibernated").get("D2") == "hibernated", codes("hibernated"))
    verify("hibernated", cases["hibernated"]["answers"][-1].get("code") == "E_HIBERNATED", cases["hibernated"]["answers"][-1])
    fact("hibernated", "written", "0")
if "killed" in cases:
    verify("killed", int(cases["killed"]["open"]) > 0, "o disco não ficou aberto, e o teste não prova nada")
    verify("recovered", [s["unsupported"] for s in answers("recovered", "systems")[0]["systems"]] == ["encrypted"] * 3, "o disco continuou aberto")
    fact("killed", "after", STARTED)
if "bios" in cases:
    repaired("bios", {"D8": "noLoader", "D15": "disabled"}, "R8:done R4:done R5:done", f"started,bios,{kernel},/ /home swap  grub=1 initramfs=0 systemd=0")
for name in sorted(cases):
    if "after" in cases[name]:
        print(f"  {name:11} {cases[name]['after']}")
for failure in failures:
    print("FALHA", str(failure)[:900])
sys.exit(bool(failures))
