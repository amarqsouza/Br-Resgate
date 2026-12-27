#!/usr/bin/env bash
# Br Resgate — instalador (specs.md, seção 10).
#
# Roda de dentro do dist/, ou de uma cópia dele em qualquer lugar:
#   sudo ./deploy.sh               instala ou atualiza, em duas etapas:
#                                  1. dependências (apt), 2. o programa
#   sudo ./deploy.sh --uninstall   remove tudo o que foi instalado
#
# Depois de instalado, desinstala também sem o dist/:
#   sudo /opt/br-resgate/deploy.sh --uninstall
#
# Na ISO do Br OS é igual: rode ./deploy.sh no chroot do live-build. Ele não precisa
# de modo gráfico e, se achar o Calamares, acrescenta à instalação do Br OS o passo
# que remove o Br Resgate do sistema instalado (iso/LEIAME.md).
#
# Só para testes: com DESTDIR=<pasta>, instala dentro dessa pasta como se ela
# fosse a raiz, sem exigir root e sem instalar dependências.

set -euo pipefail

SELF_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DESTDIR="${DESTDIR:-}"
DESTDIR="${DESTDIR%/}"

PREFIX="/opt/br-resgate"
LINK="/usr/local/bin/br-resgate"
SHAREDIR="/usr/local/share"
# O polkit só lê as ações de /usr/share em todas as versões suportadas.
POLICY="/usr/share/polkit-1/actions/com.br_os.resgate.policy"
MANIFEST="$PREFIX/.installed-files"
APP_ID="com.br_os.resgate"
# Cria o atalho na área de trabalho, só na live. O Plasma procura aqui, não em /usr/local.
AUTOSTART="/etc/xdg/autostart/$APP_ID.shortcut.desktop"
CALAMARES_SETTINGS="/etc/calamares/settings.conf"
CALAMARES_MODULE="/etc/calamares/modules/shellprocess_resgate.conf"

# Dependências de tempo de execução (specs.md, seção 10). Cada item lista
# alternativas separadas por "|", em ordem de preferência: nomes de pacotes de
# bibliotecas mudam entre o trixie e o forky. Usa-se o primeiro já instalado ou,
# se nenhum estiver, o primeiro que o apt conhece. Levantado no trixie em 25/12/2026,
# e conferido no forky no mesmo dia. O GRUB, o dosfstools e o update-initramfs não
# estão aqui: os reparos usam os do próprio sistema reparado.
REQUIRED_PACKAGES=(
    "polkitd"
    "pkexec"
    "util-linux"    # lsblk, findmnt, mkswap
    "e2fsprogs"     # e2fsck
    "dmsetup"       # snapshot em memória para o diagnóstico
    "smartmontools"
    "efibootmgr"
    "udisks2"       # fechar um disco aberto no gerenciador de arquivos
    "rsync"         # cópia dos arquivos pessoais
    "cryptsetup-bin" # discos criptografados
    "initramfs-tools-core" # lsinitramfs
    "xdg-user-dirs" # pasta da área de trabalho, para o atalho
    # Bibliotecas que os binários usam (ldd + dpkg -S no trixie)
    "libqt6core6t64|libqt6core6"
    "libqt6gui6|libqt6gui6t64"
    "libqt6widgets6|libqt6widgets6t64"
    "libqt6dbus6|libqt6dbus6t64"
    "libkf6configcore6|libkf6configcore6t64"
    "libkf6coreaddons6|libkf6coreaddons6t64"
    "libkf6i18n6|libkf6i18n6t64"
    "libkf6colorscheme6|libkf6colorscheme6t64"
    # Carregados em tempo de execução, invisíveis para o ldd
    "qt6-svg-plugins"
    "qt6-wayland"
    "plasma-integration"
    # Botão "Configurações de rede": o kcmshell6 e o painel que ele abre
    "libkf6kcmutils-bin|kde-cli-tools"
    "plasma-nm"
    # Letras do hindi, marati, bengali, chinês e japonês, que a fonte do Plasma não tem
    "fonts-noto-core"
    "fonts-noto-cjk"
)

usage() {
    sed -n '2,17s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"
}

