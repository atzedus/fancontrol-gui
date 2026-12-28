#!/usr/bin/env bash
#
# fancontrol-gui: проверка зависимостей, сборка, установка, тесты.
#
#   ./build.sh              проверить зависимости (установить недостающие) и собрать в build/
#   ./build.sh run          собрать и запустить без установки (pkexec попросит пароль)
#   ./build.sh install      собрать и установить в систему (потребуется sudo)
#   ./build.sh uninstall    удалить программу из системы
#   ./build.sh test         собрать и запустить тесты
#   ./build.sh clean        удалить результаты сборки
#
# Пример установки в другое место: PREFIX=/usr/local ./build.sh install
# Дополнительные аргументы после "run" передаются программе:
#   ./build.sh run --hidden --dry-run
#
set -euo pipefail

cd "$(dirname "$0")"

MODE="${1:-build}"
PREFIX="${PREFIX:-/usr}"
JOBS="$(nproc 2>/dev/null || echo 1)"

# Пакеты Mint/Ubuntu, нужные для сборки. Проверка — через pkg-config.
#   libgtk-3-dev — интерфейс GTK3
#   libxapp-dev  — XAppStatusIcon, значок в трее (X-Apps)
#   gettext      — msgfmt, сборка переводов интерфейса
APT_PACKAGES=(build-essential pkg-config libgtk-3-dev libxapp-dev gettext)
PC_MODULES=(gtk+-3.0 xapp)

have_command() { command -v "$1" >/dev/null 2>&1; }

as_root() {
    if [[ "$(id -u)" -eq 0 ]]; then "$@"; else sudo "$@"; fi
}

install_missing_packages() {
    local missing=()
    local m
    for m in "${PC_MODULES[@]}"; do
        pkg-config --exists "$m" 2>/dev/null || missing+=("$m")
    done
    for m in cc gcc make; do
        have_command "$m" || missing+=("$m")
    done
    have_command pkg-config || missing+=(pkg-config)
    have_command msgfmt || missing+=(gettext)
    ((${#missing[@]} == 0)) && return

    echo "==> Не хватает компонентов для сборки: ${missing[*]}"
    if have_command apt-get; then
        echo "==> Устанавливаю: ${APT_PACKAGES[*]} (потребуется пароль sudo)"
        as_root apt-get install -y "${APT_PACKAGES[@]}"
    else
        echo "ОШИБКА: установите их вручную и повторите запуск." >&2
        exit 1
    fi
}

build() {
    install_missing_packages
    make -j"$JOBS" PREFIX="$PREFIX"
    echo
    echo "Собрано:"
    echo "  build/fancontrol-gui     — графическая программа"
    echo "  build/fancontrol-helper  — привилегированный помощник"
}

case "$MODE" in
    build)
        build
        echo
        echo "Запуск без установки:       ./build.sh run"
        echo "Установка в систему:        ./build.sh install"
        ;;
    run)
        build
        exec ./build/fancontrol-gui "${@:2}"
        ;;
    install)
        build
        echo "==> Устанавливаю в $PREFIX (потребуется пароль sudo)"
        as_root make install PREFIX="$PREFIX"
        echo
        echo "Готово. Запуск: fancontrol-gui или через меню → «Параметры» → «Управление вентиляторами»."
        echo "Файл настроек: ~/.config/fancontrol-gui/config.ini"
        ;;
    uninstall)
        echo "==> Удаляю из $PREFIX"
        as_root make uninstall PREFIX="$PREFIX"
        echo "Готово. Файл настроек ~/.config/fancontrol-gui/ оставлен."
        ;;
    test)
        build
        ./tests/run-tests.sh
        ;;
    clean)
        make clean
        ;;
    *)
        echo "Использование: $0 [build|run|install|uninstall|test|clean]" >&2
        exit 1
        ;;
esac
