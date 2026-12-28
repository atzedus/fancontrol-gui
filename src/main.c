/*
 * fancontrol-gui — управление оборотами вентиляторов по температуре выбранного
 * датчика. GTK3 + значок в трее (XAppStatusIcon — родной для Linux Mint способ,
 * libxapp).
 *
 * Как это устроено:
 *
 *   fancontrol-gui (от обычного пользователя)
 *     ├─ читает /sys/class/hwmon (температура, обороты — доступны всем)
 *     ├─ считает нужные обороты (control.c)
 *     └─ отдаёт команды помощнику
 *              │  stdin/stdout
 *              ▼
 *   fancontrol-helper (от root, запускается через pkexec)
 *     └─ пишет fanN_manual / fanN_output и не даёт выйти за fanN_min..fanN_max
 *
 * При выходе программы (в том числе аварийном) помощник возвращает вентиляторы
 * системному управлению. Единственное исключение — «Выйти, зафиксировав обороты»:
 * тогда вентиляторы остаются в ручном режиме на текущих оборотах.
 *
 * Сборка и установка: см. README.ru.md и build.sh.
 */
#include "app.h"
#include "control.h"
#include "i18n.h"

#include <stdarg.h>
#include <unistd.h>

#define ICON_NAME       "org.fancontrol.gui"
#define ICON_NAME_HOT   "org.fancontrol.gui-hot"

/* Сколько тактов терпеть нечитающийся датчик, прежде чем отдать вентиляторы системе. */
#define LOST_TICKS_LIMIT 3

/* Повторы запуска помощника при автозапуске (когда служба ещё не готова). */
#define HELPER_START_RETRIES  3
#define HELPER_RETRY_SECONDS 10

App fc;

/* ---------- параметры командной строки ---------- */

static gboolean opt_hidden = FALSE;
static gboolean opt_dry_run = FALSE;
static gboolean opt_version = FALSE;
static gchar   *opt_screenshot = NULL;

/* ---------- вперед ---------- */

static void     app_save_soon(void);
static void     app_start_tick(void);
static void     app_stop_tick(void);
static void     app_start_control(void);
static gboolean app_resolve_devices(void);
static void     app_apply_devices(gboolean fans_changed);
static void     set_control_mode(App *a, gboolean manual);
static void     update_indicator(App *a);
static void     rebuild_fan_items(void);
static void     on_helper_ready(Helper *h, GError *error, gpointer user_data);
static void     on_helper_dead(Helper *h, gpointer user_data);

/* ---------- статус и уведомления ---------- */

void app_set_status(App *a, const gchar *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    gchar *text = g_strdup_vprintf(fmt, ap);
    va_end(ap);

    if (g_strcmp0(text, a->status_text) == 0) {
        g_free(text);
        return;
    }
    g_free(a->status_text);
    a->status_text = text;
    g_debug(_("status: %s"), text);
    if (a->status_label != NULL)
        gtk_label_set_text(GTK_LABEL(a->status_label), text);
}

void app_notify(App *a, const gchar *title, const gchar *body)
{
    GNotification *n = g_notification_new(title);
    g_notification_set_body(n, body);
    g_notification_set_priority(n, G_NOTIFICATION_PRIORITY_NORMAL);
    g_application_send_notification(G_APPLICATION(a->app), "fancontrol-notice", n);
    g_object_unref(n);
}

void app_show_window(App *a)
{
    if (a->window == NULL)
        return;
    settings_sync(a);
    settings_update_live(a);
    /* gtk_widget_show() раскрыл бы только само окно — получилось бы пустое
     * белое поле. Нужны и все элементы внутри; кнопку «Повторить подключение»
     * show_all не трогает (у неё no-show-all), её видимость задаёт статус. */
    gtk_widget_show_all(a->window);
    /* Окну вне экрана (GtkOffscreenWindow, используется в тестах и для
     * --screenshot) «present» не нужен — у него его и нет. */
    if (!GTK_IS_OFFSCREEN_WINDOW(a->window))
        gtk_window_present(GTK_WINDOW(a->window));
}

/* Состояние переключателей «Управлять вентиляторами» (в трее и в окне). */
void app_set_control_widgets(App *a)
{
    gboolean active = !a->paused;

    a->in_update = TRUE;
    if (a->control_item != NULL)
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(a->control_item), active);
    if (a->control_check != NULL)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->control_check), active);
    a->in_update = FALSE;

    if (a->retry_button != NULL) {
        gboolean need_helper = !a->dry_run && a->sensor != NULL && a->fan_dev != NULL &&
                               a->fans_ui != NULL && a->fans_ui->len > 0 &&
                               !a->helper_starting && !helper_is_alive(a->helper);
        gtk_widget_set_visible(a->retry_button, need_helper);
    }

    /* Зафиксировать обороты можно только тогда, когда программа ими управляет. */
    if (a->keep_item != NULL)
        gtk_widget_set_sensitive(a->keep_item, a->controlling && !a->dry_run);
}

