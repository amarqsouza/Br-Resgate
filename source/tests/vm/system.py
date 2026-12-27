#!/usr/bin/env python3
"""Monta um Br OS mínimo, mas de verdade, com os pacotes deste computador: dpkg,
APT, initramfs-tools, systemd, GRUB e três kernels, com os scripts de cada pacote.

Uso: system.py <system.tar> <pasta do repositório> [pacote.deb...]

O repositório local tem as versões novas que o "apt-get dist-upgrade" do teste vai
instalar. Só lê este computador; não precisa de root nem de rede. Os pacotes de
teste começam com "teste-". Os pacotes .deb indicados entram instalados e também no
repositório: são os que este computador não tem.
"""
import hashlib, io, os, re, shutil, subprocess, sys, tarfile, tempfile

OUTPUT, REPO, DEBS = sys.argv[1], sys.argv[2], sys.argv[3:]
INFO = "/var/lib/dpkg/info/"
KERNELS = sorted((n[8:] for n in os.listdir("/boot") if n.startswith("vmlinuz-")
                  and os.path.isdir("/usr/lib/modules/" + n[8:])), key=lambda v: [int(x) if x.isdigit() else x for x in re.split(r"(\d+)", v)])[-3:]
MODULES = ["virtio_pci", "virtio_blk", "ext4", "vfat", "nls_cp437", "nls_ascii", "nls_iso8859-1", "nls_utf8", "efivarfs", "ahci", "sd_mod"]
ROOTS = ["apt", "initramfs-tools", "grub-efi-amd64", "shim-signed", "efibootmgr", "os-prober", "systemd", "systemd-sysv", "udev", "dbus", "busybox",
         "kmod", "e2fsprogs", "dosfstools", "locales", "zstd", "fdisk", "grub-efi-amd64-signed"]
SKIP = re.compile(r"^/usr/share/(doc|man|info|locale(?!/pt_BR/)|i18n|bash-completion|zoneinfo|perl/5[^/]*/(unicore|pod)|grub/themes)/|^/usr/lib/modules/|^/usr/lib/debug|^/boot/")

if DEBS:
    # Para abrir um disco criptografado ao iniciar.
    MODULES += ["dm_mod", "dm_crypt", "xts", "ecb", "essiv", "algif_skcipher", "aesni_intel", "sha256_generic", "cryptd"]

if len(KERNELS) < 3:
    sys.exit("system.py: são precisos três kernels instalados neste computador")


def paragraphs(text):
    for block in text.split("\n\n"):
        fields, key = {}, None
        for line in block.split("\n"):
            if line[:1] in (" ", "\t"):
                if key:
                    fields[key] += "\n" + line
            elif ":" in line:
                key, value = line.split(":", 1)
                fields[key] = value.strip()
        if fields:
            yield fields


installed, provides = {}, {}
for p in paragraphs(open("/var/lib/dpkg/status", encoding="utf-8").read()):
    if p.get("Status") == "install ok installed" and p["Architecture"] in ("amd64", "all"):
        installed[p["Package"]] = p
        for name in p.get("Provides", "").split(","):
            provides.setdefault(name.strip().split(" ")[0], p["Package"])


def closure(roots):
    chosen, todo = {}, list(roots)
    while todo:
        name = todo.pop()
        if name in chosen:
            continue
        chosen[name] = p = installed[name]
        for group in (p.get("Pre-Depends", "") + "," + p.get("Depends", "")).split(","):
            names = [a.strip().split(" ")[0].split(":")[0] for a in group.split("|") if a.strip()]
            pick = next((n for n in names if n in installed), None) or next((provides[n] for n in names if n in provides), None)
            if names and pick:
                todo.append(pick)
    return chosen


def info_files(name):
    for prefix in (name + ":amd64.", name + "."):
        found = [f for f in os.listdir(INFO) if f.startswith(prefix)]
        if any(f == prefix + "list" for f in found):
            return prefix, found
    sys.exit(f"system.py: {name} sem lista de arquivos")


def files_of(name):
    prefix, _ = info_files(name)
    return [line for line in open(INFO + prefix + "list", encoding="utf-8").read().split("\n") if line and line != "/."]


def modules_of(version):
    """Só os módulos de que a VM precisa, para o initramfs ficar pronto em segundos."""
    paths = set()
    for module in MODULES:
        out = subprocess.run(["/usr/sbin/modprobe", "-S", version, "--show-depends", module], capture_output=True, text=True).stdout
        paths.update(os.path.realpath(l.split()[1]) for l in out.split("\n") if l.startswith("insmod"))
    base = f"/usr/lib/modules/{version}/"
    paths.update(base + n for n in ("modules.order", "modules.builtin", "modules.builtin.modinfo"))
    return sorted(p for p in paths if os.path.exists(p))


