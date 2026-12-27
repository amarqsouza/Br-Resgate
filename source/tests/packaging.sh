#!/usr/bin/env bash
# Testa o dist/ montado pelo build.sh, sem root e sem tocar no sistema:
# instalação, atualização e remoção com DESTDIR, e o passo no Calamares da ISO.
#
# Uso: source/tests/packaging.sh [dist]

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
DIST="$(cd -- "${1:-$ROOT/dist}" && pwd)"
T="$(mktemp -d)"
trap 'rm -rf -- "$T"' EXIT
failures=0
exec 4>&2 # as diferenças aparecem mesmo dentro do check

check() { # <descrição> <comando...>
    local name="$1"; shift
    if "$@" >/dev/null 2>&1; then printf 'ok    %s\n' "$name"; else printf 'FALHA %s\n' "$name"; failures=$((failures + 1)); fi
}
no() { ! "$@"; }
tree() { (cd "$1" && find . -mindepth 1 | sort); }
same() { [[ "$1" == "$2" ]] || { diff <(echo "$1") <(echo "$2") >&4; return 1; }; }

# ------------------------------------------------------ instalação e remoção
R="$T/root"
mkdir -p "$R/opt" "$R/etc/xdg/autostart" "$R/usr/share/polkit-1/actions" "$R/usr/local/bin" "$R/usr/local/share/applications"
for file in etc/xdg/autostart usr/local/share/applications; do echo outro >"$R/$file/outro.desktop"; done
before="$(tree "$R")"
DESTDIR="$R" "$DIST/deploy.sh" >/dev/null 2>&1
app="$R/opt/br-resgate"
icons="$R/usr/local/share/icons/hicolor"
check "programas executáveis" test -x "$app/bin/br-resgate" -a -x "$app/libexec/br-resgate-helper" -a -x "$app/libexec/br-resgate-live-shortcut"
check "licença instalada" cmp "$ROOT/LICENSE" "$app/LICENSE"
check "tradução instalada" test -f "$app/locales/pt_BR/LC_MESSAGES/br-resgate.mo"
# Um idioma novo precisa também do menu, do pedido de senha e do passo do Calamares.
for language in $(cd "$app/locales" && echo *); do
    check "idioma $language: menu, polkit e Calamares" test \
        "$(grep -c "^\(Name\|Comment\)\[$language\]=." "$R/usr/local/share/applications/com.br_os.resgate.desktop")" = 2 -a \
        "$(grep -c "xml:lang=\"$language\">[^<]" "$R/usr/share/polkit-1/actions/com.br_os.resgate.policy")" = 2 -a \
        "$(grep -c "^    name\[$language\]: \"." "$DIST/share/calamares/modules/shellprocess_resgate.conf")" = 1
done
check "os 12 idiomas além do inglês" test "$(ls "$app/locales" | wc -l)" = 12
check "ícones em todos os tamanhos" test -f "$icons/scalable/apps/com.br_os.resgate.svg" -a -f "$icons/16x16/apps/com.br_os.resgate.svg" -a -f "$icons/22x22/apps/com.br_os.resgate.svg" -a -f "$icons/24x24/apps/com.br_os.resgate.svg"
check "ícone sem o emblema da Cruz Vermelha" no grep -qiE '#(f00|ff0000|e00|d00|c00|ed1c24|ee0000)\b' "$icons/scalable/apps/com.br_os.resgate.svg"
check "menu, política e atalho da live" test -f "$R/usr/local/share/applications/com.br_os.resgate.desktop" -a -f "$R/usr/share/polkit-1/actions/com.br_os.resgate.policy" -a -f "$R/etc/xdg/autostart/com.br_os.resgate.shortcut.desktop"
check "nada gravável por outros" same "" "$(find "$app" ! -type l -perm /022)"
check "a pasta iso/ não é instalada" no test -e "$app/iso"
if command -v desktop-file-validate >/dev/null; then
    check "arquivos .desktop válidos" desktop-file-validate "$R/usr/local/share/applications/com.br_os.resgate.desktop" "$R/etc/xdg/autostart/com.br_os.resgate.shortcut.desktop"
fi
# O que os .desktop e a política chamam existe mesmo.
while read -r path; do check "existe $path" test -x "$R$path"; done < <(sed -n 's/^Exec=//p' "$R/usr/local/share/applications/com.br_os.resgate.desktop" "$R/etc/xdg/autostart/com.br_os.resgate.shortcut.desktop"; grep -oE '/opt/[^<]+' "$R/usr/share/polkit-1/actions/com.br_os.resgate.policy")

