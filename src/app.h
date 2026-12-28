/*
 * app.h — общее состояние программы, разделяемое между main.c и settings_ui.c.
 */
#ifndef FC_APP_H
#define FC_APP_H

#include <gtk/gtk.h>
#include <libxapp/xapp-status-icon.h>

#include "config.h"
#include "helper_client.h"
#include "hwmon.h"

#define FC_APP_ID "org.fancontrol.gui"

/* Один вентилятор: данные sysfs и связанные с ним виджеты. */
typedef struct {
    HwmonFan  *fan;
    GtkWidget *menu_item;    /* пункт в меню трея */
    GtkWidget *row_name;     /* строка в таблице окна настроек */
    GtkWidget *row_now;
    GtkWidget *row_range;
    GtkWidget *row_coef;
    gint       want;         /* обороты по кривой для act_temp (без плавного спуска) */
    gint       last_written; /* последние записанные обороты; -1 — не записывались */
} FanUi;

typedef struct {
    /* Приложение и значок в трее */
    GtkApplication  *app;
    XAppStatusIcon  *indicator;
    GtkWidget      *menu;
    GtkWidget      *temp_item;
    GtkWidget      *control_item;
    GtkWidget      *keep_item;    /* «Выйти, зафиксировав обороты» */
    GPtrArray      *fans_ui;       /* FanUi * */

    /* Окно настроек */
    GtkWidget *window;
    GtkWidget *status_label;
    GtkWidget *retry_button;
    /* Выбор датчика: кнопка с названием и всплывающая панель с поиском */
    GtkWidget   *sensor_button;
    GtkWidget   *sensor_label;
    GtkWidget   *sensor_popover;
    GtkWidget   *sensor_search;
    GtkWidget   *sensor_list;    /* GtkListBox: все датчики системы */
    GtkWidget   *sensor_scroll;  /* окно прокрутки списка; ограничивает его высоту */
    GtkWidget   *sensor_empty;   /* «Ничего не найдено» вместо пустого списка */
    gboolean     sensor_scroll_pending; /* прокрутить к текущему датчику, когда панель разложится */
    GtkWidget *fan_combo;
    GtkWidget *min_spin;
    GtkWidget *ramp_spin;    /* начало разгона, % диапазона */
    GtkWidget *ramp_label;   /* та же величина в градусах */
    GtkWidget *max_spin;
    GtkWidget *interval_spin;
    GtkWidget *tray_check;
    GtkWidget *autostart_check;
    GtkWidget *control_check;
    GtkWidget *fans_grid;

    /* Данные и состояние */
    Config    *cfg;
    GPtrArray *devs;              /* HwmonDev * — всё найденное в /sys/class/hwmon */
    HwmonDev  *sensor_dev;
    HwmonTemp *sensor;
    HwmonDev  *fan_dev;
    Helper    *helper;
    gboolean   helper_starting;
    guint      helper_retry_id;   /* отложенный повтор запуска (при автозапуске) */
    gint       helper_retries;
    gboolean   dry_run;
    gboolean   start_hidden;
    gboolean   first_activation;  /* первый activate приходит сразу после startup */
    gboolean   paused;            /* пользователь приостановил управление */
    gboolean   controlling;       /* вентиляторы сейчас в ручном режиме */
    gboolean   tray_hint_shown;
    gboolean   in_update;         /* защита от рекурсии при синхронизации виджетов */
    gboolean   temp_valid;
    gint       cur_temp;
    gint       act_temp;         /* температура, для которой последний раз считались обороты */
    gboolean   act_temp_valid;   /* FALSE — при следующем такте считать заново */
    gint       lost_ticks;        /* сколько подряд тактов датчик не читался */
    guint      tick_id;
    guint      save_id;
    gchar     *status_text;
    gchar     *icon_name;
    gchar     *icon_hot;
    gchar     *icon_cur;
    gchar     *title_cur;
} App;

/* Единственный экземпляр определён в main.c. */
extern App fc;

/* main.c */
void       app_config_changed(App *a);    /* изменились температура, интервал, подпись, коэффициенты */
void       app_settings_changed(App *a);  /* изменился датчик или устройство вентиляторов */
void       app_show_window(App *a);
void       app_set_status(App *a, const gchar *fmt, ...) G_GNUC_PRINTF(2, 3);
void       app_set_paused(App *a, gboolean paused);
void       app_retry(App *a);
void       app_set_control_widgets(App *a);
void       app_notify(App *a, const gchar *title, const gchar *body);
void       build_indicator(void);  /* значок и меню трея; нужен тестам меню */

/* settings_ui.c */
GtkWidget *settings_pane_new(App *a);
void       settings_sync(App *a);
void       settings_rebuild_fans(App *a);
void       settings_update_live(App *a);
void       settings_refresh_temp_values(App *a);

#endif /* FC_APP_H */
