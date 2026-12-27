#!/usr/bin/env python3
"""Confere o que as VMs do sequence.sh responderam.

Uso: sequence-check.py <serial> <nº de casos> [--show]   (--show lista tudo o que foi respondido)
"""
import json, re, sys

cases, ended, failures = {}, 0, []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    if "@@" not in line:
        continue
    parts = line[line.index("@@") + 2:].rstrip("\r\n").split("|", 2)
    if parts == ["end"]:
        ended += 1
        continue
    case = cases.setdefault(parts[0], {"answers": {}, "questions": []})
    if parts[1] == "answer":
        a = json.loads(parts[2])
        if a["type"] == "question":
            case["questions"].append(a)
        else:
            case["answers"][a["id"]] = a
    else:
        case[parts[1]] = parts[2]


def verify(name, condition, detail):
    if not condition:
        failures.append(f"{name}: {detail}")


def answer(name, number):
    a = cases.get(name, {}).get("answers", {}).get(number, {})
    return a.get("code") or a.get("data") or {}


def problems(name, number, status="problem"):
    d = answer(name, number)
    return {c["id"]: c["code"] for c in d["checks"] if c["status"] == status} if isinstance(d, dict) and "checks" in d else d


def steps(name, number, kind="steps"):
    d = answer(name, number)
    return {s["repair"]: s for s in d.get(kind, [])} if isinstance(d, dict) else {}


def ended_as(name, number):
    """R4: done, R5: E_…"""
    return {r: s.get("code") or s["state"] for r, s in steps(name, number).items()}


def fact(name, key, expected):
    value = cases.get(name, {}).get(key)
    verify(name, value == expected if isinstance(expected, str) else expected(value or ""), f"{key} = {value!r}, esperado {expected if isinstance(expected, str) else 'outro'}")


def equal(name, what, value, expected):
    verify(name, value == expected, f"{what}: {value}, esperado {expected}")


def show():
    for name, case in cases.items():
        print("====", name)
        for key, value in case.items():
            if key not in ("answers", "questions"):
                print("  ", key, "=", str(value)[:600])
        for q in case["questions"]:
            print("   ?", q["code"], q["data"], q["options"])
        for number, a in case["answers"].items():
            d = a.get("data") or {}
            print("  ", number, *(("diagnose", problems(name, number), d.get("recommended"), d.get("undo")) if "checks" in d else (a.get("code") or "", json.dumps(d, ensure_ascii=False)[:1500])))


if "--show" in sys.argv:
    show()
    sys.exit()

equal("vm", "roteiros que chegaram ao fim", ended, int(sys.argv[2]))
verify("vm", "setup" not in cases.get("vm", {}), cases.get("vm"))
present = lambda name: name in cases
kernels = sorted({k for c in cases.values() for k in c.get("initramfs", "").split()}, key=lambda v: [int(x) if x.isdigit() else x for x in re.split(r"(\d+)", v)])
old, middle, new = (kernels + ["?"] * 3)[:3]
UNFINISHED = {"D6": "incomplete", "D7": "noInitramfs"}
FSTAB = "# discos do sistema~UUID=11111111-1111-4111-8111-111111111111>/>ext4  defaults 0 1~"
HOME = "UUID=22222222-2222-4222-8222-222222222222 /home ext4 defaults 0 2 # pessoal~"
GOOD = FSTAB + "UUID=ABCD-1234 /boot/efi vfat defaults 0 2~" + HOME + "UUID=33333333-3333-4333-8333-333333333333 none swap sw 0 0~"
BROKEN = (FSTAB + "UUID=DEAD-BEEF /boot/efi vfat defaults 0 2~" + HOME.replace("22222222-2222-4222-8222-222222222222", "99999999-9999-4999-8999-999999999999")
          + "UUID=33333333-3333-4333-8333-333333333333 none swap sw 0 0~UUID=dead-beef /dados ext4 defaults 0 2~")
FIXED = GOOD.replace("33333333-3333-4333-8333-333333333333", "44444444-4444-4444-8444-444444444444") + "UUID=dead-beef /dados ext4 defaults,nofail 0 2~"