void app_set_paused(App *a, gboolean paused)
{
    if (a->paused != paused) {
        a->paused = paused;
        if (paused && a->controlling)
            set_control_mode(a, FALSE);
        if (!paused)
            a->controlling = FALSE; /* следующий такт снова включит ручной режим */
    }
    app_set_control_widgets(a);
    update_indicator(a);
}

void app_retry(App *a)
{
    app_start_control();
}

/* ---------- значок в трее ---------- */

/* Имя из темы значков, а если программа не установлена — путь к SVG из исходников. */
static gchar *icon_lookup(const gchar *name, const gchar *file)
{
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    if (theme != NULL && gtk_icon_theme_has_icon(theme, name))
        return g_strdup(name);
    gchar *path = g_build_filename(DEV_ICON_DIR, "scalable", "apps", file, NULL);
    if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
        return path;
    g_free(path);
    return g_strdup(name);
}

static void on_tray_control_activate(GtkMenuItem *item, gpointer user_data)
{
    app_set_paused(&fc, !gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(item)));
}

static void on_tray_settings_activate(GtkMenuItem *item, gpointer user_data)
{
    app_show_window(&fc);
}

static void on_tray_quit_activate(GtkMenuItem *item, gpointer user_data)
{
    g_application_quit(G_APPLICATION(fc.app));
}

/*
 * Выйти, оставив вентиляторы на текущих оборотах: помощник получает KEEP и
 * завершается, не возвращая управление системе. Если подтвердить команду не
 * удалось, вентиляторы возвращаются системе, как при обычном выходе.
 */
static void app_quit_keep(App *a)
{
    if (!a->controlling || a->helper == NULL) {
        /* Вентиляторами управляет система — фиксировать нечего, обычный выход. */
        g_application_quit(G_APPLICATION(a->app));
        return;
    }

    Helper *h = a->helper;
    a->helper = NULL; /* on_shutdown больше не станет отправлять QUIT */
    app_stop_tick();  /* больше ничего не записываем — фиксируем то, что есть */
    a->controlling = FALSE;
    if (helper_keep(h)) {
        g_debug("%s", _("exit: the fans stay at their current speeds"));
        app_notify(a, _("Fan speeds fixed"),
                   _("The program has exited and no longer watches the temperature. Start the program again to "
                      "restore control."));
    }
    g_application_quit(G_APPLICATION(a->app));
}

/*
 * «Выйти, зафиксировав обороты»: как «Выход», но вентиляторы остаются в ручном
 * режиме на текущих оборотах. После выхода за температурой никто не следит,
 * поэтому действие доступно только при включённом управлении и спрашивает
 * подтверждение.
 */

/* Диалог подтверждения (не показан). Enter по умолчанию — «Отмена». */
static GtkWidget *keep_confirm_dialog_new(void)
{
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(fc.window), GTK_DIALOG_DESTROY_WITH_PARENT,
                                               GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s",
                                               _("Quit and keep the fan speeds?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
        _("After the program quits, the fans stay at the speeds set right now and stop following the temperature: "
           "they do not speed up when it gets hotter.\nControl returns the next time you start the program."));
    gtk_dialog_add_button(GTK_DIALOG(dialog), _("Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(dialog), _("Quit, keeping speeds"), GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    gtk_window_set_title(GTK_WINDOW(dialog), _("Fan Control"));
    return dialog;
}

static void on_tray_quit_keep_activate(GtkMenuItem *item, gpointer user_data)
{
    if (!fc.controlling || fc.dry_run)
        return;

    GtkWidget *dialog = keep_confirm_dialog_new();
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK)
        app_quit_keep(&fc);
    gtk_widget_destroy(dialog);
}

/* XAppStatusIcon сам выбирает способ отображения: нативный (аплет Cinnamon),
 * классический системный лоток или ничего. Полезно видеть в журнале. */
static void on_icon_state_changed(XAppStatusIcon *icon, XAppStatusIconState state, gpointer user_data)
{
    const gchar *names[] = { _("native X-Apps (panel applet)"), _("classic system tray"), _("no support") };
    g_debug(_("tray icon: %s"), names[CLAMP((gint)state, 0, 2)]);
}

void build_indicator(void)
{
    fc.icon_name = icon_lookup(ICON_NAME, ICON_NAME ".svg");
    fc.icon_hot = icon_lookup(ICON_NAME_HOT, ICON_NAME_HOT ".svg");

    fc.menu = gtk_menu_new();
    fc.temp_item = gtk_menu_item_new_with_label(_("Temperature: —"));
    gtk_widget_set_sensitive(fc.temp_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), fc.temp_item);

    /* Пункты вентиляторов вставляются сюда (rebuild_fan_items). */

    fc.control_item = gtk_check_menu_item_new_with_label(_("Control the fans"));
    g_signal_connect(fc.control_item, "activate", G_CALLBACK(on_tray_control_activate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), fc.control_item);

    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), gtk_separator_menu_item_new());
    GtkWidget *item = gtk_menu_item_new_with_label(_("Settings…"));
    g_signal_connect(item, "activate", G_CALLBACK(on_tray_settings_activate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), item);

    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), gtk_separator_menu_item_new());
    fc.keep_item = gtk_menu_item_new_with_label(_("Quit, keeping fan speeds"));
    g_signal_connect(fc.keep_item, "activate", G_CALLBACK(on_tray_quit_keep_activate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), fc.keep_item);

    item = gtk_menu_item_new_with_label(_("Quit"));
    g_signal_connect(item, "activate", G_CALLBACK(on_tray_quit_activate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(fc.menu), item);

    /* В меню уходят только видимые пункты. */
    gtk_widget_show_all(fc.menu);

    fc.fans_ui = g_ptr_array_new_with_free_func(g_free);
    rebuild_fan_items();

    fc.indicator = xapp_status_icon_new();
    xapp_status_icon_set_name(fc.indicator, "fancontrol-gui");
    xapp_status_icon_set_icon_name(fc.indicator, fc.icon_name);
    fc.icon_cur = g_strdup(fc.icon_name);
    xapp_status_icon_set_tooltip_text(fc.indicator, _("Fan Control"));
    /* Щелчок по значку открывает это меню. */
    xapp_status_icon_set_primary_menu(fc.indicator, GTK_MENU(fc.menu));
    g_signal_connect(fc.indicator, "state-changed", G_CALLBACK(on_icon_state_changed), NULL);
    xapp_status_icon_set_visible(fc.indicator, TRUE);
}

