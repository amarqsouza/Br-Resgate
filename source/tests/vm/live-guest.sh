#!/bin/bash
# Dentro da sessão Plasma da VM do live.sh, como o usuário da live.
exec 2>/tmp/probe-errors
sudo chmod 666 /dev/ttyS0
say() { printf '\n@@%s\n##%ss %s\n' "$*" "$(cut -d' ' -f1 /proc/uptime)" "$1" >/dev/ttyS0; }
# until_ok <segundos> <comando...>
until_ok() { local n=$(( $1 * 5 )); shift; until "$@" >/dev/null 2>&1; do (( n-- > 0 )) || return 1; sleep 0.2; done; }
finish() { sed 's/^/##probe: /' /tmp/probe-errors | tail -30 >/dev/ttyS0; sudo journalctl -b -p warning --no-pager -n 40 -o cat | sed 's/^/##journal: /' >/dev/ttyS0; sync; sudo systemctl poweroff -ff; }
trap finish EXIT

say "locale|$(locale 2>/dev/null | grep -E 'LANG|MESSAGES|ALL' | tr '\n' ' ')"
shortcut="$(xdg-user-dir DESKTOP)/com.br_os.resgate.desktop"
until_ok 40 test -x "$shortcut" && say "shortcut|yes"
say "session|$(loginctl show-session "$XDG_SESSION_ID" -p Active --value)|$(loginctl show-session "$XDG_SESSION_ID" -p Remote --value)"

# O Calamares não depende do resto: roda ao mesmo tempo.
{
    [[ -x /target/opt/br-resgate/deploy.sh && -f /target/etc/xdg/autostart/com.br_os.resgate.shortcut.desktop ]] && say "target-before|yes"
    sudo env QT_QPA_PLATFORM=offscreen HOME=/root timeout 60 calamares -D8 >/tmp/calamares 2>&1 &
    # Sem a tela final, ele não fecha sozinho: basta o passo ter terminado.
    until_ok 50 test ! -e /target/opt/br-resgate; sleep 1
    grep -aq 'Running.*deploy.sh --uninstall' /tmp/calamares && ! grep -aq 'failed to start\|Error code' /tmp/calamares && say "calamares|0"
    sudo pkill -x calamares
    grep -aiE 'resgate|shellprocess|error|warning' /tmp/calamares | tail -40 | sed 's/^/##calamares: /' >/dev/ttyS0
    say "target|$(cd /target && sudo find opt etc/xdg etc/calamares/modules usr/local usr/share/polkit-1 -name '*resgate*' | tr '\n' ' ')"
    [[ -x /opt/br-resgate/bin/br-resgate && -f /etc/xdg/autostart/com.br_os.resgate.shortcut.desktop ]] && say "live|yes"
} &
calamares=$!

helper=/opt/br-resgate/libexec/br-resgate-helper
# O helper termina quando a entrada fecha: ela fica aberta até a resposta ou até ele sair.
ask() {
    local n=60
    : >/tmp/scan
    { echo '{"version":1,"id":1,"type":"scan"}'; while (( n-- > 0 )) && ! grep -q '"type":"result"' /tmp/scan && [[ ! -e /tmp/scan.end ]]; do sleep 0.2; done; } \
        | { timeout 20 pkexec --disable-internal-agent "$helper" >/tmp/scan; echo $? >/tmp/scan.end; }
    local code; code="$(cat /tmp/scan.end)"; rm -f /tmp/scan.end
    return "$code"
}
ask; grep -q '"type":"result"' /tmp/scan && say "pkexec|allowed"
rule=/usr/share/polkit-1/rules.d/sudo_on_live.rules
sudo mv "$rule" /root/; sudo systemctl restart polkit
# Sem agente: o do Plasma abriria a janela da senha.
pkill -f polkit-kde-authentication-agent-1; sleep 0.5
ask; [[ $? -ne 0 && ! -s /tmp/scan ]] && say "pkexec-without-rule|refused"
sudo mv /root/sudo_on_live.rules "$rule"; sudo systemctl restart polkit

# A área de trabalho pronta, com o ícone.
until_ok 40 pgrep -x plasmashell; pkill -x plasma-welcome; sleep 3; say "shot|desktop"; sleep 1
kioclient exec "$shortcut"
until_ok 20 pgrep -x br-resgate && say "window|yes"
sleep 3; say "shot|welcome"; sleep 1
say "keys|ret"
until_ok 15 pgrep -f "$helper" && say "helper|yes"
sleep 3; say "shot|systems"; sleep 1
# O segundo sistema está em um disco criptografado: a senha é digitada na janela.
say "keys|down ret"; sleep 3; say "shot|unlock"; sleep 1
say "keys|s e n h a ret"
until_ok 20 test -e /dev/mapper/luks-44444444-4444-4444-8444-444444444444 && say "unlocked|yes"
sleep 5; say "shot|encrypted"; sleep 1
pkill -x br-resgate; sleep 0.5
until_ok 10 test ! -e /dev/mapper/luks-44444444-4444-4444-8444-444444444444 && say "locked|yes"

# O idioma, só pelo teclado: Alt+L, a primeira letra e o programa abre de novo.
kioclient exec "$shortcut"; until_ok 20 pgrep -x br-resgate; first="$(pgrep -x br-resgate)"; sleep 3
# Antes, as cores escuras: a escolha tem de valer quando ele abre de novo.
say "keys|alt-c down down"
until_ok 5 grep -rqiE 'breeze *dark' "$HOME/.config/" --include='*resgate*' && say "colors|dark"
say "keys|alt-l p"
other() { local now; now="$(pgrep -x br-resgate)"; [[ -n "$now" && "$now" != *"$first"* ]]; }
until_ok 15 other
say "language|$(tr '\0' '\n' <"/proc/$(pgrep -x br-resgate | head -1)/environ" | sed -n 's/^LANGUAGE=//p')"
sleep 3; say "shot|portuguese"; sleep 1
# De novo, agora a partir do português (Alt+I) e para o último da lista, de outra escrita.
first="$(pgrep -x br-resgate)"; say "keys|alt-i end"
until_ok 15 other
say "second-language|$(tr '\0' '\n' <"/proc/$(pgrep -x br-resgate | head -1)/environ" | sed -n 's/^LANGUAGE=//p')"
sleep 3; say "shot|chinese"; sleep 1; say "keys|ret"; sleep 4; say "shot|chinese-systems"; sleep 1
pkill -x br-resgate
wait "$calamares"