say() { printf '==> %s\n' "$*"; }
warn() { printf 'deploy.sh: aviso: %s\n' "$*" >&2; }
die() { printf 'deploy.sh: %s\n' "$*" >&2; exit 1; }

# Caminho no disco para um caminho do sistema (diferente só com DESTDIR).
on_disk() { printf '%s%s' "$DESTDIR" "$1"; }

# Só estes caminhos podem ser criados ou apagados pelo script.
is_managed_path() {
    case "$1" in
        "$PREFIX" | "$LINK" | "$POLICY" | "$AUTOSTART" | "$CALAMARES_MODULE") return 0 ;;
        "$SHAREDIR/applications/$APP_ID.desktop") return 0 ;;
        "$SHAREDIR/icons/hicolor/"*"/apps/$APP_ID."*) return 0 ;;
    esac
    return 1
}

# ---------------------------------------------------------------- dependências

pkg_installed() {
    [[ "$(dpkg-query -W -f='${Status}' "$1" 2>/dev/null)" == "install ok installed" ]]
}

pkg_available() {
    local candidate
    candidate="$(LC_ALL=C apt-cache policy "$1" 2>/dev/null | awk '/Candidate:/ { print $2; exit }')"
    [[ -n "$candidate" && "$candidate" != "(none)" ]]
}

# "a|b|c" → o primeiro instalado ou, senão, o primeiro disponível no apt.
resolve_package() {
    local alternatives=() name
    IFS='|' read -r -a alternatives <<<"$1"
    for name in "${alternatives[@]}"; do
        if pkg_installed "$name"; then printf '%s' "$name"; return 0; fi
    done
    for name in "${alternatives[@]}"; do
        if pkg_available "$name"; then printf '%s' "$name"; return 0; fi
    done
    return 1
}

APT_UPDATED=0

# Num sistema recém-instalado, a lista de pacotes do apt pode estar vazia ou
# velha. Ela é atualizada uma vez, só quando faz falta.
apt_update_once() {
    (( APT_UPDATED )) && return 0
    APT_UPDATED=1
    say "Atualizando a lista de pacotes (apt-get update)"
    apt-get update || warn "apt-get update falhou; seguindo com a lista atual"
}