/* Перестраивает пункты меню и список FanUi по текущему устройству вентиляторов. */
static void rebuild_fan_items(void)
{
    for (guint i = 0; i < fc.fans_ui->len; i++) {
        FanUi *fu = fc.fans_ui->pdata[i];
        if (fu->menu_item != NULL)
            gtk_widget_destroy(fu->menu_item);
    }
    g_ptr_array_set_size(fc.fans_ui, 0);

    if (fc.fan_dev == NULL)
        return;

    for (guint i = 0; i < fc.fan_dev->fans->len; i++) {
        FanUi *fu = g_new0(FanUi, 1);
        fu->fan = fc.fan_dev->fans->pdata[i];
        fu->last_written = -1;
        if (fc.menu != NULL) {
            fu->menu_item = gtk_menu_item_new_with_label(fu->fan->label);
            gtk_widget_set_sensitive(fu->menu_item, FALSE);
            gtk_menu_shell_insert(GTK_MENU_SHELL(fc.menu), fu->menu_item, 1 + (gint)i);
            gtk_widget_show(fu->menu_item);
        }
        g_ptr_array_add(fc.fans_ui, fu);
    }
}

static void update_indicator(App *a)
{
    if (a->indicator == NULL)
        return;

    if (a->temp_valid && a->sensor != NULL) {
        /* Подпись рядом со значком. */
        if (a->cfg->tray_label) {
            gchar *label = g_strdup_printf("%d°C", a->cur_temp);
            xapp_status_icon_set_label(a->indicator, label);
            g_free(label);
        } else {
            xapp_status_icon_set_label(a->indicator, "");
        }

        /* При достижении максимальной температуры значок становится «горячим». */
        const gchar *icon = a->cur_temp >= a->cfg->max_temp ? a->icon_hot : a->icon_name;
        if (g_strcmp0(icon, a->icon_cur) != 0) {
            xapp_status_icon_set_icon_name(a->indicator, icon);
            g_free(a->icon_cur);
            a->icon_cur = g_strdup(icon);
        }

        gchar *title = hwmon_temp_title(a->sensor_dev, a->sensor);
        gchar *tooltip = g_strdup_printf(_("Fan Control — %d °C\n%s\nRange: %d–%d °C%s"),
                                         a->cur_temp, title, a->cfg->min_temp, a->cfg->max_temp,
                                         a->paused ? _("\nPaused") : "");
        if (g_strcmp0(tooltip, a->title_cur) != 0) {
            /* Аплет панели интерпретирует подсказку как Pango-разметку — экранируем. */
            gchar *escaped = g_markup_escape_text(tooltip, -1);
            xapp_status_icon_set_tooltip_text(a->indicator, escaped);
            g_free(escaped);
            g_free(a->title_cur);
            a->title_cur = tooltip;
        } else {
            g_free(tooltip);
        }

        gchar *text = g_strdup_printf(_("Temperature: %d °C   (%s)"), a->cur_temp, title);
        g_free(title);
        gtk_menu_item_set_label(GTK_MENU_ITEM(a->temp_item), text);
        g_free(text);
    } else {
        xapp_status_icon_set_label(a->indicator, "");
        gtk_menu_item_set_label(GTK_MENU_ITEM(a->temp_item), _("Temperature: no data"));
    }

    for (guint i = 0; i < a->fans_ui->len; i++) {
        FanUi *fu = a->fans_ui->pdata[i];
        gint rpm;
        gchar *text = hwmon_read_fan_rpm(fu->fan, &rpm)
                           ? g_strdup_printf(_("%s: %d rpm"), fu->fan->label, rpm)
                           : g_strdup_printf("%s: —", fu->fan->label);
        if (fu->menu_item != NULL)
            gtk_menu_item_set_label(GTK_MENU_ITEM(fu->menu_item), text);
        g_free(text);
    }

    app_set_control_widgets(a);
}

