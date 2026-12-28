#!/usr/bin/env bash
#
# Автотесты fancontrol-gui. Настоящие вентиляторы не трогаются: и помощник,
# и графическая программа работают на поддельном дереве sysfs во временном
# каталоге. Запуск: ./build.sh test  (или make check).
#
# Для последнего теста нужен графический сеанс (значок на пару секунд
# появится в трее) и утилита gdbus. Чтобы не показывать окно на экране
# (например, идёт полноэкранная игра), задайте FANCONTROL_TEST_NO_SCREEN=1.
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build"
# Какие бинарники проверять в сквозных тестах: собранные в build/, а при
# проверке установленного пакета (packaging/test-install.sh) — файлы пакета.
GUI="${FANCONTROL_TEST_GUI:-$BUILD/fancontrol-gui}"
HELPER="${FANCONTROL_TEST_HELPER:-$BUILD/fancontrol-helper}"
CC="${CC:-cc}"

for f in "$GUI" "$HELPER"; do
    [[ -x "$f" ]] || { echo "Сначала соберите программу: ./build.sh" >&2; exit 1; }
done
# pgrep ищет процессы помощника; в минимальных контейнерах его может не быть,
# и тогда проверки без него молча «проходят».
command -v pgrep >/dev/null 2>&1 || { echo "Нет pgrep (пакет procps) — без него не проверить, завершился ли помощник." >&2; exit 1; }

# GUI-тесты запускают программу с тем же идентификатором приложения. Чтобы не
# задеть работающую fancontrol-gui (и не мигать значком в панели), тесты
# идут на отдельной приватной шине D-Bus: там нет ни живого экземпляра, ни аплета.
if [[ -z "${FANCONTROL_TEST_PRIVATE_BUS:-}" ]]; then
    if command -v dbus-run-session >/dev/null 2>&1; then
        export FANCONTROL_TEST_PRIVATE_BUS=1
        exec dbus-run-session -- "$0" "$@"
    elif pgrep -x fancontrol-gui >/dev/null 2>&1; then
        echo "Нет dbus-run-session, а fancontrol-gui уже работает — тест подключился бы к ней." >&2
        exit 1
    fi
fi

