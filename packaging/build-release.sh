#!/usr/bin/env bash
#
# Сборка релиза fancontrol-gui в контейнерах Docker.
#
#   ./packaging/build-release.sh            собрать пакеты в dist/
#   ./packaging/build-release.sh --test     собрать и проверить установку
#                                           в контейнерах целевых систем
#
# Что получается в dist/:
#   fancontrol-gui-<версия>.tar.gz        архив исходников
#   fancontrol-gui_<версия>_amd64.deb      Linux Mint, Ubuntu, Debian
#   fancontrol-gui-<версия>-1.x86_64.rpm   Fedora, RHEL и клоны (AlmaLinux, Rocky)
#   fancontrol-gui-<версия>-1.opensuse.x86_64.rpm   openSUSE Leap и Tumbleweed
#   SHA256SUMS                             контрольные суммы
#
# Почему контейнеры: программа, собранная на новой системе, не запускается на
# старой (ей нужен свежий glibc). Поэтому .deb собирается в Ubuntu 22.04 —
# самой старой поддерживаемой базе — и работает на всех более новых, а .rpm —
# в Rocky Linux 9 и в openSUSE Leap, у которых свои названия пакетов.
#
# Для сборки нужен только Docker (можно через sudo с правами без пароля).
# То же самое делает GitHub Actions при отправке тега — см.
# .github/workflows/release.yml. Ручная сборка нужна только чтобы проверить
# упаковку до выпуска или собрать пакеты у себя.
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="$ROOT/dist"
TEST=0
for arg in "$@"; do
    case "$arg" in
        --test) TEST=1 ;;
        *) echo "Использование: $0 [--test]" >&2; exit 2 ;;
    esac
done

# Образы: база сборки и системы для проверки установки.
DEB_IMAGE=ubuntu:22.04
EL_IMAGE=rockylinux:9
SUSE_IMAGE=opensuse/leap:15
TEST_IMAGES_DEB=("$DEB_IMAGE" ubuntu:24.04 debian:12)
TEST_IMAGES_RPM=(rockylinux:9 fedora:latest)
TEST_IMAGES_SUSE=("$SUSE_IMAGE")

step() { echo; echo "==> $*"; }
fail() { echo "ОШИБКА: $*" >&2; exit 1; }

# --- версия -----------------------------------------------------------------
# Версия хранится в трёх местах; расходиться они не должны.
VERSION="$(sed -n 's/^VERSION[[:space:]]*[:?]*=[[:space:]]*//p' "$ROOT/Makefile")"
[[ -n "$VERSION" ]] || fail "не найдена VERSION в Makefile"
SPEC_VERSION="$(sed -n 's/^Version:[[:space:]]*//p' "$ROOT/packaging/fancontrol-gui.spec")"
DEB_VERSION="$(sed -n '1s/^fancontrol-gui (\([^)]*\)) .*/\1/p' "$ROOT/debian/changelog")"
[[ "$VERSION" == "$SPEC_VERSION" && "$VERSION" == "$DEB_VERSION" ]] \
    || fail "версия в Makefile ($VERSION), spec ($SPEC_VERSION) и debian/changelog ($DEB_VERSION) расходится"
# В GitHub Actions тег с номером версии должен совпадать с версией в Makefile.
# Для веток и запросов на слияние имя ссылки — не тег, там проверки нет.
if [[ "${GITHUB_REF_TYPE:-}" == "tag" && "${GITHUB_REF_NAME:-}" != v"$VERSION" ]]; then
    fail "тег ${GITHUB_REF_NAME:-} не соответствует версии $VERSION в Makefile"
fi

# --- Docker -----------------------------------------------------------------
if docker info >/dev/null 2>&1; then
    DOCKER=(docker); OWN=""
elif sudo -n docker info >/dev/null 2>&1; then
    DOCKER=(sudo docker); OWN="yes"
else
    fail "нет доступа к Docker: добавьте себя в группу docker или разрешите sudo без пароля"
fi

step "Версия $VERSION: архив исходников"
rm -rf "$DIST" && mkdir -p "$DIST"
# Каталог верхнего уровня в архиве называется по имени и версии — этого ждёт rpmbuild.
# В архив попадает всё, кроме .git, build/ и dist/.
tar -C "$ROOT" -czf "$DIST/fancontrol-gui-$VERSION.tar.gz" \
    --transform "s,^,fancontrol-gui-$VERSION/," \
    --owner=0 --group=0 --numeric-owner --sort=name \
    $(cd "$ROOT" && ls -A | grep -vx -e .git -e build -e dist)

# В каждом контейнере исходники распаковываются из архива во временный каталог,
# поэтому в рабочем каталоге после сборки ничего лишнего не остаётся. Каталог
# готовых rpm у Fedora — ~/rpmbuild/RPMS, у openSUSE — /usr/src/packages/RPMS,
# поэтому путь берётся у самого rpm (%_rpmdir).
unpack="mkdir -p /build && tar -xzf /dist/fancontrol-gui-$VERSION.tar.gz -C /build && cd /build/fancontrol-gui-$VERSION"