def image_files(version):
    return [f"/boot/{n}-{version}" for n in ("vmlinuz", "config") if os.path.exists(f"/boot/{n}-{version}")] + modules_of(version)


def image(version):
    return "linux-image-" + version


def paragraph(p, **changes):
    p = {**p, **changes}
    return "".join(f"{k}: {v}\n" for k, v in p.items() if v is not None)


# ---- repositório: pacotes .deb com a versão nova
work = tempfile.mkdtemp()
os.makedirs(REPO)
index = []


def build(name, version, files=(), scripts=None, data=None, conffiles=(), **fields):
    """files: caminhos copiados deste computador; data: conteúdo criado para o teste."""
    root = f"{work}/{name}_{version}"
    os.makedirs(root + "/DEBIAN")
    for path in files:
        os.makedirs(root + os.path.dirname(path), exist_ok=True)
        shutil.copy(path, root + path)
    for path, content in (data or {}).items():
        os.makedirs(root + os.path.dirname(path), exist_ok=True)
        with open(root + path, "w") as f:
            f.write(content)
    for script, content in (scripts or {}).items():
        with open(f"{root}/DEBIAN/{script}", "w") as f:
            f.write(content)
        os.chmod(f"{root}/DEBIAN/{script}", 0o755)
    if conffiles:
        with open(root + "/DEBIAN/conffiles", "w") as f:
            f.write("".join(c + "\n" for c in conffiles))
    control = {"Package": name, "Version": version, "Architecture": "amd64", "Maintainer": "Teste <teste@localhost>", "Description": "pacote de teste"}
    control.update({k.replace("_", "-"): v for k, v in fields.items()})
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(root) for f in fs)
    control["Installed-Size"] = str(size // 1024 + 1)
    with open(root + "/DEBIAN/control", "w") as f:
        f.write(paragraph(control))
    file = f"{name}_{version.replace(':', '%3a')}_{control['Architecture']}.deb"
    subprocess.run(["dpkg-deb", "--root-owner-group", "-Znone", "--build", root, f"{REPO}/{file}"], check=True, stdout=subprocess.DEVNULL)
    content = open(f"{REPO}/{file}", "rb").read()
    index.append(paragraph(control, Filename=f"./{file}", Size=len(content), SHA256=hashlib.sha256(content).hexdigest()))


def scripts_of(name):
    prefix, found = info_files(name)
    return {f[len(prefix):]: open(INFO + f).read() for f in found if f[len(prefix):] in ("preinst", "postinst", "prerm", "postrm", "triggers", "config", "templates")}


def control_of(name, *keep):
    return {k.replace("-", "_"): v for k, v in installed[name].items() if k in keep}


new = KERNELS[2]
build(image(new), installed[image(new)]["Version"], image_files(new), scripts_of(image(new)), **control_of(image(new), "Depends", "Section"))
build("linux-image-amd64", installed["linux-image-amd64"]["Version"], Depends=image(new), Section="metapackages")
# Um script que espera, para a atualização ser interrompida enquanto ele roda.
WAIT = '#!/bin/sh\nset -e\nif [ -e /run/teste-espera-%s ]; then touch /run/teste-esperando; sleep 300; fi\n'
build("teste-lento", "2.0", data={"/usr/share/teste-lento": "novo\n"}, scripts={"postinst": WAIT % "configurar", "preinst": WAIT % "desempacotar"})
build("teste-config", "2.0", data={"/etc/teste.conf": "valor=novo\n", "/usr/share/teste-config": "novo\n"}, conffiles=["/etc/teste.conf"], Depends="teste-lento (>= 2.0)")
SERVICE = '#!/bin/sh\nset -e\ninvoke-rc.d teste-servico restart\necho "$DEBIAN_FRONTEND" >/var/lib/teste-frontend\ncat /etc/resolv.conf >/var/lib/teste-dns\n'
build("teste-servico", "2.0", data={"/etc/init.d/teste-servico": "#!/bin/sh\n### BEGIN INIT INFO\n# Provides: teste-servico\n# Required-Start:\n# Required-Stop:\n# Default-Start: 2 3 4 5\n# Default-Stop: 0 1 6\n### END INIT INFO\ntouch /var/lib/teste-servico-iniciou\n"},
      scripts={"postinst": SERVICE}, Depends="teste-lento")
build("teste-novo", "1.0", data={"/usr/share/teste-novo": "novo\n"})
# O GRUB, com o script que o instala na partição EFI ao ser configurado.
grub = installed["grub-efi-amd64"]
build("grub-efi-amd64", grub["Version"] + "+teste1", scripts=scripts_of("grub-efi-amd64"), **control_of("grub-efi-amd64", "Depends", "Provides", "Section"))
for deb in DEBS:
    name = os.path.basename(deb).replace("%3a", "_")
    shutil.copy(deb, f"{REPO}/{name}")
    content = open(deb, "rb").read()
    index.append(subprocess.run(["dpkg-deb", "-f", deb], check=True, capture_output=True, text=True).stdout
                 + f"Filename: ./{name}\nSize: {len(content)}\nSHA256: {hashlib.sha256(content).hexdigest()}\n")
with open(REPO + "/Packages", "w") as f:
    f.write("\n".join(index))
# Fora do índice, para casos específicos.
build("teste-quebrado", "1.0", Depends="teste-inexistente")
build("plasma-desktop", "1.0", Depends="teste-inexistente")
build("teste-falha", "1.0", scripts={"postinst": "#!/bin/sh\necho falhou >&2\nexit 1\n"})
build("teste-dependente", "1.0", Depends="teste-novo")

# ---- sistema instalado: tudo na versão antiga
packages = closure([n for n, p in installed.items() if p.get("Essential") == "yes"] + ROOTS + (["cryptsetup-bin", "debconf"] if DEBS else []) + [image(k) for k in (KERNELS[1:2] if DEBS else KERNELS[:2])])
packages.pop(image(new), None)
if DEBS:
    packages.pop(image(KERNELS[0]), None)
status = [paragraph(p) for p in packages.values()]
status.append(paragraph(installed["linux-image-amd64"], Version=installed[image(KERNELS[1])]["Version"], Depends=image(KERNELS[1])))
extra = {}
for name, data, conffile, fields in (
        ("teste-lento", {"/usr/share/teste-lento": "antigo\n"}, None, {}),
        ("teste-config", {"/etc/teste.conf": "valor=do usuario\n", "/usr/share/teste-config": "antigo\n"}, "/etc/teste.conf", {"Depends": "teste-lento"}),
        ("teste-servico", {"/usr/share/teste-servico": "antigo\n"}, None, {})):
    p = {"Package": name, "Status": "install ok installed", "Maintainer": "Teste <teste@localhost>", "Architecture": "amd64", "Version": "1.0", **fields}
    if conffile:
        p["Conffiles"] = f"\n {conffile} {hashlib.md5(b'valor=antigo' + bytes([10])).hexdigest()}"
    p["Description"] = "pacote de teste"
    status.append(paragraph(p))
    extra.update(data)
    folders = set()
    for f in data:
        while f.count("/") > 1:
            f = os.path.dirname(f)
            folders.add(f)
    extra[f"{INFO}{name}.list"] = "/.\n" + "".join(f + "\n" for f in sorted(folders | set(data)))
    extra[f"{INFO}{name}.md5sums"] = ""
    if conffile:
        extra[f"{INFO}{name}.conffiles"] = conffile + "\n"
deb_folder = f"{work}/debs"
for deb in DEBS:
    # Já configurado: só os scripts que o dpkg guarda, e não o postinst.
    control = subprocess.run(["dpkg-deb", "-f", deb], check=True, capture_output=True, text=True).stdout
    name = re.search(r"^Package: (.*)$", control, re.M).group(1)
    subprocess.run(["dpkg-deb", "-x", deb, deb_folder], check=True)
    subprocess.run(["dpkg-deb", "-e", deb, f"{work}/control-{name}"], check=True)
    conffiles = ""
    for script in os.listdir(f"{work}/control-{name}"):
        if script != "control":
            extra[f"{INFO}{name}.{script}"] = open(f"{work}/control-{name}/{script}", encoding="utf-8").read()
        if script == "conffiles":
            conffiles = "Conffiles:\n" + "".join(f" {c} {hashlib.md5(open(deb_folder + c, 'rb').read()).hexdigest()}\n"
                                                 for c in open(f"{work}/control-{name}/{script}").read().split())
    listed = subprocess.run(["dpkg-deb", "--fsys-tarfile", deb], check=True, capture_output=True).stdout
    with tarfile.open(fileobj=io.BytesIO(listed)) as archive:
        members = [m.name.lstrip(".").rstrip("/") or "/." for m in archive.getmembers()]
    extra[f"{INFO}{name}.list"] = "".join(m + "\n" for m in members)
    status.append(control.replace(f"Package: {name}\n", f"Package: {name}\nStatus: install ok installed\n") + conffiles)
extra[f"{INFO}linux-image-amd64.list"] = "/.\n"
extra[f"{INFO}linux-image-amd64.md5sums"] = ""
extra["/var/lib/dpkg/status"] = "\n".join(status)

paths = set()
for name in packages:
    if name.startswith("linux-image-6"):
        files = image_files(name[12:])
        paths.update(files)
        extra[f"{INFO}{name}.list"] = "/.\n" + "".join(f + "\n" for f in ["/boot", "/usr", "/usr/lib", "/usr/lib/modules", *files])
    else:
        paths.update(f for f in files_of(name) if not SKIP.search(f + "/") and os.path.lexists(f))
    paths.update(INFO + f for f in info_files(name)[1] if INFO + f not in extra)
paths.update(["/var/lib/dpkg/info/format", "/usr/lib/locale/locale-archive"])
# Alternativas (awk, por exemplo) que apontam para algo que existe no sistema.
for name in os.listdir("/etc/alternatives"):
    link, record = "/etc/alternatives/" + name, "/var/lib/dpkg/alternatives/" + name
    if os.path.islink(link) and os.readlink(link) in paths:
        paths.add(link)
        if os.path.exists(record):
            master = open(record).read().split("\n")[1]
            if os.path.islink(master):
                paths.update([master, record])
known = set(packages) | {"linux-image-amd64"}
for name in os.listdir("/var/lib/dpkg/triggers"):
    if name in ("Lock", "Unincorp"):
        continue
    lines = [l for l in open("/var/lib/dpkg/triggers/" + name).read().split("\n") if l]
    kept = [l for l in lines if re.split(r"[/:]", l.split(" ")[-1])[0] in known]
    if kept:
        extra["/var/lib/dpkg/triggers/" + name] = "".join(l + "\n" for l in kept)

system_users = [l for l in open("/etc/passwd") if int(l.split(":")[2]) < 1000 or l.startswith("nobody:")]
groups = [l for l in open("/etc/group") if int(l.split(":")[2]) < 1000 or l.startswith("nogroup:")]
extra.update({
    "/etc/passwd": "".join(system_users) + "ana:x:1000:1000::/home/ana:/bin/bash\n",
    "/etc/group": "".join(re.sub(r":[^:]*\n$", ":\n", g) for g in groups) + "ana:x:1000:\n",
    "/etc/os-release": 'NAME="Br OS"\nID=bros\nVERSION_ID="13"\nVERSION="13 (dira)"\nPRETTY_NAME="Br OS 13"\n',
    "/etc/hostname": "teste\n",
    "/etc/shadow": "root:*:20000:0:99999:7:::\nana:!:20000:0:99999:7:::\n",
    # Como o pam-auth-update deixa em uma instalação comum.
    "/etc/pam.d/common-password": "password [success=1 default=ignore] pam_unix.so obscure yescrypt\npassword requisite pam_deny.so\npassword required pam_permit.so\n",
    "/etc/pam.d/common-auth": "auth [success=1 default=ignore] pam_unix.so nullok\nauth requisite pam_deny.so\nauth required pam_permit.so\n",
    "/etc/pam.d/common-account": "account [success=1 new_authtok_reqd=done default=ignore] pam_unix.so\naccount requisite pam_deny.so\naccount required pam_permit.so\n",
    "/etc/pam.d/common-session": "session required pam_permit.so\nsession required pam_unix.so\n",
    "/etc/default/locale": "LANG=pt_BR.UTF-8\n",
    # Como no Br OS: o pacote do GRUB deduz daqui a pasta "br", que não é a do instalador.
    "/etc/default/grub": "GRUB_DEFAULT=0\nGRUB_TIMEOUT=1\nGRUB_DISTRIBUTOR='Br OS'\nGRUB_CMDLINE_LINUX_DEFAULT=\"quiet\"\nGRUB_CMDLINE_LINUX=\"console=ttyS0 panic=-1\"\nGRUB_DISABLE_OS_PROBER=false\nGRUB_TERMINAL=console\n",
    "/etc/apt/sources.list": "deb [trusted=yes] http://127.0.0.1:8000/ ./\n",
    "/etc/apt/apt.conf.d/99teste": 'Acquire::Languages "none";\n',
    "/home/ana/arquivo": "pessoal\n",
    "/etc/machine-id": "0123456789abcdef0123456789abcdef\n",
    "/etc/systemd/system.conf.d/teste.conf": "[Manager]\nDefaultDeviceTimeoutSec=4s\nDefaultTimeoutStartSec=20s\n",
    # Chega aqui quem montou todos os discos do fstab. Quem não montou vai para a emergência.
    "/etc/systemd/system/teste.service": "[Unit]\nDescription=teste\nAfter=local-fs.target swap.target\n[Service]\nType=oneshot\nExecStart=/usr/local/sbin/teste started\n",
    "/etc/systemd/system/emergency.service": "[Unit]\nDescription=emergencia\nDefaultDependencies=no\n[Service]\nType=oneshot\nExecStart=/usr/local/sbin/teste emergency\n",
    "/usr/local/sbin/teste": '''#!/bin/sh
firmware=bios
if [ -d /sys/firmware/efi ]; then
    firmware=uefi
    [ "$(tail -c1 /sys/firmware/efi/efivars/SecureBoot-* 2>/dev/null | od -An -tu1 | tr -d ' ')" = 1 ] && firmware=secure
fi
mounts="$(awk '$2 ~ "^/(boot|home|var|$)" {printf "%s ", $2}' /proc/mounts)$(awk 'NR>1 {printf "swap "}' /proc/swaps)"
echo "@@$1|$firmware|$(uname -r)|$mounts" >/dev/ttyS0
sync; systemctl poweroff --force --force
''',
})
links = {"/etc/systemd/system/default.target": "/usr/lib/systemd/system/multi-user.target",
         "/etc/systemd/system/multi-user.target.wants/teste.service": "/etc/systemd/system/teste.service",
         "/etc/systemd/system/getty.target": "/dev/null",
         "/etc/systemd/system/systemd-networkd-wait-online.service": "/dev/null",
         "/etc/resolv.conf": "/run/NetworkManager/resolv.conf", "/etc/mtab": "../proc/self/mounts"}
empty = ["/boot/efi", "/boot/grub", "/home", "/proc", "/sys", "/dev", "/run", "/tmp", "/root", "/mnt", "/media", "/var/lib/dpkg/updates", "/var/lib/dpkg/triggers", "/var/lib/dpkg/parts",
         "/var/lib/apt/lists/partial", "/var/cache/apt/archives/partial", "/var/log/apt", "/var/backups", "/var/tmp", "/var/lib/grub/ucf", "/var/lib/systemd", "/etc/apt/preferences.d", "/etc/apt/trusted.gpg.d"]

listing = f"{work}/files"
with open(listing, "w") as f:
    f.write("".join(p + "\n" for p in sorted(paths) if p not in extra and p not in links and os.path.lexists(p)
                    and (os.path.islink(p) or os.access(p, os.R_OK))))
# As ligações /bin, /lib… são de um pacote. Dono root, como em um sistema de verdade.
subprocess.run(["tar", "-cPf", OUTPUT, "--no-recursion", "--hard-dereference", "--owner=0", "--group=0", "--numeric-owner", "-T", listing], check=True)
with tarfile.open(OUTPUT, "a") as tar:
    def add(path, kind, content=b"", mode=0o644, target=""):
        entry = tarfile.TarInfo(path.lstrip("/"))
        entry.type, entry.mode, entry.size, entry.linkname = kind, mode, len(content), target
        tar.addfile(entry, io.BytesIO(content))
    for path in empty:
        add(path, tarfile.DIRTYPE, mode=0o1777 if path.endswith("tmp") else 0o755)
    for path in ("/var/lib/dpkg/triggers/Unincorp", "/var/lib/dpkg/available", "/var/lib/dpkg/diversions", "/var/lib/dpkg/statoverride"):
        add(path, tarfile.REGTYPE)
    for path, content in extra.items():
        add(path, tarfile.REGTYPE, content.encode(), 0o755 if "/sbin/" in path or "/init.d/" in path or path.endswith(("inst", "rm")) else 0o644)
    for path, target in links.items():
        add(path, tarfile.SYMTYPE, target=target)
    if DEBS:
        def owner(entry):
            entry.uid = entry.gid = 0
            entry.uname = entry.gname = ""
            return entry if not SKIP.search("/" + entry.name + "/") and not entry.isdir() else None
        for folder, _, names in os.walk(deb_folder):
            for name in names:
                path = os.path.join(folder, name)
                # /lib e /sbin são ligações para /usr no sistema.
                target = re.sub(r"^(lib|bin|sbin)/", r"usr/\1/", os.path.relpath(path, deb_folder))
                tar.add(path, target, filter=owner)
shutil.rmtree(work)
print(f"{len(known)} pacotes, {os.path.getsize(OUTPUT) >> 20} MiB, kernels {' '.join(KERNELS)}")
