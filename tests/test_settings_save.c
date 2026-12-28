/*
 * test_settings_save.c — проверка автоматического сохранения настроек.
 *
 * Программа компилируется вместе с этим тестом (main.c подключается объектом
 * с переименованным main()). Тест строит настоящее окно настроек вне экрана,
 * меняет значения теми же виджетами, которыми пользуется человек, и проверяет:
 *   1) изменения сами легли в config.ini (сохранение отложено на полсекунды);
 *   2) при «следующем запуске» они читаются обратно.
 *
 * Работает на поддельном sysfs, вентиляторы не трогает.
 */
#include "app.h"
#include "control.h"
#include "i18n.h"

#include <libintl.h>
#include <locale.h>

#include <glib/gstdio.h> /* g_unlink, g_rmdir */

#include <math.h>

static gint failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            g_printerr("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

static gboolean leave_loop(gpointer user_data)
{
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

/* Строки списка датчиков, прошедшие поиск. */
static guint visible_sensors(void)
{
    guint n = 0;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(fc.sensor_list));
    for (GList *l = rows; l != NULL; l = l->next)
        n += gtk_widget_get_child_visible(GTK_WIDGET(l->data));
    g_list_free(rows);
    return n;
}

/* «Щелчок» по строке списка датчиков (n — номер среди всех датчиков). */
static void pick_sensor(guint n)
{
    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(fc.sensor_list), n);
    g_signal_emit_by_name(fc.sensor_list, "row-activated", row, fc.sensor_list);
}

/* Естественная высота, которую список запросит у панели. */
static gint sensor_list_natural_height(void)
{
    gint natural = 0;
    gtk_widget_get_preferred_height(fc.sensor_scroll, NULL, &natural);
    return natural;
}

/* Ввести текст в поле поиска — как это делает пользователь. */
static void set_search(const gchar *text)
{
    gtk_entry_set_text(GTK_ENTRY(fc.sensor_search), text);
}

/* Язык интерфейса: без перевода показывается исходный английский текст, с
 * русским переводом — русский, формы числа — по правилам русского языка.
 * Русской локали в системе может не быть — тогда эта часть пропускается. */
static void check_translations(void)
{
    gchar *saved = g_strdup(setlocale(LC_MESSAGES, NULL));

    if (setlocale(LC_MESSAGES, "ru_RU.UTF-8") != NULL) {
        CHECK(g_strcmp0(fc_gettext("Quit"), "Выход") == 0);
        CHECK(g_strcmp0(fc_gettext("Fan Control"), "Управление вентиляторами") == 0);
        CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 1), "%u вентилятор") == 0);
        CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 3), "%u вентилятора") == 0);
        CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 5), "%u вентиляторов") == 0);
        CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 12), "%u вентиляторов") == 0); /* 11–14 — «ов» */
    } else {
        g_print("  ..  локаль ru_RU.UTF-8 не установлена — перевод проверен только частично\n");
    }

    setlocale(LC_MESSAGES, "C");
    CHECK(g_strcmp0(fc_gettext("Quit"), "Quit") == 0);
    CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 1), "%u fan") == 0);
    CHECK(g_strcmp0(fc_ngettext("%u fan", "%u fans", 2), "%u fans") == 0);

    setlocale(LC_MESSAGES, saved != NULL ? saved : "C");
    g_free(saved);
}

