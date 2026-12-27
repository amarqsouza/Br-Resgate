#!/usr/bin/env python3
"""Inicia a VM e digita a senha do disco sempre que o GRUB ou o initramfs a pedem.

Uso: type-password.py <senha> <comando do QEMU...>

No fim escreve "@@typed|grub=N initramfs=N". Desiste assim que o início falha.
"""
import os, re, select, subprocess, sys, time

password = sys.argv[1].encode()
vm = subprocess.Popen(sys.argv[2:], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
ASKS = {"grub": (rb"Enter passphrase for", b"\r"), "initramfs": (rb"Please unlock disk", b"\n"),
        "systemd": (rb"Please enter passphrase for disk", b"\n")}
FAILED = re.compile(rb"grub rescue>|grub> |\(initramfs\) |Attempt to decrypt master key failed.*\n.*\n.*rescue", re.S)
typed = dict.fromkeys(ASKS, 0)
pending = b""
while True:
    ready, _, _ = select.select([vm.stdout], [], [], 1)
    if not ready:
        if vm.poll() is not None:
            break
        continue
    data = os.read(vm.stdout.fileno(), 65536)
    if not data:
        break
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()
    pending = (pending + data)[-20000:]
    for name, (question, enter) in ASKS.items():
        found = re.search(question, pending)
        if found and typed[name] < 5:
            typed[name] += 1
            pending = pending[found.end():]
            time.sleep(0.5)
            vm.stdin.write(password + enter)
            vm.stdin.flush()
    if FAILED.search(pending):
        vm.terminate()
        break
vm.wait()
print("\n@@typed|" + " ".join(f"{name}={count}" for name, count in typed.items()))