for name, case in cases.items():
    if "exit" in case:
        fact(name, "leftovers", "")
        fact(name, "exit", "137" if name == "killed" else "0")
        fact(name, "stderr", "")
    if "traces" in case:
        # Nada de policy-rc.d, nem arquivos nas pastas que são da memória; a ligação do DNS intacta.
        equal(name, "sobras no sistema", case["traces"].split(), ["/run/NetworkManager/resolv.conf"])


def started(name, moment, kernel, *mounts):
    value = cases.get(name, {}).get(moment, "").split(",")
    good = value[0] == "started" and value[1] == "uefi" and (kernel is None or value[2] == kernel) and all(m in value[3].split() for m in mounts)
    verify(name, good, f"início ({moment}): {value}, esperado {kernel} com {mounts}")
    if good:
        print(f"  {name:12} iniciou com {value[2]} e {value[3].strip()}" + (" (antes do reparo)" if moment == "before" else ""))


def finished_update(name):
    """A atualização terminou como se não tivesse sido interrompida."""
    fact(name, "audit", "")
    fact(name, "versions", lambda v: all(p in v.split() for p in ("teste-lento=2.0", "teste-config=2.0", "teste-servico=2.0")) and new.split("+")[0] in v)
    # A configuração do usuário ficou, ninguém perguntou nada, o DNS era o da live e nenhum serviço iniciou.
    fact(name, "config", "valor=do usuario noninteractive dns=nameserver 127.0.0.1 servico=")


if present("interrupted"):
    equal("interrupted", "antes", problems("interrupted", 1), UNFINISHED)
    equal("interrupted", "recomendado", answer("interrupted", 1).get("recommended"), ["R4"])
    plan = steps("interrupted", 2)
    equal("interrupted", "plano", {r: s["needed"] for r, s in plan.items()}, {"R4": False, "R5": True})
    equal("interrupted", "resultado", ended_as("interrupted", 3), {"R4": "done", "R5": "done"})
    equal("interrupted", "depois", problems("interrupted", 4), {})
    finished_update("interrupted")
    fact("interrupted", "initramfs", f"{old} {middle} {new} ")
    started("interrupted", "before", middle)
    started("interrupted", "after", new, "/", "/home", "/boot/efi", "swap")
if present("unpack"):
    equal("unpack", "antes", problems("unpack", 1), {"D4": "full", **UNFINISHED})
    equal("unpack", "resultado", ended_as("unpack", 3), {"R2": "done", "R4": "done", "R5": "done"})
    # O pacote já instalado foi apagado; os que a atualização ainda usa, não.
    verify("unpack", 160 << 20 <= steps("unpack", 3)["R2"]["freed"] < 170 << 20, steps("unpack", 3)["R2"])
    equal("unpack", "depois", {k: v for k, v in problems("unpack", 4).items() if k != "D4"}, {})
    fact("unpack", "audit", "")
    started("unpack", "after", new, "/", "/home")
if present("bootfull"):
    fact("bootfull", "upgrade", "1")  # faltou espaço de verdade
    equal("bootfull", "antes", problems("bootfull", 1), {"D4": "full", **UNFINISHED})
    items = steps("bootfull", 2)["R2"]["items"]
    equal("bootfull", "kernels a remover", [i["kernels"] for i in items if i["id"] == "kernels"], [[old]])
    equal("bootfull", "resultado", ended_as("bootfull", 3), {"R2": "done", "R4": "done", "R5": "done"})
    fact("bootfull", "initramfs", f"{middle} {new} ")
    finished_update("bootfull")
    verify("bootfull", not cases["bootfull"].get("before", "").startswith("started"), "iniciava antes do reparo")
    started("bootfull", "after", new, "/", "/boot", "/home")
if present("fstab"):
    equal("fstab", "antes", problems("fstab", 1), {"D5": "missing"})
    fact("fstab", "before", lambda v: v.startswith("emergency"))
    equal("fstab", "resultado", ended_as("fstab", 3), {"R3": "done", "R4": "done"})
    verify("fstab", steps("fstab", 2)["R4"]["needed"], "o initramfs não veio junto com a troca do resume")
    equal("fstab", "depois", problems("fstab", 4), {})
    fact("fstab", "fstab", FIXED)
    fact("fstab", "resume", "RESUME=UUID=44444444-4444-4444-8444-444444444444")
    fact("fstabundone", "same", "yes")
    equal("fstabagain", "resultado", ended_as("fstabagain", 3), {"R3": "done", "R4": "done"})
    started("fstab", "after", middle, "/", "/home", "/boot/efi", "swap")