TMP="$(mktemp -d /tmp/fancontrol-test.XXXXXX)"
FAILED=0
GUI_PID=""
HELPER_PID=""
cleanup() {
    [[ -n "$GUI_PID" ]] && kill "$GUI_PID" 2>/dev/null || true
    [[ -n "$HELPER_PID" ]] && kill "$HELPER_PID" 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT

pass() { echo "  ok   $1"; }
fail() { echo "  FAIL $1"; FAILED=$((FAILED + 1)); }
check_eq() { # описание, ожидаемое, фактическое
    if [[ "$2" == "$3" ]]; then pass "$1"; else fail "$1 — ожидалось «$2», получено «$3»"; fi
}

echo "== 1. Расчёт оборотов =="
"$CC" -std=gnu11 -Wall -O2 -I"$ROOT/src" -o "$TMP/test_control" \
    "$ROOT/tests/test_control.c" "$ROOT/src/control.c" $(pkg-config --cflags --libs glib-2.0) -lm
"$TMP/test_control" || FAILED=$((FAILED + 1))

echo "== 1b. Автозапуск при входе =="
mkdir -p "$TMP/xdg-test"
"$CC" -std=gnu11 -Wall -O2 -I"$ROOT/src" -o "$TMP/test_autostart" \
    "$ROOT/tests/test_autostart.c" "$ROOT/src/autostart.c" "$ROOT/src/i18n.c" \
    -DLOCALEDIR='"/nonexistent/locale"' -DDEV_LOCALE_DIR='"/nonexistent/locale"' \
    $(pkg-config --cflags --libs glib-2.0 gio-2.0 gio-unix-2.0)
XDG_CONFIG_HOME="$TMP/xdg-test" "$TMP/test_autostart" || FAILED=$((FAILED + 1))

echo "== 1d. Перевод интерфейса =="
# Английский — язык исходников и запасной; русский перевод должен покрывать
# все строки кода и не ломать форматы (%s, %d).
msgfmt --check --check-format -o /dev/null "$ROOT/po/ru.po" 2>"$TMP/msgfmt.log" \
    && pass "po/ru.po: синтаксис и строки формата в порядке" \
    || { fail "po/ru.po не проходит проверку msgfmt"; cat "$TMP/msgfmt.log"; }
msgcmp "$ROOT/po/ru.po" "$ROOT/po/fancontrol-gui.pot" 2>"$TMP/msgcmp.log" \
    && pass "перевод соответствует шаблону" || { fail "po/ru.po и шаблон расходятся"; cat "$TMP/msgcmp.log"; }
# Строка может быть в переводе, но остаться пустой или неточной (fuzzy) — тогда
# в интерфейсе будет английский текст. msgfmt пересчитывает такие строки.
stat_ru=$(LC_ALL=C msgfmt --statistics -o /dev/null "$ROOT/po/ru.po" 2>&1)
stat_pot=$(LC_ALL=C msgfmt --statistics -o /dev/null "$ROOT/po/fancontrol-gui.pot" 2>&1)
check_eq "в переводе нет пустых и неточных (fuzzy) строк" "all translated" \
    "$(echo "$stat_ru" | grep -qE '^[0-9]+ translated messages\.$' && echo "all translated" || echo "$stat_ru")"
pot_total=0
for n in $(echo "$stat_pot" | grep -oE '[0-9]+'); do pot_total=$((pot_total + n)); done
check_eq "переведено столько же строк, сколько в шаблоне" "$pot_total" "$(echo "$stat_ru" | grep -oE '^[0-9]+')"
xgettext --language=C --from-code=UTF-8 --no-location --keyword=_ --keyword=_n:1,2 -o "$TMP/fresh.pot" \
    "$ROOT"/src/*.c "$ROOT"/src/helper/*.c
msgcmp --use-untranslated "$ROOT/po/ru.po" "$TMP/fresh.pot" 2>"$TMP/msgcmp2.log" \
    && pass "в коде нет строк без перевода" \
    || { fail "в коде есть строки, которых нет в po/ru.po (нужны make pot и msgmerge)"; cat "$TMP/msgcmp2.log"; }

echo "== 1e. Упаковка =="
# Номер версии записан в трёх местах; при выпуске релиза они должны совпадать.
version_make="$(sed -n 's/^VERSION[[:space:]]*[:?]*=[[:space:]]*//p' "$ROOT/Makefile")"
check_eq "в debian/changelog та же версия, что в Makefile" "$version_make" \
    "$(sed -n '1s/^fancontrol-gui (\([^)]*\)) .*/\1/p' "$ROOT/debian/changelog")"
check_eq "в spec та же версия, что в Makefile" "$version_make" \
    "$(sed -n 's/^Version:[[:space:]]*//p' "$ROOT/packaging/fancontrol-gui.spec")"
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$ROOT/data/org.fancontrol.gui.desktop" 2>"$TMP/desktop.log" \
        && pass "файл меню корректен" || { fail "ошибки в файле меню"; cat "$TMP/desktop.log"; }
fi

# ---------------------------------------------------------------------------
# Поддельное sysfs: hwmon9 — «видеокарта» с датчиком, hwmon10 — «applesmc»
# с двумя вентиляторами. Помощнику отдаём каталоги вида /sys/..., а он
# отображает их на $SYS через --sys-root.
# ---------------------------------------------------------------------------
SYS="$TMP/sys"
GPU="$SYS/class/hwmon/hwmon9"
SMC="$SYS/class/hwmon/hwmon10/device"
GPU_DIR="/sys/class/hwmon/hwmon9"
SMC_DIR="/sys/class/hwmon/hwmon10/device"
mkdir -p "$GPU" "$SMC"
echo testgpu > "$GPU/name"
echo 75000 > "$GPU/temp1_input"           # 75 °C
echo edge > "$GPU/temp1_label"
echo 66000 > "$GPU/temp2_input"           # второй датчик — для проверки его выбора
echo junction > "$GPU/temp2_label"
echo testsmc > "$SYS/class/hwmon/hwmon10/device/name"

mk_fan() { # номер, min, max, label
    local d="$SMC"
    echo "$4" > "$d/fan$1_label"
    echo "$2" > "$d/fan$1_min"
    echo "$3" > "$d/fan$1_max"
    echo 0 > "$d/fan$1_manual"
    echo 0 > "$d/fan$1_output"
    echo "$2" > "$d/fan$1_input"
}
mk_fan 1 1000 4350 ODD
mk_fan 2 1100 6300 HDD

# ---------------------------------------------------------------------------
echo "== 1c. Автоматическое сохранение настроек =="
# Окно настроек строится вне экрана на этом же поддельном дереве; main.c
# компилируется отдельно с переименованным main() и линкуется с тестом.
GUI_DEFS=(-DHELPER_INSTALL_PATH='"/nonexistent/fancontrol-helper"' -DDEV_ICON_DIR='"'"$ROOT"'/data/icons/hicolor"' -DVERSION='"test"' -DG_LOG_DOMAIN='"fancontrol"' \
    -DLOCALEDIR='"/nonexistent/locale"' -DDEV_LOCALE_DIR='"'"$ROOT"'/build/locale"')
GTK_PKGS=$(pkg-config --cflags --libs gtk+-3.0 xapp)
if [[ -n "${DISPLAY:-}" ]]; then
    "$CC" -std=gnu11 -Wall -O2 -D_GNU_SOURCE -Dmain=fc_main "${GUI_DEFS[@]}" $(pkg-config --cflags gtk+-3.0 xapp) \
        -c -o "$TMP/fc_main.o" "$ROOT/src/main.c"
    "$CC" -std=gnu11 -O2 -D_GNU_SOURCE "${GUI_DEFS[@]}" -I"$ROOT/src" -o "$TMP/test_settings" \
        "$ROOT/tests/test_settings_save.c" "$TMP/fc_main.o" \
        "$ROOT/src/settings_ui.c" "$ROOT/src/hwmon.c" "$ROOT/src/config.c" "$ROOT/src/control.c" \
        "$ROOT/src/helper_client.c" "$ROOT/src/autostart.c" "$ROOT/src/i18n.c" $GTK_PKGS -lm
    mkdir -p "$TMP/xdg-save"
    FANCONTROL_HWMON_ROOT="$SYS" XDG_CONFIG_HOME="$TMP/xdg-save" "$TMP/test_settings" || FAILED=$((FAILED + 1))
else
    echo "  пропущено: нет экрана (DISPLAY)"
fi
# ---------------------------------------------------------------------------

# Запуск помощника с каналами связи через именованные каналы.
start_helper() {
    local in="$TMP/helper.in" out="$TMP/helper.out"
    rm -f "$in" "$out"
    mkfifo "$in" "$out"
    LC_ALL=C "$HELPER" --sys-root "$SYS" <"$in" >"$out" &   # сообщения помощника — английские
    HELPER_PID=$!
    exec {H_IN}>"$in" {H_OUT}<"$out"
}
ask() { # команда -> $REPLY
    printf '%s\n' "$1" >&"$H_IN"
    IFS= read -r -t 5 REPLY <&"$H_OUT" || REPLY="(нет ответа)"
    printf '%s\n' "$REPLY"
}

echo "== 2. Помощник: протокол и ограничение оборотов =="
start_helper
check_eq "PING" "OK" "$(ask PING)"
check_eq "ADD fan1 возвращает пределы" "OK 1000 4350" "$(ask "ADD $SMC_DIR fan1")"
check_eq "ADD с каталогом вне sysfs отвергается" "ERR invalid directory" "$(ask "ADD /etc fan1")"
check_eq "ADD с .. отвергается" "ERR invalid directory" "$(ask "ADD /sys/class/../etc fan1")"
check_eq "повторный ADD" "ERR fan already added" "$(ask "ADD $SMC_DIR fan1")"
check_eq "ADD fan2" "OK 1100 6300" "$(ask "ADD $SMC_DIR fan2")"
check_eq "ADD вентилятора без min/max" "ERR cannot read fanN_min/fanN_max" "$(ask "ADD $SMC_DIR fan3")"
check_eq "ADD с именем не fanN" "ERR invalid fan name" "$(ask "ADD $SMC_DIR cpu")"
check_eq "ADD без аргументов" "ERR ADD requires two arguments: directory and fan name" "$(ask "ADD")"
check_eq "SET выше максимума ограничивается" "OK 4350" "$(ask "SET fan1 99999")"
check_eq "fan1_output = max" "4350" "$(cat "$SMC/fan1_output")"
check_eq "SET ниже минимума ограничивается" "OK 1000" "$(ask "SET fan1 10")"
check_eq "SET в пределах диапазона" "OK 2000" "$(ask "SET fan1 2000")"
check_eq "ручной режим включается при SET" "1" "$(cat "$SMC/fan1_manual")"
check_eq "SET неизвестного вентилятора" "ERR fan not added (or the name is ambiguous)" "$(ask "SET fan9 2000")"
check_eq "SET с нечислом" "ERR invalid speed value" "$(ask "SET fan1 abc")"
check_eq "MODE 1" "OK" "$(ask "MODE 1")"
check_eq "fan2 в ручном режиме" "1" "$(cat "$SMC/fan2_manual")"
check_eq "MODE 0" "OK" "$(ask "MODE 0")"
check_eq "fan1 в системном режиме" "0" "$(cat "$SMC/fan1_manual")"
check_eq "MODE с мусором" "ERR MODE requires 0 or 1" "$(ask "MODE yes")"
check_eq "неизвестная команда" "ERR unknown command FOO" "$(ask FOO)"

echo 0 > "$SMC/fan1_manual"   # кто-то сбросил режим за спиной помощника
check_eq "SET восстанавливает ручной режим" "OK 2500" "$(ask "SET fan1 2500")"
check_eq "fan1_manual снова 1" "1" "$(cat "$SMC/fan1_manual")"

echo "== 3. Помощник: QUIT возвращает вентиляторы системе =="
ask "MODE 1" >/dev/null
check_eq "QUIT" "OK" "$(ask QUIT)"
wait "$HELPER_PID" 2>/dev/null && st=0 || st=$?
check_eq "код выхода 0" "0" "$st"
check_eq "fan1_manual = 0 после QUIT" "0" "$(cat "$SMC/fan1_manual")"
check_eq "fan2_manual = 0 после QUIT" "0" "$(cat "$SMC/fan2_manual")"
exec {H_IN}>&- {H_OUT}<&-
HELPER_PID=""

echo "== 3b. Помощник: KEEP — выйти, не возвращая вентиляторы системе =="
start_helper
ask "ADD $SMC_DIR fan1" >/dev/null
ask "SET fan1 2500" >/dev/null          # SET сам включает ручной режим
check_eq "KEEP" "OK" "$(ask KEEP)"
wait "$HELPER_PID" 2>/dev/null && st=0 || st=$?
check_eq "код выхода 0" "0" "$st"
check_eq "fan1_manual = 1 после KEEP" "1" "$(cat "$SMC/fan1_manual")"
check_eq "fan1_output остался прежним" "2500" "$(cat "$SMC/fan1_output")"
exec {H_IN}>&- {H_OUT}<&-
HELPER_PID=""
echo 0 > "$SMC/fan1_manual"             # вернуть системе для следующих тестов

echo "== 4. Помощник: EOF (GUI аварийно завершился) =="
start_helper
ask "ADD $SMC_DIR fan1" >/dev/null
ask "MODE 1" >/dev/null
ask "SET fan1 3000" >/dev/null
exec {H_IN}>&-                    # закрыть stdin помощника — как при гибели GUI
IFS= read -r -t 5 _ <&"$H_OUT" || true
wait "$HELPER_PID" 2>/dev/null && st=0 || st=$?
check_eq "код выхода 0" "0" "$st"
check_eq "fan1_manual = 0 после EOF" "0" "$(cat "$SMC/fan1_manual")"
exec {H_OUT}<&-
HELPER_PID=""

echo "== 5. Помощник: SIGTERM =="
start_helper
ask "ADD $SMC_DIR fan1" >/dev/null
ask "MODE 1" >/dev/null
kill -TERM "$HELPER_PID"
wait "$HELPER_PID" 2>/dev/null && st=0 || st=$?
check_eq "код выхода 0" "0" "$st"
check_eq "fan1_manual = 0 после SIGTERM" "0" "$(cat "$SMC/fan1_manual")"
exec {H_IN}>&- {H_OUT}<&-
HELPER_PID=""

# ---------------------------------------------------------------------------
# Полный цикл: программа + помощник на поддельном дереве.
# Файлы доступны на запись, поэтому pkexec не нужен — помощник запускается
# напрямую с --sys-root.
# ---------------------------------------------------------------------------
echo "== 6. Графическая программа: управление и выход =="
XDG="$TMP/xdg"
mkdir -p "$XDG/fancontrol-gui"
# 75 °C, начало разгона 40 % диапазона (70 °C), максимум 85 °C:
#   (75 - 70) / (85 - 70) = 1/3 хода
#   fan1 (1000..4350, coef 1.0): 1000 + 3350/3      = 2116.7 -> 2117
#   fan2 (1100..6300, coef 1.5): 1100 + 5200/3*1.5  = 3700
cat > "$XDG/fancontrol-gui/config.ini" <<EOF
[Control]
Sensor=$SYS/class/hwmon/hwmon9
SensorIndex=1
Fans=$SYS/class/hwmon/hwmon10
MinTemp=60
MaxTemp=85
RampPercent=40
Interval=1
TrayLabel=true

[FanCoef]
fan1=1.0
fan2=1.5
EOF

if [[ -z "${DBUS_SESSION_BUS_ADDRESS:-}" || -z "${DISPLAY:-}" ]]; then
    echo "  пропущено: нет графического сеанса (DISPLAY / DBUS_SESSION_BUS_ADDRESS)"
    exit "$FAILED"
fi

FANCONTROL_HWMON_ROOT="$SYS" XDG_CONFIG_HOME="$XDG" G_MESSAGES_DEBUG=fancontrol \
    "$GUI" --hidden >"$TMP/gui.log" 2>&1 &
GUI_PID=$!

wait_file() { # путь, ожидаемое значение, секунд
    local i
    for i in $(seq 1 "$3"); do
        [[ "$(cat "$1" 2>/dev/null)" == "$2" ]] && return 0
        sleep 1
    done
    return 1
}

if wait_file "$SMC/fan1_manual" 1 8; then pass "программа перевела вентиляторы в ручной режим"; else
    fail "вентиляторы не перешли в ручной режим"; cat "$TMP/gui.log"; fi
check_eq "fan1: обороты по кривой (75 °C, coef 1.0)" "2117" "$(cat "$SMC/fan1_output")"
check_eq "fan2: обороты с коэффициентом 1.5" "3700" "$(cat "$SMC/fan2_output")"
check_eq "программа жива" "alive" "$(kill -0 "$GUI_PID" 2>/dev/null && echo alive || echo dead)"

# Гистерезис и плавный спуск — на настоящей программе, меняя показание датчика
# (интервал опроса 1 с; наклон кривой — 3350/15 = 223 об/мин за градус,
# спуск — 3350 * 1 / 60 = 55 об/мин за такт):
#   76 °C: 6/15 хода  -> fan1 = 1000 + 3350*6/15 = 2340
#   74 °C: 4/15 хода  -> fan1 = 1000 + 3350*4/15 = 1893
echo 76000 > "$SYS/class/hwmon/hwmon9/temp1_input"
if wait_file "$SMC/fan1_output" 2340 6; then pass "потеплело на градус — обороты прибавились сразу"; else fail "на нагрев обороты не прибавились ($(cat "$SMC/fan1_output"))"; fi
echo 75000 > "$SYS/class/hwmon/hwmon9/temp1_input"
sleep 3
check_eq "похолодало на градус — обороты держатся" "2340" "$(cat "$SMC/fan1_output")"
echo 74000 > "$SYS/class/hwmon/hwmon9/temp1_input"
sleep 3
mid="$(cat "$SMC/fan1_output")"
if (( mid > 1893 && mid < 2340 )); then pass "похолодало на два — обороты снижаются плавно ($mid)"; else fail "спуск не плавный: $mid"; fi
if wait_file "$SMC/fan1_output" 1893 12; then pass "цель снижения достигнута"; else fail "до цели не снизилось ($(cat "$SMC/fan1_output"))"; fi
echo 75000 > "$SYS/class/hwmon/hwmon9/temp1_input"
if wait_file "$SMC/fan1_output" 2117 6; then pass "снова потеплело — сразу к новой цели"; else fail "после похолодания цель не восстановилась ($(cat "$SMC/fan1_output"))"; fi

# Настоящее окно на экране (нужен wmctrl и оконный менеджер; на время проверки
# окно тестовой программы на пару секунд появится на экране). Окно ищем по PID,
# чтобы не спутать с окном работающей fancontrol-gui.
gui_window_id() { # печатает идентификатор окна программы или пусто
    wmctrl -lp 2>/dev/null | awk -v p="$GUI_PID" '$3==p {print $1; exit}'
}
if [[ -z "${FANCONTROL_TEST_NO_SCREEN:-}" ]] && command -v wmctrl >/dev/null 2>&1 && [[ -n "${DISPLAY:-}" ]]; then
    sleep 1
    [[ -z "$(gui_window_id)" ]] && pass "--hidden: при запуске окно не показывается, программа только в трее" \
                               || fail "--hidden: окно показано при запуске"
    # Повторный запуск («Настройки…») раскрывает окно уже работающей программы.
    gdbus call --session --dest org.fancontrol.gui --object-path /org/fancontrol/gui \
        --method org.freedesktop.Application.Activate "@a{sv} {}" >/dev/null 2>&1
    for i in $(seq 1 10); do [[ -n "$(gui_window_id)" ]] && break; sleep 0.5; done
    [[ -n "$(gui_window_id)" ]] && pass "повторный запуск раскрывает окно" || fail "окно не раскрылось"
    # Закрытие окна (крестик) прячет его в трей, программа продолжает работать.
    wmctrl -i -c "$(gui_window_id)" >/dev/null 2>&1
    for i in $(seq 1 10); do [[ -z "$(gui_window_id)" ]] && break; sleep 0.5; done
    [[ -z "$(gui_window_id)" ]] && pass "закрытие окна прячет его в трей" || fail "окно не скрылось"
    check_eq "программа продолжает работать" "alive" "$(kill -0 "$GUI_PID" 2>/dev/null && echo alive || echo dead)"
else
    echo "  пропущено: проверки окна на экране (нет wmctrl или FANCONTROL_TEST_NO_SCREEN=1)"
fi

if command -v gdbus >/dev/null 2>&1; then
    # «Выход» через действие приложения, как пункт меню (org.gtk.Actions.Activate:
    # имя действия, пустой параметр, пустые platform-data)
    gdbus call --session --dest org.fancontrol.gui --object-path /org/fancontrol/gui \
        --method org.gtk.Actions.Activate quit "[]" "@a{sv} {}" >/dev/null 2>&1 \
        && pass "действие quit вызвано" || fail "не удалось вызвать действие quit"
    for i in $(seq 1 10); do kill -0 "$GUI_PID" 2>/dev/null || break; sleep 0.5; done
    kill -0 "$GUI_PID" 2>/dev/null && { fail "программа не завершилась"; kill "$GUI_PID"; } || pass "программа завершилась по «Выход»"
    GUI_PID=""
    check_eq "fan1_manual = 0 после выхода программы" "0" "$(cat "$SMC/fan1_manual")"
    check_eq "fan2_manual = 0 после выхода программы" "0" "$(cat "$SMC/fan2_manual")"
    check_eq "настройки сохранены" "1" "$(grep -c '^MaxTemp=85' "$XDG/fancontrol-gui/config.ini")"
else
    echo "  пропущено: нет gdbus"
    kill "$GUI_PID"; GUI_PID=""
fi

if command -v gdbus >/dev/null 2>&1; then
echo "== 6b. Графическая программа: выход с фиксацией оборотов =="
echo 0 > "$SMC/fan1_manual"
echo 0 > "$SMC/fan2_manual"
FANCONTROL_HWMON_ROOT="$SYS" XDG_CONFIG_HOME="$XDG" "$GUI" --hidden >"$TMP/gui3.log" 2>&1 &
GUI_PID=$!
if wait_file "$SMC/fan1_manual" 1 8 && wait_file "$SMC/fan1_output" 2117 8; then pass "управление включено"; else fail "управление не включилось"; cat "$TMP/gui3.log"; fi
check_eq "fan2 под управлением" "3700" "$(cat "$SMC/fan2_output")"
# Действие quit-keep — то, что делает пункт «Выйти, зафиксировав обороты» после подтверждения.
gdbus call --session --dest org.fancontrol.gui --object-path /org/fancontrol/gui \
    --method org.gtk.Actions.Activate quit-keep "[]" "@a{sv} {}" >/dev/null 2>&1 \
    && pass "действие quit-keep вызвано" || fail "не удалось вызвать действие quit-keep"
for i in $(seq 1 10); do kill -0 "$GUI_PID" 2>/dev/null || break; sleep 0.5; done
kill -0 "$GUI_PID" 2>/dev/null && { fail "программа не завершилась"; kill "$GUI_PID"; } || pass "программа завершилась с фиксацией"
GUI_PID=""
sleep 1   # если бы помощник вернул вентиляторы системе, это случилось бы сейчас
check_eq "fan1_manual = 1 после выхода с фиксацией" "1" "$(cat "$SMC/fan1_manual")"
check_eq "fan2_manual = 1 после выхода с фиксацией" "1" "$(cat "$SMC/fan2_manual")"
check_eq "fan1_output остался прежним" "2117" "$(cat "$SMC/fan1_output")"
check_eq "fan2_output остался прежним" "3700" "$(cat "$SMC/fan2_output")"
if pgrep -f "^$HELPER --sys-root" >/dev/null; then fail "помощник не завершился"; else pass "помощник завершился"; fi

# Управление приостановлено — фиксировать нечего, выход обычный, вентиляторы системе.
echo 0 > "$SMC/fan1_manual"
FANCONTROL_HWMON_ROOT="$SYS" XDG_CONFIG_HOME="$XDG" "$GUI" --hidden >"$TMP/gui4.log" 2>&1 &
GUI_PID=$!
wait_file "$SMC/fan1_manual" 1 8 || { fail "управление не включилось"; cat "$TMP/gui4.log"; }
gdbus call --session --dest org.fancontrol.gui --object-path /org/fancontrol/gui \
    --method org.gtk.Actions.Activate toggle-control "[]" "@a{sv} {}" >/dev/null 2>&1
if wait_file "$SMC/fan1_manual" 0 6; then pass "управление приостановлено"; else fail "управление не приостановилось"; fi
gdbus call --session --dest org.fancontrol.gui --object-path /org/fancontrol/gui \
    --method org.gtk.Actions.Activate quit-keep "[]" "@a{sv} {}" >/dev/null 2>&1
for i in $(seq 1 10); do kill -0 "$GUI_PID" 2>/dev/null || break; sleep 0.5; done
kill -0 "$GUI_PID" 2>/dev/null && { fail "программа не завершилась"; kill "$GUI_PID"; } || pass "программа завершилась"
GUI_PID=""
sleep 1
check_eq "при приостановленном управлении вентиляторы остаются системе" "0" "$(cat "$SMC/fan1_manual")"
fi

echo "== 7. Графическая программа: аварийное завершение (SIGKILL) =="
echo 0 > "$SMC/fan1_manual"
echo 0 > "$SMC/fan2_manual"
FANCONTROL_HWMON_ROOT="$SYS" XDG_CONFIG_HOME="$XDG" "$GUI" --hidden >"$TMP/gui2.log" 2>&1 &
GUI_PID=$!
if wait_file "$SMC/fan1_manual" 1 8; then pass "ручной режим включён"; else fail "ручной режим не включён"; cat "$TMP/gui2.log"; fi
HELPERS="$(pgrep -f "^$HELPER --sys-root" || true)"
[[ -n "$HELPERS" ]] && pass "помощник запущен" || fail "помощник не найден"
kill -9 "$GUI_PID" 2>/dev/null || true
GUI_PID=""
# Помощник должен увидеть EOF и вернуть вентиляторы системе
if wait_file "$SMC/fan1_manual" 0 5; then pass "после SIGKILL вентиляторы вернулись системе"; else fail "вентиляторы остались в ручном режиме"; fi
check_eq "fan2_manual = 0" "0" "$(cat "$SMC/fan2_manual")"
sleep 1
if pgrep -f "^$HELPER --sys-root" >/dev/null; then fail "помощник не завершился"; else pass "помощник завершился"; fi

echo
if ((FAILED > 0)); then
    echo "ИТОГО: не прошло — $FAILED"
    exit 1
fi
echo "ИТОГО: все тесты пройдены"
