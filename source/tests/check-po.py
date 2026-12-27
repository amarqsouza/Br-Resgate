#!/usr/bin/env python3
"""Confere as traduções (specs.md, seção 9.1). Roda no build.sh, antes de compilar os .po.

Uso: check-po.py <pasta po>                      confere todos os idiomas
     check-po.py <pasta po> --warnings <idioma>  lista os avisos a revisar por um falante nativo

Acusa o que o msgfmt não vê: texto sem tradução, marcador %1 que falta ou sobra, tecla de
atalho, quebra de linha, reticências, botão citado com outro nome e estado da tradução.
"""
import glob, os, re, subprocess, sys

PO = sys.argv[1]
problems = []


def join(text):
    return "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', text))


def entries(path):
    text = subprocess.run(["msgcat", "--no-wrap", path], capture_output=True, text=True, check=True).stdout
    for block in text.split("\n\n"):
        fields, current = {}, None
        for line in block.split("\n"):
            if line.startswith("#"):
                continue
            match = re.match(r'(msgctxt|msgid_plural|msgid|msgstr(?:\[\d\])?) (".*")$', line)
            if match:
                current = match.group(1)
                fields[current] = join(match.group(2))
            elif line.startswith('"') and current:
                fields[current] += join(line)
        if fields.get("msgid"):
            yield (fields.get("msgctxt", ""), fields["msgid"]), fields


def compare(language, key, source, translated, plural):
    where = f"{language}: {source[:60]!r}"
    if not translated:
        problems.append(f"{where}: sem tradução")
        return
    wanted, found = sorted(re.findall(r"%\d", source)), sorted(re.findall(r"%\d", translated))
    # No singular, "um arquivo" dispensa o número.
    if wanted != found and not (plural and sorted(found + ["%1"]) == wanted):
        problems.append(f"{where}: marcadores {found}, esperado {wanted}")
    if len(re.findall(r"&(?=\w)", source)) != len(re.findall(r"&(?=\w)", translated)):
        problems.append(f"{where}: tecla de atalho")
    if source.count("\\n") != translated.count("\\n"):
        problems.append(f"{where}: quebra de linha")
    if source.endswith("…") != translated.endswith(("…", "……")):
        problems.append(f"{where}: reticências no fim")
    if translated != translated.strip() or "  " in translated:
        problems.append(f"{where}: espaço sobrando")
    if (source[-1] == ":") != (translated.rstrip()[-1] in ":：") and "%1" not in source[-3:]:
        problems.append(f"{where}: dois-pontos no fim")


def list_warnings(language):
    # Os avisos são os textos que o programa passa para o Texts::careful().
    catalog = dict(entries(os.path.join(PO, language, "br-resgate.po")))
    text = r'"((?:[^"\\\\]|\\\\.)*)"'
    number = 0
    for path in sorted(glob.glob(os.path.join(PO, "..", "app", "*.cpp"))):
        with open(path, encoding="utf-8") as source:
            for context, original in re.findall(rf"careful\(ki18ncp?\({text}, {text}", source.read()):
                fields = catalog[(context, original)]
                number += 1
                print(f"{number}. {fields.get('msgid_plural', original)}")
                for name, translated in fields.items():
                    if name.startswith("msgstr"):
                        print(f"   {translated}")
                print()


if sys.argv[2:3] == ["--warnings"]:
    list_warnings(sys.argv[3])
    sys.exit(0)

template = dict(entries(os.path.join(PO, "br-resgate.pot")))
state = next(key for key in template if key[0].startswith("state of this translation"))
undo = next(key for key in template if key[1] == "Undo the Last Repair…")
quoting = next(key for key in template if "use “Undo the Last Repair”" in key[1])
for language in sorted(os.listdir(PO)):
    path = os.path.join(PO, language, "br-resgate.po")
    if not os.path.isfile(path):
        continue
    catalog = dict(entries(path))
    for key, fields in template.items():
        if key not in catalog:
            problems.append(f"{language}: {key[1][:60]!r}: não está no arquivo")
            continue
        found = catalog[key]
        for name, text in found.items():
            if name == "msgstr" or name == "msgstr[0]" and "msgstr[1]" not in found:
                compare(language, key, fields.get("msgid_plural", key[1]), text, False)
            elif name.startswith("msgstr["):
                compare(language, key, fields["msgid_plural"], text, name == "msgstr[0]")
    if all(key in catalog for key in (state, undo, quoting)):
        if catalog[state]["msgstr"] not in ("pending", "reviewed"):
            problems.append(f"{language}: o estado da tradução deve ser pending ou reviewed")
        # O texto manda usar um botão: o nome tem de ser o do botão.
        if catalog[undo]["msgstr"].rstrip("…") not in catalog[quoting]["msgstr"]:
            problems.append(f"{language}: o botão de desfazer é citado com outro nome")
        # Duas teclas iguais na mesma tela: a segunda não funciona.
        for screen in (["&Advanced mode", "&Language:", "&Colors:"], ["&Advanced mode", "&User:", "&New password:", "&Repeat the password:"], ["&Advanced mode", "&Startup partition:"], ["&Advanced mode", "&USB drive for the safety copy:"], ["&Advanced mode", "Copy &to:"]):
            keys = [re.search(r"&(\w)", fields["msgstr"]) for key, fields in catalog.items() if key[1] in screen]
            letters = [match.group(1).lower() for match in keys if match]
            if len(set(letters)) != len(letters):
                problems.append(f"{language}: teclas de atalho repetidas em {screen}: {letters}")
for problem in problems:
    print("FALHA", problem)
sys.exit(bool(problems))