step "Пакет .deb — $DEB_IMAGE"
"${DOCKER[@]}" run --rm -v "$DIST:/dist" "$DEB_IMAGE" bash -eu -c "
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq && apt-get install -y -qq build-essential pkg-config libgtk-3-dev libxapp-dev gettext debhelper >/dev/null
    $unpack
    dpkg-buildpackage -us -uc -b
    cp ../fancontrol-gui_${VERSION}_amd64.deb /dist/"

step "Пакет .rpm для Fedora и RHEL — $EL_IMAGE"
"${DOCKER[@]}" run --rm -v "$DIST:/dist" "$EL_IMAGE" bash -eu -c "
    # X-Apps лежит в EPEL, а её пакеты разработки зависят от репозитория CRB.
    dnf install -y -q epel-release >/dev/null 2>&1
    dnf install -y -q dnf-plugins-core >/dev/null 2>&1 && dnf -y -q config-manager --set-enabled crb || dnf install -y -q crb-release >/dev/null 2>&1
    dnf install -y -q gcc make pkgconf-pkg-config gtk3-devel 'pkgconfig(xapp)' gettext rpm-build >/dev/null
    $unpack
    rpmbuild -bb --define '_sourcedir /dist' packaging/fancontrol-gui.spec
    cp \$(rpm --eval '%{_rpmdir}')/x86_64/fancontrol-gui-*.rpm /dist/fancontrol-gui-$VERSION-1.x86_64.rpm"

step "Пакет .rpm для openSUSE — $SUSE_IMAGE"
"${DOCKER[@]}" run --rm -v "$DIST:/dist" "$SUSE_IMAGE" bash -eu -c "
    # Репозитории non-oss и openh264 нам не нужны, а обновляются медленно.
    zypper --non-interactive modifyrepo --disable repo-non-oss repo-update-non-oss repo-openh264 >/dev/null 2>&1 || true
    # Зеркала openSUSE отвечают с перебоями, поэтому обновляем с повторами.
    refreshed=0
    for attempt in 1 2 3 4; do
        zypper --non-interactive --gpg-auto-import-keys refresh >/dev/null 2>&1 && { refreshed=1; break; }
        sleep 15
    done
    [[ \$refreshed -eq 1 ]] || { echo \"Репозитории openSUSE не обновились за 4 попытки\" >&2; exit 1; }
    # В репозиториях Leap 15.6 у libxapp-devel зависимость требует более старой
    # libncurses6, чем стоит в образе; --oldpackage --allow-downgrade разрешают
    # решателю принять это (дело касается только сборки, не пользователей пакета).
    zypper --non-interactive install --oldpackage --allow-downgrade \
        gcc make tar gzip pkg-config gtk3-devel libxapp-devel gettext-runtime rpm-build >/dev/null
    $unpack
    rpmbuild -bb --define '_sourcedir /dist' packaging/fancontrol-gui.spec
    cp \$(rpm --eval '%{_rpmdir}')/x86_64/fancontrol-gui-*.rpm /dist/fancontrol-gui-$VERSION-1.opensuse.x86_64.rpm"

# Файлы в dist/ созданы от root (так работает контейнер) — возвращаем их владельцу.
[[ -n "$OWN" ]] && sudo chown -R "$(id -u):$(id -g)" "$DIST"

if (( TEST )); then
    DEB="$DIST/fancontrol-gui_${VERSION}_amd64.deb"
    RPM="$DIST/fancontrol-gui-$VERSION-1.x86_64.rpm"
    RPM_SUSE="$DIST/fancontrol-gui-$VERSION-1.opensuse.x86_64.rpm"
    FAILED=()
    for image in "${TEST_IMAGES_DEB[@]}"; do
        step "Проверка установки: $image"
        "${DOCKER[@]}" run --rm -v "$ROOT:/src:ro" -v "$DIST:/dist:ro" "$image" \
            bash /src/packaging/test-install.sh "/dist/$(basename "$DEB")" || FAILED+=("$image")
    done
    for image in "${TEST_IMAGES_RPM[@]}"; do
        step "Проверка установки: $image"
        "${DOCKER[@]}" run --rm -v "$ROOT:/src:ro" -v "$DIST:/dist:ro" "$image" \
            bash /src/packaging/test-install.sh "/dist/$(basename "$RPM")" || FAILED+=("$image")
    done
    for image in "${TEST_IMAGES_SUSE[@]}"; do
        step "Проверка установки: $image"
        "${DOCKER[@]}" run --rm -v "$ROOT:/src:ro" -v "$DIST:/dist:ro" "$image" \
            bash /src/packaging/test-install.sh "/dist/$(basename "$RPM_SUSE")" || FAILED+=("$image")
    done
    (( ${#FAILED[@]} == 0 )) || fail "пакет не прошёл проверку в: ${FAILED[*]}"
fi

step "Контрольные суммы"
(cd "$DIST" && sha256sum *.deb *.rpm *.tar.gz > SHA256SUMS)

step "Готово: $DIST"
ls -l "$DIST" | awk 'NR > 1 {print "  " $5 "\t" $9}'