/* ---------- цикл управления ---------- */

/* Управление (пере)начинается: обороты считаются заново по текущей температуре
 * и применяются сразу, без плавного спуска от прежних значений. */
static void control_reset_state(App *a)
{
    a->act_temp_valid = FALSE;
    for (guint i = 0; i < a->fans_ui->len; i++) {
        FanUi *fu = a->fans_ui->pdata[i];
        fu->want = 0;
        fu->last_written = -1;
    }
}

static void set_control_mode(App *a, gboolean manual)
{
    if (manual)
        control_reset_state(a);

    if (a->dry_run) {
        a->controlling = manual;
        return;
    }
    if (a->helper == NULL)
        return;

    GError *error = NULL;
    if (!helper_set_mode(a->helper, manual, &error)) {
        app_set_status(a, _("Could not switch the fan mode: %s"), error->message);
        g_error_free(error);
        a->controlling = FALSE;
        return;
    }
    a->controlling = manual;
}

static gboolean control_ready(const App *a)
{
    return a->sensor != NULL && a->fan_dev != NULL && a->fans_ui->len > 0 &&
           (a->dry_run || helper_is_alive(a->helper));
}

static gboolean on_tick(gpointer user_data)
{
    App *a = user_data;
    gint temp = 0;

    if (a->sensor != NULL && hwmon_read_temp(a->sensor, &temp)) {
        a->temp_valid = TRUE;
        a->cur_temp = temp;
        a->lost_ticks = 0;
    } else {
        a->temp_valid = FALSE;
        a->lost_ticks++;
    }

    if (control_ready(a)) {
        if (a->paused) {
            if (a->controlling)
                set_control_mode(a, FALSE);
            app_set_status(a, "%s", _("Control paused — the fans are managed by the system"));
        } else if (a->lost_ticks > LOST_TICKS_LIMIT) {
            if (a->controlling)
                set_control_mode(a, FALSE);
            app_set_status(a, "%s", _("Temperature sensor unavailable — the fans are managed by the system"));
        } else {
            if (!a->controlling)
                set_control_mode(a, TRUE);
            if (a->controlling) {
                gchar *title = hwmon_temp_title(a->sensor_dev, a->sensor);
                app_set_status(a, _("Control on: %s — %d °C, minimum up to %d °C, maximum at %d °C%s"),
                               title, a->cur_temp, config_ramp_temp(a->cfg), a->cfg->max_temp,
                               a->dry_run ? _(" (demo mode, nothing is written)") : "");
                g_free(title);

                /*
                 * Обороты пересчитываются не по каждому показанию, а по правилу
                 * гистерезиса (control_need_update): рост температуры — сразу,
                 * снижение — когда стало на 2 °C холоднее. Пока цель та же,
                 * записанные обороты плавно к ней спускаются (control_approach).
                 */
                gboolean recompute = !a->act_temp_valid ||
                                     control_need_update(a->cur_temp, a->act_temp);
                if (recompute) {
                    a->act_temp = a->cur_temp;
                    a->act_temp_valid = TRUE;
                }

                for (guint i = 0; i < a->fans_ui->len; i++) {
                    FanUi *fu = a->fans_ui->pdata[i];
                    HwmonFan *f = fu->fan;
                    if (!f->has_limits)
                        continue;

                    if (recompute)
                        fu->want = control_target_rpm(a->act_temp, config_ramp_temp(a->cfg), a->cfg->max_temp,
                                                      f->min, f->max, config_get_coef(a->cfg, f->name));
                    gint target = control_approach(fu->last_written, fu->want, f->min, f->max,
                                                   (guint)CLAMP(a->cfg->interval, 1, 10));
                    if (a->dry_run) {
                        fu->last_written = target;
                        continue;
                    }

                    gint written = target;
                    GError *error = NULL;
                    if (!helper_set_fan(a->helper, f->name, target, &written, &error)) {
                        app_set_status(a, _("Could not set the speed of %s: %s — the fans have been returned to "
                                             "system control"),
                                       f->label, error->message);
                        g_error_free(error);
                        set_control_mode(a, FALSE);
                        break;
                    }
                    fu->last_written = written;
                }
            }
        }
    }

    update_indicator(a);
    settings_update_live(a);
    return G_SOURCE_CONTINUE;
}