if present("fstabpair"):
    equal("fstabpair", "resultado", ended_as("fstabpair", 3), {"R3": "done", "R4": "done", "R5": "done"})
    equal("undofirst", "desfazer oferecido", answer("undofirst", 1)["undo"]["repair"], "R5")
    equal("undosecond", "desfazer oferecido", answer("undosecond", 1)["undo"]["repair"], "R3")
    equal("undosecond", "desfazer", answer("undosecond", 2).get("entryFailed"), False)
    fact("undosecond", "fstab", BROKEN)
    fact("undosecond", "resume", "RESUME=UUID=33333333-3333-4333-8333-333333333333")
if present("choose"):
    refused = steps("choose", 2, "refused")["R3"]
    equal("choose", "motivo", refused["blockers"], ["chooseDisk"])
    equal("choose", "opções", [(c["device"], c["label"]) for c in refused["choices"][0]["candidates"]], [("/dev/vda4", ""), ("/dev/vda6", "antiga")])
    equal("choose", "partição que não é opção", steps("choose", 3, "refused")["R3"]["blockers"], ["chooseDisk"])
    equal("choose", "resultado", ended_as("choose", 5), {"R3": "done"})
    fact("choose", "fstab", GOOD)
    fact("nofile", "fstab", "UUID=11111111-1111-4111-8111-111111111111 / ext4 errors=remount-ro 0 1~UUID=22222222-2222-4222-8222-222222222222 /home ext4 defaults 0 2~"
                            "UUID=ABCD-1234 /boot/efi vfat umask=0077 0 2~UUID=33333333-3333-4333-8333-333333333333 none swap sw 0 0~")
    fact("noroot", "fstab", "proc /proc proc defaults 0 0~UUID=11111111-1111-4111-8111-111111111111 / ext4 errors=remount-ro 0 1~")
    equal("noroot", "depois", problems("noroot", 4), {})
    equal("invalid", "motivo", steps("invalid", 2, "refused")["R3"]["blockers"], ["invalidLines"])
    fact("invalid", "written", "0")
    started("choose", "after", middle, "/")
if present("disk"):
    equal("cancelled", "antes", problems("cancelled", 1), {"D3": "fixable", "D8": "noLoader"})
    equal("cancelled", "pastas", steps("cancelled", 2)["R1"]["folders"], ["/", "/home"])
    equal("cancelled", "resultado", ended_as("cancelled", 3), {"R1": "done", "R4": "done", "R5": "notDone"})
    equal("disk", "antes", problems("disk", 1), {"D8": "noLoader"})
    equal("disk", "resultado", ended_as("disk", 3).get("R5"), "done")
    equal("disk", "depois", problems("disk", 4), {})
    # Danos graves só nos arquivos pessoais não impedem reparar a inicialização.
    equal("homeruined", "R1", steps("homeruined", 2, "refused")["R1"]["blockers"], ["needsAttention"])
    equal("homeruined", "resultado", ended_as("homeruined", 4), {"R5": "done"})
    equal("ruined", "nada possível", (answer("ruined", 2)["plan"], sorted(steps("ruined", 2, "refused"))), ("", ["R1", "R2", "R3", "R4", "R5"]))
    fact("ruined", "written", "0")
if present("everything"):
    equal("everything", "antes", problems("everything", 1), {"D3": "fixable", "D4": "full", "D5": "missing", **UNFINISHED, "D8": "noLoader", "D9": "noEntry"})
    equal("everything", "recomendado", answer("everything", 1).get("recommended"), ["R1", "R2", "R3", "R4", "R5"])
    equal("everything", "resultado", ended_as("everything", 3), {"R1": "done", "R2": "done", "R3": "done", "R4": "done", "R5": "done"})
    equal("everything", "depois", problems("everything", 4), {})
    fact("everything", "fstab", GOOD)
    finished_update("everything")
    verify("everything", not cases["everything"].get("before", "").startswith("started"), "iniciava antes do reparo")
    started("everything", "after", new, "/", "/home", "/boot/efi", "swap")