install_packages() {
    local entry name missing=() unavailable=()
    for entry in "$@"; do
        if ! name="$(resolve_package "$entry")"; then
            apt_update_once
            if ! name="$(resolve_package "$entry")"; then
                unavailable+=("${entry//|/ ou }")
                continue
            fi
        fi
        pkg_installed "$name" || missing+=("$name")
    done
    if (( ${#unavailable[@]} )); then
        die "dependência obrigatória indisponível no apt: ${unavailable[*]}. Confira a rede e as fontes do apt."
    fi
    if (( ${#missing[@]} == 0 )); then
        return 0
    fi
    say "Instalando: ${missing[*]}"
    if ! apt-get install -y "${missing[@]}"; then
        # Lista velha aponta para versões que o servidor já não tem: atualiza e tenta de novo.
        (( APT_UPDATED )) && die "não foi possível instalar: ${missing[*]}"
        apt_update_once
        apt-get install -y "${missing[@]}" || die "não foi possível instalar: ${missing[*]}"
    fi
}

# Bibliotecas que o binário pede e o sistema não tem (pelo ldd).
missing_libraries() {
    LC_ALL=C ldd "$1" 2>/dev/null | awk '/not found/ { print $1 }' | sort -u
}

# Nome do pacote pela regra do Debian: libKF6KIOCore.so.6 → libkf6kiocore6.
package_for_soname() {
    local soname="$1" base version name
    base="${soname%%.so*}"
    version="${soname#*.so.}"
    version="${version%%.*}"
    name="${base,,}"
    name="${name//_/-}"
    if [[ "$name" =~ [0-9]$ ]]; then name+="-$version"; else name+="$version"; fi
    printf '%s|%st64' "$name" "$name"
}

install_dependencies() {
    if [[ -n "$DESTDIR" ]]; then
        warn "DESTDIR definido: dependências não instaladas"
        return 0
    fi
    install_packages "${REQUIRED_PACKAGES[@]}"
}

# Confere, no binário do dist/ e antes de instalá-lo, se o sistema já tem
# todas as bibliotecas que ele pede.
verify_libraries() {
    local binary="$1" missing soname derived=()
    missing="$(missing_libraries "$binary")"
    [[ -z "$missing" ]] && return 0

    if [[ -z "$DESTDIR" ]]; then
        # Segunda tentativa: deduz o pacote pelo nome da biblioteca.
        while IFS= read -r soname; do
            derived+=("$(package_for_soname "$soname")")
        done <<<"$missing"
        # Num subshell: se a dedução falhar, a mensagem abaixo diz quais bibliotecas faltam.
        ( install_packages "${derived[@]}" ) || true
        missing="$(missing_libraries "$binary")"
        [[ -z "$missing" ]] && return 0
    fi

    printf '%s\n' "$missing" | sed 's/^/    /' >&2
    if [[ -n "$DESTDIR" ]]; then
        warn "bibliotecas ausentes (acima)"
    else
        die "o br-resgate precisa das bibliotecas acima, e não foi possível instalá-las; nada do programa foi instalado"
    fi
}

# ------------------------------------------------------------------ Calamares

# O programa só serve na live. Cada linha acrescentada ao settings.conf termina com
# esta marca, e a remoção apaga só as linhas que têm a marca.
CALAMARES_MARK="# br-resgate"

calamares_settings_without_us() {
    sed "/$CALAMARES_MARK\$/d" -- "$(on_disk "$CALAMARES_SETTINGS")"
}

# O settings.conf com o passo da remoção logo antes do umount. Falha se o arquivo
# não tiver a forma esperada.
calamares_settings_with_us() {
    calamares_settings_without_us | awk -v mark=" $CALAMARES_MARK" '
        function instance(indent) {
            print indent "- id: resgate" mark
            print indent "  module: shellprocess" mark
            print indent "  config: shellprocess_resgate.conf" mark
            instances++
        }
        { lines[NR] = $0 }
        /^instances:/ { has = 1 }
        END {
            for (i = 1; i <= NR; ++i) {
                line = lines[i]
                # Seção vazia: outra começa sem nenhum item.
                if (inside && line ~ /^[^ #-]/) { instance("  "); inside = 0 }
                # Na lista, todos os itens precisam do mesmo recuo do primeiro.
                if (inside && line ~ /^ *- /) { match(line, /^ */); instance(substr(line, 1, RLENGTH)); inside = 0 }
                if (line ~ /^sequence: *$/ && !has) { print "instances:" mark; instance("  ") }
                if (line ~ /^ *- *umount *(#.*)?$/) {
                    match(line, /^ */); print substr(line, 1, RLENGTH) "- shellprocess@resgate" mark
                    steps++
                }
                print line
                if (line ~ /^instances: *(#.*)?$/) { inside = 1 }
            }
            exit !(instances == 1 && steps == 1)
        }'
}

# Troca o conteúdo sem trocar o arquivo: mantém o dono e as permissões.
# <função que escreve o conteúdo novo>
write_calamares_settings() {
    local settings new status=0
    settings="$(on_disk "$CALAMARES_SETTINGS")"
    new="$(mktemp)"
    if "$1" >"$new"; then
        cmp -s -- "$new" "$settings" || cat -- "$new" >"$settings"
    else
        status=1
    fi
    rm -f -- "$new"
    return "$status"
}

# Verdadeiro se este sistema tem o Calamares e o passo foi acrescentado.
install_calamares_step() {
    [[ -f "$(on_disk "$CALAMARES_SETTINGS")" ]] || return 1
    if ! write_calamares_settings calamares_settings_with_us; then
        CALAMARES_FAILED=1
        return 1
    fi
    install -D -m 0644 -- "$SELF_DIR/share/calamares/modules/${CALAMARES_MODULE##*/}" "$(on_disk "$CALAMARES_MODULE")"
    say "Calamares: o Br Resgate será removido do sistema instalado"
}
CALAMARES_FAILED=0

remove_calamares_step() {
    [[ -f "$(on_disk "$CALAMARES_SETTINGS")" ]] || return 0
    write_calamares_settings calamares_settings_without_us
}

# ------------------------------------------------------------------- arquivos

update_caches() {
    # Só atualiza caches que já existem: o KDE não precisa deles, e criar um
    # cache novo em /usr/local deixaria um arquivo órfão na desinstalação.
    local applications icons
    applications="$(on_disk "$SHAREDIR/applications")"
    icons="$(on_disk "$SHAREDIR/icons/hicolor")"
    if [[ -f "$applications/mimeinfo.cache" ]] && command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database -q "$applications" || true
    fi
    if [[ -f "$icons/icon-theme.cache" ]] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -q -t -f "$icons" || true
    fi
}

# Apaga pastas vazias de baixo para cima, sem passar de $SHAREDIR.
prune_empty_dirs() {
    local dir="$1"
    while [[ "$dir" == "$SHAREDIR/"* ]]; do
        rmdir -- "$(on_disk "$dir")" 2>/dev/null || break
        dir="$(dirname -- "$dir")"
    done
}

# Para a lista INSTALLED. Sem "< <(...)" em todo o script: ele usa /dev/fd, que
# pode faltar em um chroot.
read_manifest() {
    local manifest
    manifest="$(on_disk "$MANIFEST")"
    INSTALLED=()
    if [[ -f "$manifest" ]]; then
        mapfile -t INSTALLED <"$manifest"
    fi
}
INSTALLED=()

remove_entry() {
    local entry="$1"
    if [[ "$entry" == "$PREFIX" ]]; then
        return 0
    fi
    if ! is_managed_path "$entry"; then
        warn "ignorado, fora dos caminhos do Br Resgate: $entry"
        return 0
    fi
    rm -f -- "$(on_disk "$entry")"
    if [[ "$entry" == "$SHAREDIR/"* ]]; then
        prune_empty_dirs "$(dirname -- "$entry")"
    fi
}

# Antes de mexer no sistema: o deploy.sh precisa estar num dist/ completo.
check_source() {
    local file
    for file in bin/br-resgate libexec/br-resgate-helper "share/polkit-1/actions/$APP_ID.policy" "share/xdg/autostart/${AUTOSTART##*/}"; do
        [[ -f "$SELF_DIR/$file" ]] || die "$file não encontrado em $SELF_DIR: rode o deploy.sh de dentro do dist/"
    done
    if [[ "$SELF_DIR" == "$(on_disk "$PREFIX")" ]]; then
        die "para atualizar, rode o deploy.sh de um dist/ novo; daqui ele só desinstala (--uninstall)"
    fi
}

install_files() {
    local prefix staging
    prefix="$(on_disk "$PREFIX")"
    staging="$prefix.new"

    read_manifest
    local old_entries=("${INSTALLED[@]}")

    # 1. O prefixo é trocado inteiro, a partir de uma cópia montada ao lado.
    say "Instalando em $PREFIX"
    rm -rf -- "$staging"
    mkdir -p -- "$staging/locales"
    cp -R -- "$SELF_DIR/bin" "$SELF_DIR/libexec" "$SELF_DIR/share" "$staging/"
    if [[ -d "$SELF_DIR/locales" ]]; then
        cp -R -- "$SELF_DIR/locales/." "$staging/locales/"
    fi
    [[ -f "$SELF_DIR/VERSION" ]] && cp -- "$SELF_DIR/VERSION" "$staging/VERSION"
    # A GPL pede que o texto dela acompanhe o programa.
    [[ -f "$SELF_DIR/LICENSE" ]] && cp -- "$SELF_DIR/LICENSE" "$staging/LICENSE"
    cp -- "$SELF_DIR/deploy.sh" "$staging/deploy.sh"
    chmod -R u=rwX,go=rX -- "$staging"
    chmod 0755 -- "$staging/bin/br-resgate" "$staging"/libexec/* "$staging/deploy.sh"
    if [[ -z "$DESTDIR" ]]; then
        chown -R 0:0 -- "$staging"
    fi
    rm -rf -- "$prefix.old"
    if [[ -e "$prefix" ]]; then
        mv -- "$prefix" "$prefix.old"
    fi
    mv -- "$staging" "$prefix"
    rm -rf -- "$prefix.old"

    # 2. Fora do prefixo: o link do binário e os arquivos do menu.
    local entries=("$PREFIX" "$LINK")
    mkdir -p -- "$(on_disk "$(dirname -- "$LINK")")"
    ln -sfn -- "$PREFIX/bin/br-resgate" "$(on_disk "$LINK")"

    local file relative target
    while IFS= read -r file; do
        relative="${file#"$SELF_DIR/share/"}"
        target="$SHAREDIR/$relative"
        is_managed_path "$target" || continue
        install -D -m 0644 -- "$file" "$(on_disk "$target")"
        entries+=("$target")
    done <<<"$(find "$SELF_DIR/share/applications" "$SELF_DIR/share/icons" -type f | sort)"

    install -D -m 0644 -- "$SELF_DIR/share/xdg/autostart/${AUTOSTART##*/}" "$(on_disk "$AUTOSTART")"
    entries+=("$AUTOSTART")

    if install_calamares_step; then
        entries+=("$CALAMARES_MODULE")
    fi

    # A ação do polkit, por último: ela só vale com o helper já no lugar.
    install -D -m 0644 -- "$SELF_DIR/share/polkit-1/actions/$APP_ID.policy" "$(on_disk "$POLICY")"
    entries+=("$POLICY")

    # 3. O que a instalação anterior tinha e esta não tem mais.
    local old keep entry
    for old in "${old_entries[@]}"; do
        keep=0
        for entry in "${entries[@]}"; do
            [[ "$old" == "$entry" ]] && { keep=1; break; }
        done
        (( keep )) || remove_entry "$old"
    done

    # 4. Manifesto, usado pelo --uninstall.
    printf '%s\n' "${entries[@]}" >"$(on_disk "$MANIFEST")"
    chmod 0644 -- "$(on_disk "$MANIFEST")"

    update_caches
}

uninstall() {
    local prefix entry
    prefix="$(on_disk "$PREFIX")"
    read_manifest
    if (( ${#INSTALLED[@]} == 0 )) && [[ ! -e "$prefix" ]]; then
        say "O Br Resgate não está instalado"
        return 0
    fi

    say "Removendo o Br Resgate"
    remove_calamares_step
    for entry in "${INSTALLED[@]}"; do
        remove_entry "$entry"
    done
    rm -rf -- "$prefix" "$prefix.new" "$prefix.old"
    update_caches
    say "Removido"
}

# ----------------------------------------------------------------- principal

main() {
    local action=install arg
    for arg in "$@"; do
        case "$arg" in
            --uninstall) action=uninstall ;;
            -h | --help) usage; exit 0 ;;
            *) printf 'deploy.sh: opção desconhecida: %s\n\n' "$arg" >&2; usage >&2; exit 2 ;;
        esac
    done

    # Nenhuma pergunta dos pacotes, no chroot ou fora dele.
    export DEBIAN_FRONTEND="${DEBIAN_FRONTEND:-noninteractive}"

    if [[ -z "$DESTDIR" && "$(id -u)" -ne 0 ]]; then
        die "precisa de root: sudo $0 $*"
    fi

    case "$action" in
        install)
            check_source

            # Etapa 1: tudo o que o programa precisa, antes de copiar qualquer
            # arquivo dele. Se algo faltar, o sistema fica como estava.
            say "Etapa 1 de 2: dependências"
            install_dependencies
            verify_libraries "$SELF_DIR/bin/br-resgate"
            verify_libraries "$SELF_DIR/libexec/br-resgate-helper"

            # Etapa 2: o programa.
            say "Etapa 2 de 2: programa"
            install_files

            say "Instalado: $(grep -m1 '^version=' "$(on_disk "$PREFIX/VERSION")" 2>/dev/null | cut -d= -f2 || true)"
            if (( CALAMARES_FAILED )); then
                warn "o $CALAMARES_SETTINGS não tem a forma esperada: o Br Resgate ficaria no sistema instalado."
                warn "acrescente o passo à mão, como mostra o iso/LEIAME.md."
            fi
            ;;
        uninstall)
            uninstall
            ;;
    esac
}

# Executado, não carregado com "source" (os testes carregam as funções).
if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    main "$@"
fi