static void app_stop_tick(void)
{
    if (fc.tick_id != 0) {
        g_source_remove(fc.tick_id);
        fc.tick_id = 0;
    }
}

static void app_start_tick(void)
{
    app_stop_tick();
    fc.tick_id = g_timeout_add_seconds(CLAMP(fc.cfg->interval, 1, 10), on_tick, &fc);
    on_tick(&fc);
}

/* Отменить отложенный повтор запуска помощника (если был). */
static void cancel_helper_retry(void)
{
    if (fc.helper_retry_id != 0) {
        g_source_remove(fc.helper_retry_id);
        fc.helper_retry_id = 0;
    }
}

/* Запуск (или перезапуск) управления с текущими настройками. */
static void app_start_control(void)
{
    cancel_helper_retry();
    app_stop_tick();
    fc.controlling = FALSE;

    if (fc.sensor == NULL || fc.fan_dev == NULL || fc.fans_ui->len == 0) {
        app_set_status(&fc, "%s", _("No temperature sensor or fans with fanN_output found. Check the settings."));
        update_indicator(&fc);
        settings_update_live(&fc);
        return;
    }

    if (fc.dry_run) {
        app_set_status(&fc, "%s", _("Demo mode (--dry-run): values are only displayed, the fans are not controlled."));
        app_start_tick();
        return;
    }

    /* Помощник уже работает (например, сменили только датчик) — просто продолжаем. */
    if (helper_is_alive(fc.helper)) {
        app_start_tick();
        return;
    }

    if (fc.helper_starting)
        return;

    gchar *path = helper_locate();
    if (path == NULL) {
        app_set_status(&fc, "%s", _("The helper fancontrol-helper was not found. Install the program: sudo "
                                     "./build.sh install"));
        if (!fc.start_hidden)
            app_show_window(&fc);
        app_set_control_widgets(&fc);
        return;
    }

    /* pkexec нужен, только если атрибуты не доступны на запись (запуск от root
     * или правила udev позволяют обойтись без него). Политика polkit по
     * умолчанию разрешает локальному пользователю запуск без пароля. */
    gboolean via_pkexec = geteuid() != 0 && !hwmon_fan_writable(((FanUi *)fc.fans_ui->pdata[0])->fan);
    fc.helper_starting = TRUE;
    app_set_status(&fc, "%s", via_pkexec ? _("Getting permission to control the fans…")
                                         : _("Starting the helper…"));
    app_set_control_widgets(&fc);
    /* Без установки помощник берёт перевод из build/locale (см. i18n.c). */
    const gchar *dev_locale_dir = g_file_test(DEV_LOCALE_DIR, G_FILE_TEST_IS_DIR) ? DEV_LOCALE_DIR : NULL;
    helper_start_async(path, via_pkexec, via_pkexec ? NULL : g_getenv("FANCONTROL_HWMON_ROOT"),
                       via_pkexec ? NULL : dev_locale_dir, on_helper_ready, NULL);
    g_free(path);
}

/* При автозапуске службы могли не успеть подняться — через несколько секунд пробуем снова. */
static gboolean on_helper_retry(gpointer user_data)
{
    fc.helper_retry_id = 0;
    app_start_control();
    return G_SOURCE_REMOVE;
}

static void on_helper_ready(Helper *h, GError *error, gpointer user_data)
{
    fc.helper_starting = FALSE;

    if (error != NULL) {
        g_debug(_("helper not started: %s"), error->message);
        app_set_status(&fc, _("Could not get permission to control the fans: %s. Press “Retry connection”."), error->message);
        app_set_control_widgets(&fc);
        if (fc.start_hidden) {
            /* Автозапуск: окно не раскрываем. Если права просто не дали —
             * повторять бессмысленно; иначе пробуем ещё несколько раз. */
            gboolean not_authorized = error->code == FC_HELPER_ERR_NOT_AUTHORIZED;
            if (!not_authorized && fc.helper_retries < HELPER_START_RETRIES) {
                fc.helper_retries++;
                g_debug(_("retrying the helper in %d s (attempt %d)"),
                        HELPER_RETRY_SECONDS, fc.helper_retries);
                fc.helper_retry_id = g_timeout_add_seconds(HELPER_RETRY_SECONDS, on_helper_retry, NULL);
            } else {
                gchar *body = g_strdup_printf(_("%s\nOpen the tray icon → “Settings” → “Retry connection”."),
                                              error->message);
                app_notify(&fc, _("Fan control has not started"), body);
                g_free(body);
            }
        } else {
            app_show_window(&fc);
        }
        g_error_free(error);
        return;
    }

    fc.helper_retries = 0;
    fc.helper = h;
    helper_set_on_dead(h, on_helper_dead, NULL);

    for (guint i = 0; i < fc.fans_ui->len; i++) {
        FanUi *fu = fc.fans_ui->pdata[i];
        if (!fu->fan->has_limits)
            continue;
        gint min = 0, max = 0;
        GError *err = NULL;
        if (!helper_add_fan(h, fu->fan->dir, fu->fan->name, &min, &max, &err)) {
            app_set_status(&fc, _("Could not register fan %s: %s"), fu->fan->label, err->message);
            g_error_free(err);
            fc.helper = NULL;
            helper_quit(h);
            app_set_control_widgets(&fc);
            return;
        }
        fu->fan->min = min;
        fu->fan->max = max;
    }

    g_debug(_("helper started, fans: %u"), fc.fans_ui->len);
    app_start_tick();
}

