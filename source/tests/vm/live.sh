#!/usr/bin/env bash
# Testa o programa em uma sessão live com Plasma, em uma VM: o caminho inteiro da ISO,
# menos gerar a ISO (specs.md, seções 3 e 10).
#
#   1. roda o deploy.sh em um chroot, como root e sem modo gráfico;
#   2. inicia a sessão do usuário da live, com a regra do polkit que o live-config cria;
#   3. confere o atalho na área de trabalho e o helper pelo pkexec, sem senha;
#   4. abre o programa pelo atalho, procura sistemas e troca o idioma, pelo teclado;
#   5. roda o Calamares deste computador só com o passo que remove o programa.
#
# A VM usa o /usr, o /etc e a lista de pacotes deste computador, só para leitura, por
# baixo de uma camada na memória. Não vê a pasta pessoal nem a rede. Precisa do Br OS
# com Plasma e do calamares.
#
# Uso: source/tests/vm/live.sh [pasta para as imagens da tela]

set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

SHOTS="${1:-}"
[[ -z "$SHOTS" ]] || { mkdir -p "$SHOTS"; SHOTS="$(cd -- "$SHOTS" && pwd)"; }
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
require qemu-system-x86_64 busybox cpio socat calamares plasmashell kioclient sddm
[[ -x "$ROOT/dist/deploy.sh" ]] || die "dist/ não encontrado"

EXTRA_FILES="$WORK/extra"
mkdir -p "$EXTRA_FILES/probe"
cp -r "$ROOT/dist" "$EXTRA_FILES/probe/dist"
cp "$HERE/live-guest.sh" "$EXTRA_FILES/probe/guest.sh"
build_initramfs "$ROOT/dist/libexec/br-resgate-helper" "$HERE/live-init.sh" \
    "virtio_pci virtio_blk ext4 dm_mod dm_crypt xts aesni_intel 9p 9pnet_virtio overlay virtio_gpu virtio_input" dmsetup

truncate -s 256M "$WORK/disk"
timeout "${VM_TIMEOUT:-150}" qemu-system-x86_64 -accel kvm -accel tcg -cpu max -smp 10 -m 6144 -no-reboot -nic none \
    -display none -vga none -device virtio-vga,xres=1280,yres=800 -serial "file:$WORK/serial" -monitor "unix:$WORK/monitor,server,nowait" \
    -virtfs local,path=/usr,mount_tag=usr,security_model=none,readonly=on,multidevs=remap \
    -virtfs local,path=/etc,mount_tag=etc,security_model=none,readonly=on,multidevs=remap \
    -virtfs local,path=/var/lib/dpkg,mount_tag=dpkg,security_model=none,readonly=on,multidevs=remap \
    -drive "file=$WORK/disk,format=raw,if=virtio,cache=unsafe" \
    -kernel "$KERNEL" -initrd "$WORK/initrd" -append "boot=live console=ttyS0 quiet panic=-1 systemd.show_status=0 apparmor=0" </dev/null >"$WORK/qemu" 2>&1 &
vm=$!

# A VM pede: "@@shot|nome" é uma imagem da tela, "@@keys|a b" são teclas.
# Uma conexão só, do começo ao fim: com uma por tecla, o QEMU às vezes perde a última.
mkfifo "$WORK/commands"
socat - "unix-connect:$WORK/monitor,retry=100,interval=0.1" <"$WORK/commands" >"$WORK/monitor.log" 2>&1 &
exec 9>"$WORK/commands"
monitor() { printf '%s\n' "$1" >&9 2>/dev/null || true; }
done_lines=0
while kill -0 "$vm" 2>/dev/null; do
    mapfile -t lines < <(grep -a '^@@' "$WORK/serial" 2>/dev/null | tr -d '\r')
    for ((; done_lines < ${#lines[@]}; done_lines++)); do
        IFS='|' read -r kind value _ <<<"${lines[done_lines]#@@}"
        case "$kind" in
            shot) monitor "screendump $WORK/$value.ppm" ;;
            keys) for key in $value; do monitor "sendkey $key"; sleep 0.15; done ;;
        esac
    done
    sleep 0.2
done
wait "$vm" || true
exec 9>&-

if [[ -n "$SHOTS" ]]; then
    for image in "$WORK"/*.ppm; do [[ -e "$image" ]] && python3 -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2])' "$image" "$SHOTS/$(basename "$image" .ppm).png"; done
    cp "$WORK/serial" "$SHOTS/serial.txt"
fi

failures=0
expect() { # <descrição> <linha exata, sem o @@>
    if grep -aqxF "@@$2" <(tr -d '\r' <"$WORK/serial"); then printf 'ok    %s\n' "$1"; else printf 'FALHA %s\n' "$1"; failures=$((failures + 1)); fi
}
expect "discos de teste criados" "disks|ok"
expect "deploy.sh no chroot, sem modo gráfico" "deploy|0"
expect "deploy.sh acrescentou o passo ao Calamares" "calamares-step|yes"
expect "atalho na área de trabalho, executável" "shortcut|yes"
expect "sessão local e ativa" "session|yes|no"
expect "helper autorizado sem senha pelo polkit da live" "pkexec|allowed"
expect "sem a regra da live, o helper é recusado" "pkexec-without-rule|refused"
expect "o programa abre pelo atalho" "window|yes"
expect "o programa pede a busca ao helper" "helper|yes"
expect "o disco criptografado abre com a senha digitada" "unlocked|yes"
expect "e é trancado quando o programa fecha" "locked|yes"
expect "a troca de idioma abre o programa em português" "language|pt_BR"
expect "e outra troca abre em chinês" "second-language|zh_CN"
# As cores também: um ponto do meio da janela, na imagem (P6, 1280×800, cabeçalho de 16 bytes).
for image in portuguese chinese; do
    level="$(od -An -tu1 -j$((16 + (400 * 1280 + 640) * 3)) -N1 "$WORK/$image.ppm" 2>/dev/null || echo 255)"
    if (( level < 100 )); then echo "ok    cores escuras depois da troca ($image)"; else echo "FALHA cores escuras depois da troca ($image: $level)"; failures=$((failures + 1)); fi
done
expect "as cores escuras são aplicadas e guardadas" "colors|dark"
expect "o sistema instalado começa com o programa" "target-before|yes"
expect "o Calamares roda o passo da remoção" "calamares|0"
expect "nada do programa fica no sistema instalado" "target|"
expect "na live o programa continua" "live|yes"
if (( failures )); then grep -a '^@@\|^##' "$WORK/serial" | tail -60; tail -5 "$WORK/qemu"; exit 1; fi
echo "OK (live)"