if present("questions"):
    q = cases["questions"]
    equal("questions", "perguntas", [(x["code"], x["options"]) for x in q["questions"]], [("network", ["retry", "stop"]), ("removePackages", ["remove", "stop"])])
    equal("questions", "pacotes", q["questions"][1]["data"], {"packages": ["teste-quebrado"], "protected": []})
    equal("questions", "respostas inválidas", (answer("questions", 4), answer("questions", 5)), ("E_NO_QUESTION", "E_NO_QUESTION"))
    # Recusar a remoção não impede o reparo seguinte.
    equal("questions", "resultado", ended_as("questions", 3), {"R4": "E_PACKAGES_REFUSED", "R5": "done"})
    equal("closed", "interface encerrada com a pergunta aberta", ended_as("closed", 3), {"R4": "E_NETWORK"})
    fact("closed", "versions", lambda v: "teste-quebrado=1.0" in v)
    equal("removed", "resultado", ended_as("removed", 3), {"R4": "done"})
    fact("removed", "versions", lambda v: "teste-quebrado" not in v and "teste-config=2.0" in v)
if present("failing"):
    # Um pacote com defeito não impede reparar a inicialização.
    equal("failing", "resultado", ended_as("failing", 3), {"R4": "E_PACKAGES", "R5": "done"})
    equal("failing", "pacotes", steps("failing", 3)["R4"]["packages"], ["teste-falha"])
    equal("download", "pergunta", [(x["code"], x["data"]["count"]) for x in cases["download"]["questions"]], [("network", 1)])
    equal("download", "resultado", ended_as("download", 3), {"R4": "done"})
    equal("download", "depois", problems("download", 5), {})
    equal("protected", "resultado", ended_as("protected", 3), {"R4": "E_PACKAGES_PROTECTED"})
    equal("protected", "pacotes", steps("protected", 3)["R4"]["packages"], ["plasma-desktop"])
    started("packages", "after", middle, "/")
if present("killed"):
    fact("killed", "policy", "-rw-r--r-- 0")  # vazio e sem permissão de execução: ninguém o obedece
    equal("recovered", "antes", problems("recovered", 1), UNFINISHED)
    equal("recovered", "depois", problems("recovered", 4), {})
    finished_update("recovered")
    started("killed", "after", new, "/", "/home")
if present("bios"):
    equal("bios", "sem alternativa", {r: s["blockers"] for r, s in steps("bios", 2, "refused").items() if r in ("R4", "R5")}, {"R4": ["depends"], "R5": ["biosSession"]})
    equal("bios", "resultado", ended_as("bios", 4), {"R4": "done", "R5": "done"})
    equal("bios", "depois", problems("bios", 5), {})
    fact("bios", "menu", lambda v: v.endswith(" 1"))  # o Windows continua no menu
    finished_update("bios")
    started("biossession", "after", new, "/", "/home")
if present("space"):
    r2 = steps("space", 2)["R2"]
    equal("space", "itens", [i["id"] for i in r2["items"]], ["packages", "logs"])
    equal("space", "maiores", [p["path"] for p in r2["largest"]], ["ana/Vídeos", "ana/imagem.iso"])
    equal("space", "nada escolhido", steps("space", 3, "refused")["R2"]["blockers"], ["nothingChosen"])
    fact("space", "left", "1 1 /t/home/ana/Vídeos/filme")  # só os logs
    fact("spaceall", "left", "1 0 /t/home/ana/Vídeos/filme")
    equal("spaceall", "resultado", ended_as("spaceall", 3), {"R2": "done"})

if present("advanced"):
    q = cases["advanced"]["questions"]
    equal("advanced", "pergunta", [(x["code"], x["data"].get("protected")) for x in q], [("removePackages", ["plasma-desktop"])])
    equal("advanced", "resultado", ended_as("advanced", 3), {"R4": "done"})
    fact("advanced", "versions", lambda v: "plasma-desktop" not in v)