int main(int argc, char **argv)
{
    /* Системного перевода в тесте нет (LOCALEDIR указывает в пустоту), поэтому
     * на русской системе каталогом должен стать build/locale. */
    fc_init_locale();
    const gchar *system_lang = g_getenv("LANGUAGE") != NULL ? g_getenv("LANGUAGE")
                           : g_getenv("LC_ALL") != NULL ? g_getenv("LC_ALL")
                           : g_getenv("LC_MESSAGES") != NULL ? g_getenv("LC_MESSAGES") : g_getenv("LANG");
    if (system_lang != NULL && g_str_has_prefix(system_lang, "ru"))
        CHECK(g_strcmp0(bindtextdomain(FC_GETTEXT_PACKAGE, NULL), DEV_LOCALE_DIR) == 0);
    /* Сам перевод проверяем из build/locale на любой системе. */
    bindtextdomain(FC_GETTEXT_PACKAGE, DEV_LOCALE_DIR);
    check_translations();
    gtk_init(&argc, &argv);

    hwmon_set_root(g_getenv("FANCONTROL_HWMON_ROOT"));
    fc.dry_run = TRUE;
    fc.cfg = config_load();
    fc.devs = hwmon_scan();
    fc.fans_ui = g_ptr_array_new_with_free_func(g_free);

    /* Окно вне экрана. */
    GtkWidget *off = gtk_offscreen_window_new();
    gtk_container_add(GTK_CONTAINER(off), settings_pane_new(&fc));
    app_settings_changed(&fc); /* выбрать устройства и построить строки таблицы */
    settings_sync(&fc);

    CHECK(fc.fan_dev != NULL && fc.fans_ui->len == 2);
    CHECK(fc.cfg->min_temp == 50 && fc.cfg->max_temp == 85);
    CHECK(fc.cfg->ramp_percent == 30); /* умолчание: минимум до 61 °C, дальше разгон */
    CHECK(config_ramp_temp(fc.cfg) == 61);
    CHECK(fc.sensor != NULL && fc.sensor->index == 1);

    /* Меняем настройки — те же обработчики, что и при вводе пользователем. */
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.max_spin), 80);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.min_spin), 55);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.interval_spin), 3);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fc.tray_check), FALSE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(((FanUi *)fc.fans_ui->pdata[0])->row_coef), 1.25);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(((FanUi *)fc.fans_ui->pdata[1])->row_coef), 0.4);
    /* Начало разгона задаётся долей диапазона: при изменении минимума или
     * максимума его не нужно править — кривая просто следует за диапазоном,
     * а рядом показывается получающийся градус. */
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.ramp_spin), 48);
    CHECK(fc.cfg->ramp_percent == 48);
    CHECK(config_ramp_temp(fc.cfg) == 67); /* 55 + 25 * 0.48 */
    CHECK(strstr(gtk_label_get_text(GTK_LABEL(fc.ramp_label)),
                 g_strdup_printf(_("%% of the range — minimum up to %d °C"), 67)) != NULL);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.min_spin), 60);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.max_spin), 85);
    CHECK(fc.cfg->ramp_percent == 48); /* само не изменилось */
    CHECK(config_ramp_temp(fc.cfg) == 72); /* 60 + 25 * 0.48 */
    CHECK(strstr(gtk_label_get_text(GTK_LABEL(fc.ramp_label)),
                 g_strdup_printf(_("%% of the range — minimum up to %d °C"), 72)) != NULL);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.min_spin), 55);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fc.max_spin), 80);
    CHECK(config_ramp_temp(fc.cfg) == 67);
    /* Другой датчик: как щелчок по второй строке списка. */
    pick_sensor(1);

    CHECK(fc.sensor != NULL && fc.sensor->index == 2);
    CHECK(strstr(gtk_label_get_text(GTK_LABEL(fc.sensor_label)), "temp2") != NULL);

    /* Поиск по списку датчиков фильтрует его сразу же, при каждом изменении текста. */
    set_search("JUNCTION");                                         /* без учёта регистра */
    CHECK(visible_sensors() == 1);
    set_search("ничего-подходящего");
    CHECK(visible_sensors() == 0);
    CHECK(gtk_widget_get_visible(fc.sensor_empty));                /* вместо пустого окна — надпись */
    CHECK(!gtk_widget_get_visible(fc.sensor_scroll));
    g_signal_emit_by_name(fc.sensor_search, "activate");           /* Enter при пустом результате */
    CHECK(fc.sensor != NULL && fc.sensor->index == 2);               /* ничего не меняется */
    set_search("edge");
    CHECK(visible_sensors() == 1);
    CHECK(!gtk_widget_get_visible(fc.sensor_empty));               /* надпись уступает место списку */
    CHECK(gtk_widget_get_visible(fc.sensor_scroll));
    g_signal_emit_by_name(fc.sensor_search, "activate");           /* Enter выбирает первый результат */
    CHECK(fc.sensor != NULL && fc.sensor->index == 1);
    set_search("");
    CHECK(visible_sensors() == 2);

    /* Панель подстраивается под список: короткий — маленький, без пустого места
     * (длинный проверен ниже, на сорока датчиках). GtkTreeView здесь сообщал
     * высоту 0 — панель получала её случайно. Порог относительный: высота
     * строки зависит от шрифта и темы, в других дистрибутивах она другая. */
    set_search("edge");
    gint one_row = sensor_list_natural_height();
    set_search("");
    gint two_rows = sensor_list_natural_height();
    CHECK(two_rows > one_row);
    CHECK(one_row < (two_rows - one_row) * 3);

    pick_sensor(1);                                                /* снова второй датчик */

    /* Применились сразу. */
    CHECK(fc.cfg->min_temp == 55 && fc.cfg->max_temp == 80 && fc.cfg->interval == 3);
    CHECK(fc.cfg->ramp_percent == 48);
    CHECK(!fc.cfg->tray_label);
    CHECK(fc.sensor != NULL && fc.sensor->index == 2);

    /* Даём циклу событий отработать: сохранение отложено на 0,5 с. */
    g_timeout_add(1200, leave_loop, NULL);
    gtk_main();

    /* Файл на месте и читается — как при следующем запуске. */
    gchar *path = config_path();
    CHECK(g_file_test(path, G_FILE_TEST_EXISTS));
    g_free(path);

    Config *loaded = config_load();
    CHECK(loaded->min_temp == 55 && loaded->max_temp == 80);
    CHECK(loaded->interval == 3);
    CHECK(loaded->ramp_percent == 48);
    CHECK(!loaded->tray_label);
    CHECK(fabs(config_get_coef(loaded, "fan1") - 1.25) < 1e-9);
    CHECK(fabs(config_get_coef(loaded, "fan2") - 0.4) < 1e-9);
    CHECK(fabs(config_get_coef(loaded, "fan3") - 1.0) < 1e-9); /* не задан — умолчание */
    CHECK(loaded->sensor_index == 2);
    CHECK(g_strcmp0(loaded->sensor_id, fc.cfg->sensor_id) == 0);
    CHECK(g_strcmp0(loaded->fan_id, fc.cfg->fan_id) == 0);
    config_free(loaded);

    /* В файле коэффициенты записаны коротко и разборчиво. */
    path = config_path();
    gchar *text = NULL;
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "fan1=1.25") != NULL);
    CHECK(text != NULL && strstr(text, "fan2=0.40") != NULL);
    CHECK(text != NULL && strstr(text, "RampPercent=48") != NULL);

    /* Опечатка в файле не ломает программу: такой коэффициент просто равен 1.0. */
    gchar *fixed = text != NULL ? g_strconcat(text, "fan9=abc\n", NULL) : NULL;
    g_free(text);
    CHECK(fixed != NULL && g_file_set_contents(path, fixed, -1, NULL));

    Config *typo = config_load();
    CHECK(fabs(config_get_coef(typo, "fan9") - 1.0) < 1e-9);
    CHECK(fabs(config_get_coef(typo, "fan1") - 1.25) < 1e-9); /* остальные на месте */
    config_free(typo);

    /* Большие коэффициенты читаются из файла как есть, сверх FC_COEF_MAX —
     * обрезаются до него; поле в окне имеет тот же диапазон. */
    CHECK(g_file_set_contents(path, "[FanCoef]\nfan1=12.5\nfan2=99\n", -1, NULL));
    Config *large = config_load();
    CHECK(fabs(config_get_coef(large, "fan1") - 12.5) < 1e-9);
    CHECK(config_get_coef(large, "fan2") == FC_COEF_MAX);
    config_free(large);
    gdouble lo = -1.0, hi = -1.0;
    gtk_spin_button_get_range(GTK_SPIN_BUTTON(((FanUi *)fc.fans_ui->pdata[0])->row_coef), &lo, &hi);
    CHECK(lo == FC_COEF_MIN && hi == FC_COEF_MAX);

    /* Файл от прежней версии программы, где начала разгона нет: берётся 30 %.
     * Значение вне 0..100 ограничивается; устаревший ключ RampStart (в градусах,
     * из недолгой промежуточной версии) не мешает. Файл после проверки
     * возвращаем как был. */
    CHECK(g_file_set_contents(path, "[Control]\nMinTemp=50\nMaxTemp=90\n", -1, NULL));
    Config *old_file = config_load();
    CHECK(old_file->ramp_percent == 30);
    CHECK(config_ramp_temp(old_file) == 62); /* 50 + 40 * 0.3 */
    config_free(old_file);
    CHECK(g_file_set_contents(path, "[Control]\nMinTemp=50\nMaxTemp=90\nRampPercent=200\n", -1, NULL));
    old_file = config_load();
    CHECK(old_file->ramp_percent == 100);
    config_free(old_file);
    CHECK(g_file_set_contents(path, "[Control]\nMinTemp=50\nMaxTemp=90\nRampPercent=-5\n", -1, NULL));
    old_file = config_load();
    CHECK(old_file->ramp_percent == 0);
    config_free(old_file);
    CHECK(g_file_set_contents(path, "[Control]\nMinTemp=50\nMaxTemp=90\nRampStart=70\n", -1, NULL));
    old_file = config_load();
    CHECK(old_file->ramp_percent == 30); /* устаревший ключ в градусах игнорируется */
    config_free(old_file);
    CHECK(fixed != NULL && g_file_set_contents(path, fixed, -1, NULL));
    g_free(fixed);
    g_free(path);

    /* Окно, построенное по этим настройкам (как после перезапуска), показывает то же. */
    Config *again = config_load();
    g_free(fc.cfg->sensor_id);
    fc.cfg->sensor_id = g_strdup(again->sensor_id);
    fc.cfg->sensor_index = again->sensor_index;
    fc.cfg->min_temp = again->min_temp;
    fc.cfg->ramp_percent = again->ramp_percent;
    fc.cfg->max_temp = again->max_temp;
    fc.cfg->interval = again->interval;
    fc.cfg->tray_label = again->tray_label;
    config_free(again);
    app_settings_changed(&fc);
    settings_sync(&fc);
    CHECK(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fc.min_spin)) == 55);
    CHECK(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fc.max_spin)) == 80);
    CHECK(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fc.ramp_spin)) == 48);
    CHECK(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fc.interval_spin)) == 3);
    CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fc.tray_check)));
    CHECK(fabs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(((FanUi *)fc.fans_ui->pdata[0])->row_coef)) - 1.25) < 1e-9);
    CHECK(fc.sensor != NULL && fc.sensor->index == 2);
    CHECK(strstr(gtk_label_get_text(GTK_LABEL(fc.sensor_label)), "temp2") != NULL);

    /* Регрессия: окно, открытое пользователем, должно показывать все элементы.
     * Когда-то раскрывалось только само окно — пользователь видел пустое белое
     * поле. Окно здесь вне экрана, на дисплей ничего не выводится. */
    fc.window = off;
    app_show_window(&fc);
    CHECK(gtk_widget_get_visible(fc.window));
    CHECK(gtk_widget_get_visible(fc.sensor_button));
    CHECK(gtk_widget_get_visible(fc.sensor_search));     /* содержимое панели готово к показу */
    CHECK(gtk_widget_get_visible(fc.sensor_list));
    CHECK(gtk_widget_get_visible(fc.sensor_scroll));     /* список, а не надпись */
    CHECK(!gtk_widget_get_visible(fc.sensor_empty));
    CHECK(!gtk_widget_get_visible(fc.sensor_popover));   /* но сама панель не выскакивает сама */
    CHECK(gtk_widget_get_visible(fc.max_spin));
    CHECK(gtk_widget_get_visible(fc.ramp_spin));
    CHECK(gtk_widget_get_visible(fc.ramp_label));
    CHECK(gtk_widget_get_visible(fc.autostart_check));
    CHECK(gtk_widget_get_visible(fc.status_label));
    CHECK(gtk_widget_get_visible(fc.fans_grid));
    CHECK(gtk_widget_get_visible(((FanUi *)fc.fans_ui->pdata[0])->row_coef));
    CHECK(!gtk_widget_get_visible(fc.retry_button)); /* помощник не нужен — кнопка скрыта */

    /* Длинный список (как на самом деле: у applesmc 49 датчиков) не расползается
     * на весь экран: под него запрашивается не больше десяти строк (320 px).
     * Для этого строим ещё одну панель на поддельном дереве с сорока датчиками.
     * Окно и данные, как и первая панель, живут до конца теста: GTK при
     * разрушении внеэкранного окна с GtkPopover сыплет критами. */
    gchar *many = g_dir_make_tmp("fancontrol-sensorsXXXXXX", NULL);
    gchar *classdir = g_build_filename(many, "class", NULL);
    gchar *hwdir = g_build_filename(classdir, "hwmon", NULL);
    gchar *dir = g_build_filename(hwdir, "hwmon0", NULL);
    g_mkdir_with_parents(dir, 0700);
    gchar *fpath = g_build_filename(dir, "name", NULL);
    g_file_set_contents(fpath, "many", -1, NULL); /* без label — только tempN */
    g_free(fpath);
    for (guint i = 1; i <= 40; i++) {
        fpath = g_strdup_printf("%s/temp%u_input", dir, i);
        g_file_set_contents(fpath, "40000", -1, NULL);
        g_free(fpath);
    }

    gchar *saved_root = g_strdup(hwmon_get_root());
    hwmon_set_root(many);
    App big = { .cfg = config_load(), .fans_ui = g_ptr_array_new_with_free_func(g_free) };
    big.devs = hwmon_scan();
    hwmon_set_root(saved_root);
    g_free(saved_root);
    CHECK(big.devs->len == 1);

    GtkWidget *win = gtk_offscreen_window_new();
    gtk_container_add(GTK_CONTAINER(win), settings_pane_new(&big));
    gtk_widget_show_all(win);
    gint natural = 0;
    gtk_widget_get_preferred_height(big.sensor_scroll, NULL, &natural);
    CHECK(natural > 200 && natural <= 322);      /* не выше десяти строк (+ рамка) */

    for (guint i = 1; i <= 40; i++) {
        fpath = g_strdup_printf("%s/temp%u_input", dir, i);
        g_unlink(fpath);
        g_free(fpath);
    }
    fpath = g_build_filename(dir, "name", NULL);
    g_unlink(fpath);
    g_free(fpath);
    g_rmdir(dir);
    g_free(dir);
    g_rmdir(hwdir);
    g_free(hwdir);
    g_rmdir(classdir);
    g_free(classdir);
    g_rmdir(many);
    g_free(many);

    /* Меню значка: «Выйти, зафиксировав обороты» стоит прямо перед «Выходом»
     * и доступен, только когда программа управляет вентиляторами по-настоящему
     * (не в демо-режиме). Значок в трее на приватной шине D-Bus никуда не
     * выводится. */
    build_indicator();
    settings_rebuild_fans(&fc); /* build_indicator пересоздаёт список вентиляторов */
    GList *items = gtk_container_get_children(GTK_CONTAINER(fc.menu));
    gint keep_pos = -1, quit_pos = -1, pos = 0;
    for (GList *l = items; l != NULL; l = l->next, pos++) {
        const gchar *label = gtk_menu_item_get_label(GTK_MENU_ITEM(l->data));
        /* Названия сравниваем через тот же перевод, что и меню, — тест не
         * зависит от языка системы. */
        if (g_strcmp0(label, _("Quit, keeping fan speeds")) == 0)
            keep_pos = pos;
        if (g_strcmp0(label, _("Quit")) == 0)
            quit_pos = pos;
    }
    g_list_free(items);
    CHECK(keep_pos >= 0 && quit_pos == keep_pos + 1);

    fc.dry_run = FALSE; /* до сих пор был демо-режим */
    fc.controlling = TRUE;
    app_set_control_widgets(&fc);
    CHECK(gtk_widget_is_sensitive(fc.keep_item));
    fc.controlling = FALSE;
    app_set_control_widgets(&fc);
    CHECK(!gtk_widget_is_sensitive(fc.keep_item));
    fc.controlling = TRUE;
    fc.dry_run = TRUE;
    app_set_control_widgets(&fc);
    CHECK(!gtk_widget_is_sensitive(fc.keep_item));
    fc.dry_run = FALSE;
    fc.controlling = FALSE;

    if (failures > 0) {
        g_printerr("test_settings_save: не прошло проверок: %d\n", failures);
        return 1;
    }
    g_print("  ok   настройки: изменения в окне сохраняются и восстанавливаются при запуске;\n"
            "       открытое окно показывает все элементы, список датчиков с поиском компактный\n");
    return 0;
}