static void on_helper_dead(Helper *h, gpointer user_data)
{
    if (fc.helper == h)
        fc.helper = NULL;
    fc.controlling = FALSE;
    app_set_status(&fc, "%s", _("Lost contact with the helper. If the fans did not return to system control, press "
                                 "“Retry connection”."));
    app_set_control_widgets(&fc);
    update_indicator(&fc);
}

/* ---------- применение настроек ---------- */

/* Подгоняет fc.sensor / fc.fan_dev под cfg и возвращает TRUE, если устройство
 * вентиляторов изменилось. */
static gboolean app_resolve_devices(void)
{
    HwmonDev *old_fan_dev = fc.fan_dev;

    fc.sensor_dev = hwmon_find_by_id(fc.devs, fc.cfg->sensor_id);
    fc.sensor = hwmon_find_temp(fc.sensor_dev, fc.cfg->sensor_index);

    fc.fan_dev = hwmon_find_by_id(fc.devs, fc.cfg->fan_id);
    if (fc.fan_dev != NULL && fc.fan_dev->fans->len == 0)
        fc.fan_dev = NULL;

    /* Сохранённый выбор не найден — берём разумные значения по умолчанию. */
    if (fc.sensor == NULL) {
        static const gchar *prefer[] = { "amdgpu", "nouveau", "coretemp", "k10temp", "zenpower", "i915", "xe" };
        for (guint p = 0; p < G_N_ELEMENTS(prefer) && fc.sensor == NULL; p++)
            for (guint i = 0; i < fc.devs->len && fc.sensor == NULL; i++) {
                HwmonDev *dev = fc.devs->pdata[i];
                if (g_strcmp0(dev->name, prefer[p]) == 0 && dev->temps->len > 0) {
                    fc.sensor_dev = dev;
                    fc.sensor = dev->temps->pdata[0];
                }
            }
        for (guint i = 0; i < fc.devs->len && fc.sensor == NULL; i++) {
            HwmonDev *dev = fc.devs->pdata[i];
            if (dev->temps->len > 0) {
                fc.sensor_dev = dev;
                fc.sensor = dev->temps->pdata[0];
            }
        }
    }
    if (fc.fan_dev == NULL) {
        for (guint i = 0; i < fc.devs->len && fc.fan_dev == NULL; i++) {
            HwmonDev *dev = fc.devs->pdata[i];
            if (dev->fans->len > 0)
                fc.fan_dev = dev;
        }
    }

    /* Запоминаем фактический выбор. */
    g_free(fc.cfg->sensor_id);
    fc.cfg->sensor_id = fc.sensor_dev != NULL ? g_strdup(fc.sensor_dev->id) : NULL;
    fc.cfg->sensor_index = fc.sensor != NULL ? fc.sensor->index : 0;
    g_free(fc.cfg->fan_id);
    fc.cfg->fan_id = fc.fan_dev != NULL ? g_strdup(fc.fan_dev->id) : NULL;

    return fc.fan_dev != old_fan_dev;
}

static void app_apply_devices(gboolean fans_changed)
{
    app_stop_tick();
    if (fans_changed) {
        if (fc.helper != NULL) {
            helper_quit(fc.helper);
            fc.helper = NULL;
        }
        fc.controlling = FALSE;
        rebuild_fan_items();
        settings_rebuild_fans(&fc);
    }
    app_start_control();
}

void app_config_changed(App *a)
{
    app_save_soon();
    /* Диапазон или коэффициенты изменились — пересчитать обороты при следующем
     * такте, не дожидаясь, пока температура изменится на гистерезис. */
    a->act_temp_valid = FALSE;
    /* Если управление уже идёт — пересоздаём таймер (интервал мог измениться).
     * Если нет — настройки сохранятся и вступят в силу при запуске управления. */
    if (a->tick_id != 0)
        app_start_tick();
    settings_update_live(a);
}