def reported(name, number):
    text = answer(name, number).get("text", "")
    verify(name, len(text) > 2000 and "== Disks" in text and "e2fsck" in text, f"relatório: {text[:300]!r}")
    # Nem o nome das pessoas, nem o dos arquivos delas, nem o número de série do disco.
    for pattern in (r"\bana\b", r"\bbeto\b", "SERIESECRETA77", "Cartas", "juiz"):
        found = re.search(".*" + pattern + ".*", text)
        verify(name, not found, f"o relatório tem {pattern}: {found and found.group(0)[:300]}")
    verify(name, "[hidden]" in text, "o número de série não foi ocultado")
    return text


if present("password"):
    equal("password", "sem escolher", steps("password", 2, "refused")["R6"]["blockers"], ["chooseUser"])
    equal("password", "root não é opção", steps("password", 3, "refused")["R6"]["blockers"], ["chooseUser"])
    equal("password", "pessoas", steps("password", 4)["R6"]["users"], ["ana", "beto"])
    equal("password", "resposta vazia", answer("password", 6), "E_NO_QUESTION")
    equal("password", "resultado", ended_as("password", 5), {"R6": "done"})
    fact("password", "login", "nova=0 antiga=7 ")
    fact("password", "shadow", "640 0 42 1 +ana:$y$")
    fact("password", "leaks", "processos=0 vigia=ok helper=0 disco=0 live=0")
    fact("password", "kept", "640 0 4 0 1")
    verify("password", cases["password"]["questions"][0].get("secret") is True, "a pergunta não foi marcada como secreta")
    text = reported("password", 8)
    verify("password", "chroot$ /usr/sbin/chpasswd" in text, "o relatório não tem o comando")
    equal("expired", "conta vencida", steps("expired", 3)["R6"].get("expired"), True)
    equal("closedpassword", "interface encerrada", ended_as("closedpassword", 3), {"R6": "E_CANCELLED"})
    equal("denied", "recusada pelo sistema", ended_as("denied", 3), {"R6": "E_PASSWORD_NOT_SET"})
    fact("denied", "login", "nova=0 ")
if present("hibernated"):
    equal("hibernated", "bloqueados", [answer("hibernated", n) for n in (2, 3, 4)], ["E_HIBERNATED"] * 3)
    equal("hibernated", "aviso", answer("hibernated", 5)["warnings"], ["losesSession"])
    equal("hibernated", "lugares", steps("hibernated", 5)["R0"]["places"], ["/swapfile", "/dev/vda5"])
    equal("hibernated", "resultado", ended_as("hibernated", 6), {"R0": "done"})
    equal("hibernated", "depois", problems("hibernated", 7), {})
    fact("hibernated", "swaps", lambda v: v.count('TYPE="swap"') == 2 and 'UUID="33333333-3333-4333-8333-333333333333"' in v and 'LABEL="arquivo" UUID="55555555-5555-4555-8555-555555555555"' in v)
    started("hibernated", "after", middle, "/", "/home", "swap")
if present("forced"):
    equal("forced", "antes", problems("forced", 1), {"D3": "needsAttention"})
    equal("forced", "sem forçar", steps("forced", 2, "refused")["R1"]["blockers"], ["needsAttention"])
    equal("forced", "aviso", answer("forced", 3)["warnings"], ["mayLoseFiles"])
    # O resto do plano espera um novo exame: ninguém sabe ainda o que foi perdido.
    equal("forced", "R5", steps("forced", 3, "refused")["R5"]["blockers"], ["filesystem"])
    equal("forced", "comandos", steps("forced", 3)["R1"]["commands"], ["/usr/sbin/e2fsck -f -y /dev/vda2", "/usr/sbin/e2fsck -f -y /dev/vda4"])
    equal("forced", "resultado", ended_as("forced", 4), {"R1": "done"})
    reported("forced", 5)
    equal("forced", "depois", problems("forced", 6), {})
    fact("forced", "found", "guardado segredo ")
    started("forced", "after", middle, "/", "/home")

for failure in failures:
    print("FALHA", failure[:1200])
sys.exit(bool(failures))
