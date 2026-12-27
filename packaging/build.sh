#!/usr/bin/env bash
# Br Resgate — compila source/ e monta dist/ (specs.md, seção 10).
#
# Uso: packaging/build.sh [--clean] [--release] [--update-pot]
#
#   --clean       apaga build/ e dist/ antes de compilar
#   --release     gera também br-resgate-<versão>-<arquitetura>.tar.gz com o dist/
#   --update-pot  extrai os textos do código para source/po/br-resgate.pot e
#                 mescla o modelo em cada .po (sem criar entradas fuzzy)
#
# Se algum teste falhar, o script para sem gerar o dist/.

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/source"
BUILD="$ROOT/build"
DIST="$ROOT/dist"

CLEAN=0
RELEASE=0
UPDATE_POT=0

usage() {
    sed -n '2,12s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"
}

for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        --release) RELEASE=1 ;;
        --update-pot) UPDATE_POT=1 ;;
        -h | --help) usage; exit 0 ;;
        *) printf 'build.sh: opção desconhecida: %s\n\n' "$arg" >&2; usage >&2; exit 2 ;;
    esac
done

say() { printf '\n==> %s\n' "$*"; }
die() { printf '\nbuild.sh: %s\n' "$*" >&2; exit 1; }

require() {
    local tool
    for tool in "$@"; do
        command -v "$tool" >/dev/null 2>&1 \
            || die "ferramenta ausente: $tool (veja as dependências de compilação no README.md)"
    done
}

VERSION="$(sed -n 's/^project(br-resgate VERSION \([0-9][0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
[[ -n "$VERSION" ]] || die "versão não encontrada em source/CMakeLists.txt"

update_pot() {
    require xgettext msgmerge
    say "Atualizando source/po/br-resgate.pot"
    local files=()
    mapfile -d '' files < <(cd "$SRC" && find app -type f \( -name '*.cpp' -o -name '*.h' \) -print0 | sort -z)

    (
        cd "$SRC"
        xgettext --from-code=UTF-8 --language=C++ --kde --add-comments=i18n: \
            -k \
            -ki18n:1 -ki18nc:1c,2 -ki18np:1,2 -ki18ncp:1c,2,3 \
            -kki18n:1 -kki18nc:1c,2 -kki18np:1,2 -kki18ncp:1c,2,3 \
            -kxi18n:1 -kxi18nc:1c,2 -kxi18np:1,2 -kxi18ncp:1c,2,3 \
            -kkxi18n:1 -kkxi18nc:1c,2 -kkxi18np:1,2 -kkxi18ncp:1c,2,3 \
            -kI18N_NOOP:1 -kI18NC_NOOP:1c,2 \
            --package-name=br-resgate --package-version="$VERSION" \
            --sort-by-file --output="po/br-resgate.pot" -- "${files[@]}"
    )
    local po
    for po in "$SRC"/po/*/br-resgate.po; do
        [[ -e "$po" ]] || continue
        # Sem correspondência aproximada: o msgfmt ignora entradas fuzzy.
        msgmerge --quiet --update --backup=none --no-fuzzy-matching -- "$po" "$SRC/po/br-resgate.pot"
        printf '%s: ' "${po#"$ROOT"/}"
        msgfmt --statistics --output-file=/dev/null -- "$po"
    done
}

# Para build/locales: os testes já usam as traduções compiladas.
compile_translations() {
    local po code
    python3 "$SRC/tests/check-po.py" "$SRC/po" || die "há traduções com erro (acima)"
    rm -rf -- "$BUILD/locales"
    for po in "$SRC"/po/*/br-resgate.po; do
        [[ -e "$po" ]] || continue
        code="$(basename -- "$(dirname -- "$po")")"
        if grep -qE '^#,.*\bfuzzy\b' -- "$po"; then
            die "$po tem entradas fuzzy, que o msgfmt ignora"
        fi
        mkdir -p -- "$BUILD/locales/$code/LC_MESSAGES"
        msgfmt --check-format --output-file="$BUILD/locales/$code/LC_MESSAGES/br-resgate.mo" -- "$po"
    done
}

source_commit() {
    if git -C "$ROOT" rev-parse --verify --quiet HEAD >/dev/null 2>&1; then
        local commit
        commit="$(git -C "$ROOT" rev-parse --short=12 HEAD)"
        if [[ -n "$(git -C "$ROOT" status --porcelain -- source packaging)" ]]; then
            commit+="-modificado"
        fi
        printf '%s\n' "$commit"
    else
        printf 'desconhecido\n'
    fi
}

require cmake ninja ctest msgfmt msgcat python3

if (( CLEAN )); then
    say "Apagando build/ e dist/"
    rm -rf -- "$BUILD" "$DIST"
fi

if (( UPDATE_POT )); then
    update_pot
fi

say "Configurando (CMake, Ninja, Release)"
cmake -S "$SRC" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/opt/br-resgate \
    -DBUILD_TESTING=ON

say "Compilando"
cmake --build "$BUILD"

say "Conferindo e compilando as traduções"
compile_translations

say "Rodando os testes"
if ! QT_QPA_PLATFORM=offscreen ctest --test-dir "$BUILD" --parallel 6 --output-on-failure; then
    die "testes falharam; o dist/ não foi gerado"
fi

say "Montando dist/"
rm -rf -- "$DIST"
cmake --install "$BUILD" --prefix "$DIST" >/dev/null
cp -R -- "$BUILD/locales" "$DIST/locales"
install -m 0755 -- "$ROOT/packaging/deploy.sh" "$DIST/deploy.sh"
install -m 0644 -- "$ROOT/LICENSE" "$DIST/LICENSE"
mkdir -p -- "$DIST/iso"
install -m 0755 -- "$ROOT"/packaging/iso/*.hook.chroot "$DIST/iso/"
install -m 0644 -- "$ROOT"/packaging/iso/*.md "$DIST/iso/"
{
    printf 'version=%s\n' "$VERSION"
    printf 'date=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    printf 'commit=%s\n' "$(source_commit)"
} >"$DIST/VERSION"

say "Testando a instalação, a remoção e a entrada na ISO"
if ! "$SRC/tests/packaging.sh" "$DIST"; then
    rm -rf -- "$DIST"
    die "o teste do dist/ falhou; ele foi apagado"
fi

if (( RELEASE )); then
    arch="$(dpkg --print-architecture 2>/dev/null || uname -m)"
    name="br-resgate-$VERSION-$arch"
    say "Gerando $name.tar.gz"
    tar -C "$ROOT" --owner=0 --group=0 --numeric-owner \
        --transform "s|^dist|$name|" -czf "$ROOT/$name.tar.gz" dist
fi

say "Pronto"
( cd "$DIST" && find . -type f -o -type l | sort | sed 's|^\./|  dist/|' )
