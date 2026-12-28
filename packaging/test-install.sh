#!/usr/bin/env bash
#
# Проверка установленного пакета внутри контейнера целевой системы.
# Запускается из packaging/build-release.sh (--test):
#
#   docker run --rm -v <исходники>:/src:ro -v <dist>:/dist:ro <образ> \
#       bash /src/packaging/test-install.sh /dist/<файл пакета>
#
# Сценарий ставит пакет штатным менеджером пакетов системы (зависимости
# берутся из её репозиториев), проверяет, что файлы на месте, и гоняет
# набор тестов tests/run-tests.sh — на виртуальном экране Xvfb, с оконным
# менеджером openbox и отдельной шиной D-Bus, против установленных
# бинарников, а не собранных в build/.
#
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(sed -n 's/^VERSION[[:space:]]*[:?]*=[[:space:]]*//p' "$SRC/Makefile")"

# Повторный вызов — уже внутри Xvfb: шина D-Bus, оконный менеджер и тесты.
if [[ "${1:-}" == "--inside-x" ]]; then
    cd "$SRC"
    export FANCONTROL_TEST_GUI=/usr/bin/fancontrol-gui FANCONTROL_TEST_HELPER=/usr/libexec/fancontrol-helper
    status=0
    dbus-run-session -- bash -c 'openbox >/dev/null 2>&1 & exec ./tests/run-tests.sh' || status=$?
    name="$(. /etc/os-release && echo "${PRETTY_NAME:-unknown}")"
    if [[ $status -eq 0 ]]; then
        echo "ТЕСТЫ ПРОЙДЕНЫ: $name"
    else
        echo "ТЕСТЫ НЕ ПРОШЛИ: $name (код $status)"
    fi
    exit $status
fi

PKG="${1:-}"
[[ -f "$PKG" ]] || { echo "Использование: $0 <файл пакета>" >&2; exit 2; }

export DEBIAN_FRONTEND=noninteractive
if command -v apt-get >/dev/null 2>&1; then
    apt-get update -qq
    apt-get install -y -qq "$PKG" build-essential pkg-config libgtk-3-dev libxapp-dev gettext \
        xvfb openbox wmctrl dbus >/dev/null
elif command -v dnf >/dev/null 2>&1; then
    # RHEL и клоны: X-Apps лежит в EPEL, а её пакеты разработки зависят от репозитория CRB.
    dnf install -y -q epel-release >/dev/null 2>&1 || true
    dnf install -y -q dnf-plugins-core >/dev/null 2>&1 && dnf -y -q config-manager --set-enabled crb >/dev/null 2>&1 || true
    # Пакет разработки называется по-разному (libxapp-devel в Fedora, xapps-devel
    # в EPEL), поэтому ставим по тому, что он предоставляет.
    dnf_opts=()
    if [[ -f /etc/fedora-release ]]; then
        # В Fedora через слабые зависимости тянется openh264 из репозитория Cisco,
        # который бывает недоступен; без слабых зависимостей ставится заглушка
        # noopenh264 из основного репозитория.
        dnf_opts=(--disablerepo=fedora-cisco-openh264 --setopt=install_weak_deps=False)
    fi
    # procps-ng — это pgrep, им набор тестов ищет процессы помощника;
    # шрифт — без него в минимальном образе текст получает гигантские размеры
    # и проверки раскладки окна теряют смысл.
    dnf install -y -q "${dnf_opts[@]}" "$PKG" gcc make pkgconf-pkg-config gtk3-devel 'pkgconfig(xapp)' gettext \
        xorg-x11-server-Xvfb openbox wmctrl dbus-daemon procps-ng dejavu-sans-fonts >/dev/null
elif command -v zypper >/dev/null 2>&1; then
    # Репозитории non-oss и openh264 нам не нужны, а обновляются медленно.
    zypper --non-interactive modifyrepo --disable repo-non-oss repo-update-non-oss repo-openh264 >/dev/null 2>&1 || true
    # Зеркала openSUSE отвечают с перебоями, поэтому обновляем с повторами.
    refreshed=0
    for attempt in 1 2 3 4; do
        zypper --non-interactive --gpg-auto-import-keys refresh >/dev/null 2>&1 && { refreshed=1; break; }
        sleep 15
    done
    [[ $refreshed -eq 1 ]] || { echo "Репозитории openSUSE не обновились за 4 попытки" >&2; exit 1; }
    # Пакет ставится так же, как это сделает пользователь, — отдельной командой.
    # Файл rpm из релиза не подписан; zypper в автоматическом режиме требует
    # явного разрешения на это (--allow-unsigned-rpm), пользователю же он просто
    # задаёт вопрос.
    zypper --non-interactive install --allow-unsigned-rpm "$PKG" >/dev/null
    # Пакет с Xvfb в openSUSE называется xvfb-run. Пакеты разработки ставятся с
    # --oldpackage --allow-downgrade: у libxapp-devel зависимость требует более
    # старой libncurses6, чем в образе (см. packaging/build-release.sh).
    # dejavu-fonts — шрифт для реалистичной раскладки окна (в минимальном образе
    # шрифтов нет).
    zypper --non-interactive install --oldpackage --allow-downgrade \
        gcc make pkg-config gtk3-devel libxapp-devel gettext-runtime \
        xvfb-run openbox wmctrl dbus-1 procps dejavu-fonts >/dev/null
else
    echo "Неизвестный менеджер пакетов" >&2; exit 1
fi

# Файлы пакета на месте, в политике polkit — тот же путь к помощнику, что установлен.
FILES="/usr/bin/fancontrol-gui /usr/libexec/fancontrol-helper
/usr/share/applications/org.fancontrol.gui.desktop /usr/share/polkit-1/actions/org.fancontrol.gui.policy
/usr/share/icons/hicolor/scalable/apps/org.fancontrol.gui.svg
/usr/share/icons/hicolor/scalable/apps/org.fancontrol.gui-hot.svg"
# Официальные образы Ubuntu вырезают переводы из всех устанавливаемых пакетов
# (path-exclude=/usr/share/locale в dpkg) — в них файл перевода не проверяется.
if grep -qs "path-exclude=/usr/share/locale" /etc/dpkg/dpkg.cfg.d/* 2>/dev/null; then
    echo "Переводы исключены образом системы — файл .mo не проверяется"
else
    FILES="$FILES /usr/share/locale/ru/LC_MESSAGES/fancontrol-gui.mo"
fi
for f in $FILES; do
    [[ -f "$f" ]] || { echo "НЕТ ФАЙЛА: $f"; exit 1; }
done
grep -q "/usr/libexec/fancontrol-helper" /usr/share/polkit-1/actions/org.fancontrol.gui.policy \
    || { echo "В политике polkit другой путь к помощнику"; exit 1; }
[[ "$(fancontrol-gui --version)" == "fancontrol-gui $VERSION" ]] \
    || { echo "Неверная версия: $(fancontrol-gui --version)"; exit 1; }

# GTK без каталога сеанса сыплет предупреждениями, поэтому задаём его.
mkdir -p /tmp/xdg-runtime && chmod 700 /tmp/xdg-runtime
export XDG_RUNTIME_DIR=/tmp/xdg-runtime
xvfb-run -a -s "-screen 0 1280x1024x24" bash "$0" --inside-x