/* Датчик или устройство вентиляторов выбраны заново. */
void app_settings_changed(App *a)
{
    gboolean fans_changed = app_resolve_devices();
    app_apply_devices(fans_changed);
    app_save_soon();
}

static gboolean on_save_timeout(gpointer user_data)
{
    fc.save_id = 0;
    GError *error = NULL;
    if (!config_save(fc.cfg, &error)) {
        g_warning(_("Could not save the settings: %s"), error->message);
        g_error_free(error);
    }
    return G_SOURCE_REMOVE;
}

static void app_save_soon(void)
{
    if (fc.save_id != 0)
        return;
    fc.save_id = g_timeout_add(500, on_save_timeout, NULL);
}

/* ---------- окно ---------- */

static gboolean on_window_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
    gtk_widget_hide(widget);
    if (!fc.tray_hint_shown) {
        fc.tray_hint_shown = TRUE;
        app_notify(&fc, _("The program is hidden in the tray"),
                   _("Fan control keeps running. To stop it, choose “Quit” in the tray icon menu."));
    }
    return TRUE;
}

static void build_window(void)
{
    fc.window = gtk_application_window_new(fc.app);
    gtk_window_set_title(GTK_WINDOW(fc.window), _("Fan Control"));
    gtk_window_set_icon_name(GTK_WINDOW(fc.window), ICON_NAME);
    gtk_window_set_default_size(GTK_WINDOW(fc.window), 720, -1);
    g_signal_connect(fc.window, "delete-event", G_CALLBACK(on_window_delete), NULL);
    gtk_container_add(GTK_CONTAINER(fc.window), settings_pane_new(&fc));
}

/* ---------- действия приложения (доступны и через D-Bus) ---------- */

static void action_settings(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    app_show_window(&fc);
}

static void action_quit(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    g_application_quit(G_APPLICATION(fc.app));
}

/* То же, что пункт «Выйти, зафиксировав обороты», но без диалога: диалог —
 * часть пункта меню, а здесь сама логика (ею же пользуются автотесты). */
static void action_quit_keep(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    app_quit_keep(&fc);
}

static void action_toggle_control(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    app_set_paused(&fc, !fc.paused);
}

static const GActionEntry app_actions[] = {
    { .name = "settings",       .activate = action_settings },
    { .name = "quit",           .activate = action_quit },
    { .name = "quit-keep",      .activate = action_quit_keep },
    { .name = "toggle-control", .activate = action_toggle_control },
};

/* ---------- жизненный цикл ---------- */

static void on_startup(GtkApplication *gtkapp, gpointer user_data)
{
    fc.app = gtkapp;
    fc.first_activation = TRUE;
    g_action_map_add_action_entries(G_ACTION_MAP(gtkapp), app_actions, G_N_ELEMENTS(app_actions), NULL);
    /* Приложение живёт, пока есть значок в трее, а не пока открыто окно. */
    g_application_hold(G_APPLICATION(gtkapp));

    gtk_window_set_default_icon_name(ICON_NAME);
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    if (theme != NULL && !gtk_icon_theme_has_icon(theme, ICON_NAME))
        gtk_icon_theme_append_search_path(theme, DEV_ICON_DIR); /* запуск без установки */

    fc.cfg = config_load();
    /* При первом запуске сразу записываем файл с умолчаниями — чтобы его
     * можно было посмотреть и поправить. */
    if (!g_file_test(config_path(), G_FILE_TEST_EXISTS))
        config_save(fc.cfg, NULL);
    fc.devs = hwmon_scan();
    g_debug(_("hwmon devices found: %u"), fc.devs->len);

    build_indicator();
    app_resolve_devices();
    build_window();
    settings_sync(&fc);
    app_apply_devices(TRUE);
    if (!fc.start_hidden)
        app_show_window(&fc);
}

static void on_activate(GtkApplication *gtkapp, gpointer user_data)
{
    /* GTK присылает activate сразу после startup при каждом запуске. Окно при
     * старте уже показано — или нет, если запущено с --hidden (автозапуск).
     * Этот первый сигнал пропускаем, иначе --hidden не работал бы и окно
     * появлялось при входе в систему. Все дальнейшие активации — повторный
     * запуск программы — раскрывают окно уже работающего экземпляра. */
    if (fc.first_activation) {
        fc.first_activation = FALSE;
        return;
    }
    app_show_window(&fc);
}

static void on_shutdown(GApplication *gapp, gpointer user_data)
{
    app_stop_tick();
    cancel_helper_retry();
    if (fc.save_id != 0) {
        g_source_remove(fc.save_id);
        fc.save_id = 0;
    }
    if (fc.cfg != NULL)
        config_save(fc.cfg, NULL);

    /* Главное: вернуть вентиляторы системе. Помощник делает это и сам при EOF. */
    if (fc.helper != NULL) {
        g_debug("%s", _("exit: returning the fans to system control"));
        helper_quit(fc.helper);
        fc.helper = NULL;
    }
    g_application_release(gapp);
}