installed="$(tree "$R")"
echo "/usr/local/share/icons/hicolor/48x48/apps/com.br_os.resgate.antigo.svg" >>"$app/.installed-files"
mkdir -p "$icons/48x48/apps"; echo x >"$icons/48x48/apps/com.br_os.resgate.antigo.svg"
echo "/etc/xdg/autostart/outro.desktop" >>"$app/.installed-files"
DESTDIR="$R" "$DIST/deploy.sh" >/dev/null 2>&1
check "instalar de novo dá o mesmo e tira o que saiu da versão" same "$installed" "$(tree "$R")"
DESTDIR="$R" "$app/deploy.sh" --uninstall >/dev/null 2>&1
check "a remoção não deixa nada e não apaga nada de outros" same "$before" "$(tree "$R")"
check "remover de novo não é erro" env DESTDIR="$R" "$DIST/deploy.sh" --uninstall

check "nada depende de /dev/fd, que falta em alguns chroots" no grep -qE "^[^#]*[<>] ?[<>]?[(]" "$DIST/deploy.sh"
# --------------------------------------------- Calamares, como no chroot da ISO
chroot_iso() { # <pasta> <recuo da lista> <instances: yes|empty|no>
    local c="$1/etc/calamares"
    mkdir -p "$1/opt" "$c/modules"
    {
        printf -- '---\nmodules-search: [ local ]\n\n'
        case "$3" in
            yes) printf 'instances:\n%s- id: repos\n%s  module: shellprocess\n%s  config: shellprocess_repos.conf\n\n' "$2" "$2" "$2" ;;
            empty) printf 'instances:\n\n' ;;
        esac
        printf 'sequence:\n# Fase 1\n- show:\n  - welcome\n- exec:\n  - partition\n  - packages\n  # - umount\n  - umount\n- show:\n  - finished\n\nbranding: bros\n\n'
    } >"$c/settings.conf"
}
yaml_ok() { # o Calamares só aceita o módulo se as duas seções concordarem
    python3 - "$1" <<'PY'
import sys, yaml
s = yaml.safe_load(open(sys.argv[1] + "/etc/calamares/settings.conf"))
i = [x for x in s["instances"] if x["id"] == "resgate"]
assert i == [{"id": "resgate", "module": "shellprocess", "config": "shellprocess_resgate.conf"}], i
execs = [x["exec"] for x in s["sequence"] if "exec" in x]
assert execs == [["partition", "packages", "shellprocess@resgate", "umount"]], execs
assert s["branding"] == "bros" and [list(x) for x in s["sequence"]] == [["show"], ["exec"], ["show"]]
m = yaml.safe_load(open(sys.argv[1] + "/etc/calamares/modules/shellprocess_resgate.conf"))
assert m["dontChroot"] is False and m["script"] == ["-/opt/br-resgate/deploy.sh --uninstall"], m
PY
}
has_yaml=0; python3 -c 'import yaml' 2>/dev/null && has_yaml=1
for case in "com instances:  :yes" "recuo zero::yes" "sem instances:  :no" "instances vazia:  :empty"; do
    IFS=: read -r name indent instances <<<"$case"
    B="$T/iso $instances${#indent}"
    settings="$B/etc/calamares/settings.conf"
    chroot_iso "$B" "$indent" "$instances"
    before="$(tree "$B")"
    cp "$settings" "$T/original"
    check "Calamares ($name): instala" env DESTDIR="$B" "$DIST/deploy.sh"
    if (( has_yaml )); then check "Calamares ($name): settings.conf certo" yaml_ok "$B"; fi
    first="$(cat "$settings")"
    DESTDIR="$B" "$DIST/deploy.sh" >/dev/null 2>&1
    check "Calamares ($name): repetir não muda nada" same "$first" "$(cat "$settings")"
    DESTDIR="$B" "$B/opt/br-resgate/deploy.sh" --uninstall >/dev/null 2>&1
    check "Calamares ($name): a remoção devolve o original" cmp "$T/original" "$settings"
    check "Calamares ($name): e não deixa arquivos" same "$before" "$(tree "$B" | grep -v '^./\(usr\|etc/xdg\)')"
done
(( has_yaml )) || echo "aviso: sem python3-yaml, o settings.conf não foi conferido"
# Sem o ponto certo no settings.conf: instala, avisa e não mexe nele.
B="$T/estranho"; chroot_iso "$B" "  " yes; sed -i '/^  - umount/d' "$B/etc/calamares/settings.conf"
first="$(cat "$B/etc/calamares/settings.conf")"
check "settings.conf diferente: avisa" grep -q "à mão" <<<"$(DESTDIR="$B" "$DIST/deploy.sh" 2>&1)"
check "settings.conf diferente: fica como estava" same "$first" "$(cat "$B/etc/calamares/settings.conf")"
check "settings.conf diferente: sem módulo solto" no test -e "$B/etc/calamares/modules/shellprocess_resgate.conf"

(( failures == 0 )) || { printf '%d falha(s)\n' "$failures" >&2; exit 1; }