/* ---------- скриншот окна настроек (--screenshot, для разработки) ---------- */

static gchar *shot_file = NULL;

static gboolean on_shot_save(gpointer user_data)
{
    GtkWidget *off = user_data;
    GdkPixbuf *pixbuf = gtk_offscreen_window_get_pixbuf(GTK_OFFSCREEN_WINDOW(off));
    GError *error = NULL;
    gboolean ok = pixbuf != NULL && gdk_pixbuf_save(pixbuf, shot_file, "png", &error, NULL);
    if (pixbuf != NULL)
        g_object_unref(pixbuf);
    if (ok)
        g_print(_("Screenshot saved: %s\n"), shot_file);
    else
        g_printerr(_("Could not save %s: %s\n"), shot_file, error != NULL ? error->message : "?");
    g_clear_error(&error);
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

static gint render_screenshot(const gchar *file)
{
    if (!gtk_init_check(NULL, NULL)) {
        g_printerr("%s", _("No access to the display\n"));
        return 1;
    }
    shot_file = g_strdup(file);

    fc.cfg = config_load();
    fc.devs = hwmon_scan();
    fc.dry_run = TRUE;
    app_resolve_devices();
    fc.temp_valid = fc.sensor != NULL && hwmon_read_temp(fc.sensor, &fc.cur_temp);

    /* Без трея: только список вентиляторов (rebuild_fan_items умеет без меню). */
    fc.fans_ui = g_ptr_array_new_with_free_func(g_free);
    rebuild_fan_items();

    GtkWidget *off = gtk_offscreen_window_new();
    gtk_container_add(GTK_CONTAINER(off), settings_pane_new(&fc));
    settings_sync(&fc);
    settings_rebuild_fans(&fc);
    app_set_status(&fc, "%s", _("Control on (demo mode for the screenshot)"));
    settings_update_live(&fc);
    gtk_widget_show_all(off);
    g_timeout_add(800, on_shot_save, off);
    gtk_main();
    return 0;
}

static gint on_local_options(GApplication *gapp, GVariantDict *options_dict, gpointer user_data)
{
    if (opt_version) {
        g_print("fancontrol-gui %s\n", VERSION);
        return 0;
    }
    if (opt_screenshot != NULL)
        return render_screenshot(opt_screenshot);
    fc.dry_run = opt_dry_run;
    fc.start_hidden = opt_hidden;
    return -1; /* продолжаем обычный запуск */
}

int main(int argc, char **argv)
{
    fc_init_locale();

    /* Только для автотестов: поддельное дерево вместо /sys. */
    const gchar *root = g_getenv("FANCONTROL_HWMON_ROOT");
    if (root != NULL && *root != '\0')
        hwmon_set_root(root);

    /* GLib >= 2.74 считает G_APPLICATION_FLAGS_NONE устаревшим, старые версии
     * про G_APPLICATION_DEFAULT_FLAGS не знают. */
#if GLIB_CHECK_VERSION(2, 74, 0)
    GApplicationFlags app_flags = G_APPLICATION_DEFAULT_FLAGS;
#else
    GApplicationFlags app_flags = G_APPLICATION_FLAGS_NONE;
#endif
    GtkApplication *gtkapp = gtk_application_new(FC_APP_ID, app_flags);
    /* Описания параметров зависят от языка, поэтому таблица заполняется при запуске. */
    GOptionEntry options[] = {
    { "hidden",     0, 0,                     G_OPTION_ARG_NONE,     &opt_hidden,     _("Do not show the window at "
                                                                                         "startup — tray icon only"), NULL },
    { "dry-run",    0, 0,                     G_OPTION_ARG_NONE,     &opt_dry_run,    _("Only show values, do not "
                                                                                         "control the fans"), NULL },
    { "version",   'V', 0,                     G_OPTION_ARG_NONE,     &opt_version,    _("Print the version and "
                                                                                          "exit"), NULL },
    { "screenshot", 0,  G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_FILENAME, &opt_screenshot, _("Save the settings window "
                                                                                         "as PNG and exit (for "
                                                                                         "development)"), _("FILE") },
    { NULL }
};
    g_application_add_main_option_entries(G_APPLICATION(gtkapp), options);
    g_signal_connect(gtkapp, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(gtkapp, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(gtkapp, "shutdown", G_CALLBACK(on_shutdown), NULL);
    g_signal_connect(gtkapp, "handle-local-options", G_CALLBACK(on_local_options), NULL);

    gint status = g_application_run(G_APPLICATION(gtkapp), argc, argv);
    g_object_unref(gtkapp);
    return status;
}
