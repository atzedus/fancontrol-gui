/*
 * settings_ui.c — содержимое окна настроек: датчик температуры, диапазон,
 * устройство вентиляторов и коэффициенты для каждого вентилятора.
 *
 * Все изменения применяются сразу и сохраняются (app_config_changed /
 * app_settings_changed в main.c).
 */
#include "app.h"
#include "autostart.h"
#include "control.h"

#include <strings.h> /* strcasestr */

/* Модель списка устройств вентиляторов */
enum { COL_FANDEV_PTR, COL_FANDEV_TITLE, N_FANDEV_COLS };

#define TEMP_ABS_MAX 120
/* Ниже этой температуры показание датчика — не температура, а «датчика нет»
 * (applesmc так отвечает за датчики, которых нет в данной модели). */
#define TEMP_NONSENSE (-100)
/* Максимальная высота списка датчиков во всплывающей панели (примерно десять строк). */
#define SENSOR_LIST_HEIGHT 320

/* Данные, привязанные к строке списка датчиков */
#define ROW_TEMP  "temp"   /* HwmonTemp *   */
#define ROW_DEV   "dev"    /* HwmonDev *    */
#define ROW_TITLE "title"  /* подпись с названием датчика */
#define ROW_VALUE "value"  /* подпись с текущей температурой */

/* ---------- обработчики ---------- */

/*
 * Выбор датчика температуры. Датчиков бывает полсотни (у applesmc — 49), и
 * обычный выпадающий список растягивается на весь экран. Поэтому список живёт
 * в небольшой всплывающей панели под кнопкой: вверху поле поиска по названию,
 * ниже сам список. Он занимает ровно столько места, сколько нужно его строкам,
 * но не больше SENSOR_LIST_HEIGHT — остальное прокручивается.
 */

/* Строка списка, соответствующая датчику (NULL — датчика в списке нет). */
static GtkListBoxRow *sensor_find_row(App *a, HwmonTemp *temp)
{
    GList *rows = gtk_container_get_children(GTK_CONTAINER(a->sensor_list));
    for (GList *l = rows; l != NULL; l = l->next) {
        if (g_object_get_data(G_OBJECT(l->data), ROW_TEMP) == temp) {
            GtkListBoxRow *row = l->data;
            g_list_free(rows);
            return row;
        }
    }
    g_list_free(rows);
    return NULL;
}

/* Первая строка, прошедшая поиск (NULL — поиск ничего не нашёл). */
static GtkListBoxRow *sensor_first_visible(App *a)
{
    GList *rows = gtk_container_get_children(GTK_CONTAINER(a->sensor_list));
    for (GList *l = rows; l != NULL; l = l->next) {
        if (gtk_widget_get_child_visible(GTK_WIDGET(l->data))) {
            GtkListBoxRow *row = l->data;
            g_list_free(rows);
            return row;
        }
    }
    g_list_free(rows);
    return NULL;
}

/* Строка видима, когда её название содержит текст поиска (без учёта регистра). */
static gboolean sensor_row_visible(GtkListBoxRow *row, gpointer user_data)
{
    App *a = user_data;
    const gchar *query = gtk_entry_get_text(GTK_ENTRY(a->sensor_search));
    if (*query == '\0')
        return TRUE;

    GtkWidget *title = g_object_get_data(G_OBJECT(row), ROW_TITLE);
    return strcasestr(gtk_label_get_text(GTK_LABEL(title)), query) != NULL;
}

/* Панель показывает список, а когда поиск ничего не нашёл — надпись вместо
 * пустого окна. Оба виджета исключены из gtk_widget_show_all(): кто из них
 * виден, решает только эта функция. */
static void sensor_update_empty_state(App *a)
{
    gboolean found = sensor_first_visible(a) != NULL;
    gtk_widget_set_visible(a->sensor_scroll, found);
    gtk_widget_set_visible(a->sensor_empty, !found);
}

static void sensor_apply(App *a, HwmonDev *dev, HwmonTemp *temp)
{
    if (a->in_update)
        return;
    a->cfg->sensor_index = temp->index;
    g_free(a->cfg->sensor_id);
    a->cfg->sensor_id = g_strdup(dev->id);
    app_settings_changed(a);
    settings_sync(a); /* название на кнопке — сразу, а не при следующем открытии окна */
}

/* Выбрать датчик по строке списка и закрыть панель. */
static void sensor_pick(App *a, GtkListBoxRow *row)
{
    HwmonDev *dev = g_object_get_data(G_OBJECT(row), ROW_DEV);
    HwmonTemp *temp = g_object_get_data(G_OBJECT(row), ROW_TEMP);
    if (dev != NULL && temp != NULL)
        sensor_apply(a, dev, temp);
    gtk_popover_popdown(GTK_POPOVER(a->sensor_popover));
}

static void on_sensor_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
    sensor_pick(user_data, row);
}

/* Enter в поле поиска выбирает первый найденный датчик. */
static void on_sensor_search_activate(GtkEntry *entry, gpointer user_data)
{
    App *a = user_data;
    GtkListBoxRow *row = sensor_first_visible(a);
    if (row != NULL)
        sensor_pick(a, row);
}

static void on_sensor_search_changed(GtkEntry *entry, gpointer user_data)
{
    App *a = user_data;
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(a->sensor_list));
    sensor_update_empty_state(a);
}

/*
 * Выделяет текущий датчик и прокручивает список к нему — так список каждый
 * раз открывается на выбранном датчике, а не на первом попавшемся. Ждёт, пока
 * панель разложится на экране: до этого у строк нет места. Вызывается и сразу
 * после открытия панели, и при каждой разметке списка — сработает тот вызов,
 * который окажется позже разметки.
 */
static void sensor_scroll_to_current(App *a)
{
    if (!a->sensor_scroll_pending)
        return;
    GtkListBoxRow *row = sensor_find_row(a, a->sensor);
    if (row == NULL || !gtk_widget_get_mapped(GTK_WIDGET(row)))
        return;
    a->sensor_scroll_pending = FALSE;

    gtk_list_box_select_row(GTK_LIST_BOX(a->sensor_list), row);
    GtkAllocation alloc;
    gtk_widget_get_allocation(GTK_WIDGET(row), &alloc);
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(a->sensor_scroll));
    gdouble page = gtk_adjustment_get_page_size(adj);
    gdouble value = alloc.y + alloc.height / 2.0 - page * 0.3; /* текущий — в верхней трети списка */
    gtk_adjustment_set_value(adj, CLAMP(value, gtk_adjustment_get_lower(adj),
                                         gtk_adjustment_get_upper(adj) - page));
}

static gboolean sensor_scroll_idle(gpointer user_data)
{
    sensor_scroll_to_current(user_data);
    return G_SOURCE_REMOVE;
}

static void on_sensor_scroll_size_allocate(GtkWidget *widget, GtkAllocation *alloc, gpointer user_data)
{
    sensor_scroll_to_current(user_data);
}

static void on_sensor_button_clicked(GtkButton *button, gpointer user_data)
{
    App *a = user_data;
    /* Поиск каждый раз начинается заново — открывается полный список. */
    gtk_entry_set_text(GTK_ENTRY(a->sensor_search), "");
    settings_refresh_temp_values(a);
    gtk_popover_popup(GTK_POPOVER(a->sensor_popover));
    a->sensor_scroll_pending = TRUE;
    g_idle_add(sensor_scroll_idle, a);
}

/* Курсор сразу в поле поиска — можно просто начать набирать. */
static void on_sensor_search_map(GtkWidget *widget, gpointer user_data)
{
    gtk_widget_grab_focus(widget);
}

static void on_fandev_changed(GtkComboBox *combo, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;

    GtkTreeIter iter;
    HwmonDev *dev = NULL;
    if (gtk_combo_box_get_active_iter(combo, &iter))
        gtk_tree_model_get(gtk_combo_box_get_model(combo), &iter, COL_FANDEV_PTR, &dev, -1);
    if (dev == NULL)
        return;

    g_free(a->cfg->fan_id);
    a->cfg->fan_id = g_strdup(dev->id);
    app_settings_changed(a);
}

/* Начало разгона задаётся долей диапазона; рядом показываем, какой это даёт
 * градус, — так видно, что при изменении диапазона кривая следует за ним. */
static void ramp_label_update(App *a)
{
    gchar *text = g_strdup_printf("%% диапазона — до %d °C вентиляторы на минимуме", config_ramp_temp(a->cfg));
    gtk_label_set_text(GTK_LABEL(a->ramp_label), text);
    g_free(text);
}

/* Минимум всегда меньше максимума: при нарушении сдвигаем соседнее поле. */
static void on_range_changed(GtkSpinButton *spin, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;
    a->in_update = TRUE;

    gboolean min_changed = GTK_WIDGET(spin) == a->min_spin;
    gint mn = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->min_spin));
    gint mx = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->max_spin));
    if (mn >= mx) {
        if (min_changed)
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->max_spin), mn + 1);
        else
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->min_spin), mx - 1);
    }
    a->cfg->min_temp = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->min_spin));
    a->cfg->max_temp = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->max_spin));
    ramp_label_update(a);

    a->in_update = FALSE;
    app_config_changed(a);
}

static void on_ramp_changed(GtkSpinButton *spin, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;
    a->cfg->ramp_percent = gtk_spin_button_get_value_as_int(spin);
    ramp_label_update(a);
    app_config_changed(a);
}

static void on_interval_changed(GtkSpinButton *spin, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;
    a->cfg->interval = gtk_spin_button_get_value_as_int(spin);
    app_config_changed(a);
}

static void on_tray_label_toggled(GtkToggleButton *button, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;
    a->cfg->tray_label = gtk_toggle_button_get_active(button);
    app_config_changed(a);
}

static void on_control_toggled(GtkToggleButton *button, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;
    app_set_paused(a, !gtk_toggle_button_get_active(button));
}

/* Автозапуск: тот же файл, что ведут «Запускаемые приложения» Cinnamon. */
static void on_autostart_toggled(GtkToggleButton *button, gpointer user_data)
{
    App *a = user_data;
    if (a->in_update)
        return;

    gboolean enabled = gtk_toggle_button_get_active(button);
    GError *error = NULL;
    if (autostart_set_enabled(enabled, &error)) {
        app_set_status(a, enabled ? "Программа будет запускаться при входе в систему"
                                  : "Автозапуск при входе отключён");
    } else {
        app_set_status(a, "Не удалось изменить автозапуск: %s", error->message);
        g_error_free(error);
        a->in_update = TRUE;
        gtk_toggle_button_set_active(button, !enabled);
        a->in_update = FALSE;
    }
}

static void on_coef_changed(GtkSpinButton *spin, gpointer user_data)
{
    FanUi *fu = user_data;
    App *a = &fc;
    if (a->in_update)
        return;
    config_set_coef(a->cfg, fu->fan->name, gtk_spin_button_get_value(spin));
    app_config_changed(a);
}

static void on_reset_clicked(GtkButton *button, gpointer user_data)
{
    App *a = user_data;
    config_reset(a->cfg);
    settings_sync(a);
    app_config_changed(a);
}

static void on_close_clicked(GtkButton *button, gpointer user_data)
{
    App *a = user_data;
    gtk_widget_hide(a->window);
}

static void on_retry_clicked(GtkButton *button, gpointer user_data)
{
    app_retry(user_data);
}

/* ---------- вспомогательные виджеты ---------- */

static GtkWidget *label_new(const gchar *text, gdouble xalign, gboolean bold)
{
    GtkWidget *label = gtk_label_new(NULL);
    if (bold) {
        gchar *markup = g_markup_printf_escaped("<b>%s</b>", text);
        gtk_label_set_markup(GTK_LABEL(label), markup);
        g_free(markup);
    } else {
        gtk_label_set_text(GTK_LABEL(label), text);
    }
    gtk_label_set_xalign(GTK_LABEL(label), xalign);
    return label;
}

static GtkWidget *spin_new(gdouble value, gdouble lower, gdouble upper, gdouble step, gdouble page, guint digits)
{
    /* GtkSpinButton забирает плавающую ссылку на adjustment себе. */
    GtkAdjustment *adj = gtk_adjustment_new(value, lower, upper, step, page, 0);
    return gtk_spin_button_new(adj, 1, digits);
}

/* "1 вентилятор", "2 вентилятора", "5 вентиляторов" */
static gchar *fan_count_text(guint n)
{
    const gchar *word;
    if (n % 100 >= 11 && n % 100 <= 14)
        word = "вентиляторов";
    else {
        switch (n % 10) {
        case 1: word = "вентилятор"; break;
        case 2:
        case 3:
        case 4: word = "вентилятора"; break;
        default: word = "вентиляторов"; break;
        }
    }
    return g_strdup_printf("%u %s", n, word);
}

/* ---------- построение ---------- */

GtkWidget *settings_pane_new(App *a)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);

    GtkGrid *grid = GTK_GRID(gtk_grid_new());
    gtk_grid_set_row_spacing(grid, 8);
    gtk_grid_set_column_spacing(grid, 12);
    gtk_box_pack_start(GTK_BOX(box), GTK_WIDGET(grid), FALSE, FALSE, 0);

    /* --- Датчик температуры --- */
    gtk_grid_attach(grid, label_new("Датчик температуры:", 0, FALSE), 0, 0, 1, 1);

    /* Кнопка с названием текущего датчика; щелчок открывает список с поиском. */
    GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    a->sensor_label = gtk_label_new("");
    gtk_widget_set_hexpand(a->sensor_label, TRUE);
    gtk_label_set_xalign(GTK_LABEL(a->sensor_label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(a->sensor_label), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(button_box), a->sensor_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(button_box),
                       gtk_image_new_from_icon_name("pan-down-symbolic", GTK_ICON_SIZE_BUTTON),
                       FALSE, FALSE, 0);
    a->sensor_button = gtk_button_new();
    gtk_container_add(GTK_CONTAINER(a->sensor_button), button_box);
    gtk_widget_set_hexpand(a->sensor_button, TRUE);
    gtk_widget_set_tooltip_text(a->sensor_button,
                                "По температуре этого датчика регулируются обороты.\n"
                                "Нажмите, чтобы выбрать другой: в списке можно искать по названию.");
    g_signal_connect(a->sensor_button, "clicked", G_CALLBACK(on_sensor_button_clicked), a);
    gtk_grid_attach(grid, a->sensor_button, 1, 0, 1, 1);

    /* Всплывающая панель: поле поиска и список. */
    a->sensor_popover = gtk_popover_new(a->sensor_button);
    gtk_popover_set_position(GTK_POPOVER(a->sensor_popover), GTK_POS_BOTTOM);
    GtkWidget *popover_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(popover_box), 10);
    gtk_container_add(GTK_CONTAINER(a->sensor_popover), popover_box);

    a->sensor_search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->sensor_search), "Поиск: например, edge или TC0P");
    g_signal_connect(a->sensor_search, "changed", G_CALLBACK(on_sensor_search_changed), a);
    g_signal_connect(a->sensor_search, "activate", G_CALLBACK(on_sensor_search_activate), a);
    g_signal_connect(a->sensor_search, "map", G_CALLBACK(on_sensor_search_map), NULL);
    gtk_box_pack_start(GTK_BOX(popover_box), a->sensor_search, FALSE, FALSE, 0);

    /* Список: строка = название датчика и его текущая температура. */
    a->sensor_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->sensor_list), GTK_SELECTION_SINGLE);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(a->sensor_list), sensor_row_visible, a, NULL);
    g_signal_connect(a->sensor_list, "row-activated", G_CALLBACK(on_sensor_row_activated), a);
    for (guint d = 0; d < a->devs->len; d++) {
        HwmonDev *dev = a->devs->pdata[d];
        for (guint i = 0; i < dev->temps->len; i++) {
            HwmonTemp *temp = dev->temps->pdata[i];
            gchar *title = hwmon_temp_title(dev, temp);

            GtkWidget *row = gtk_list_box_row_new();
            GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
            gtk_container_set_border_width(GTK_CONTAINER(row_box), 6);
            GtkWidget *title_label = gtk_label_new(title);
            gtk_widget_set_hexpand(title_label, TRUE);
            gtk_label_set_xalign(GTK_LABEL(title_label), 0);
            gtk_label_set_ellipsize(GTK_LABEL(title_label), PANGO_ELLIPSIZE_END);
            GtkWidget *value_label = gtk_label_new("—");
            gtk_label_set_xalign(GTK_LABEL(value_label), 1);
            gtk_label_set_width_chars(GTK_LABEL(value_label), 8);
            gtk_style_context_add_class(gtk_widget_get_style_context(value_label), GTK_STYLE_CLASS_DIM_LABEL);
            gtk_box_pack_start(GTK_BOX(row_box), title_label, TRUE, TRUE, 0);
            gtk_box_pack_start(GTK_BOX(row_box), value_label, FALSE, FALSE, 0);
            gtk_container_add(GTK_CONTAINER(row), row_box);
            g_object_set_data(G_OBJECT(row), ROW_TEMP, temp);
            g_object_set_data(G_OBJECT(row), ROW_DEV, dev);
            g_object_set_data(G_OBJECT(row), ROW_TITLE, title_label);
            g_object_set_data(G_OBJECT(row), ROW_VALUE, value_label);
            gtk_container_add(GTK_CONTAINER(a->sensor_list), row);
            g_free(title);
        }
    }

    a->sensor_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(a->sensor_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(a->sensor_scroll), GTK_SHADOW_IN);
    gtk_widget_set_size_request(a->sensor_scroll, 380, -1);
    /* Высота — по содержимому, но не больше SENSOR_LIST_HEIGHT: короткий список
     * не оставляет пустого места, длинный прокручивается. */
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(a->sensor_scroll), SENSOR_LIST_HEIGHT);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(a->sensor_scroll), TRUE);
    gtk_container_add(GTK_CONTAINER(a->sensor_scroll), a->sensor_list);
    g_signal_connect(a->sensor_scroll, "size-allocate", G_CALLBACK(on_sensor_scroll_size_allocate), a);
    gtk_box_pack_start(GTK_BOX(popover_box), a->sensor_scroll, FALSE, FALSE, 0);

    /* Когда поиск ничего не нашёл, вместо пустого списка — надпись. */
    a->sensor_empty = gtk_label_new("Ничего не найдено");
    gtk_widget_set_size_request(a->sensor_empty, 380, -1);
    gtk_widget_set_margin_top(a->sensor_empty, 12);
    gtk_widget_set_margin_bottom(a->sensor_empty, 12);
    gtk_box_pack_start(GTK_BOX(popover_box), a->sensor_empty, FALSE, FALSE, 0);

    /* Содержимое панели показываем сразу, а видимость самой панели и того, что
     * под поиском (список или надпись), держим под контролем: gtk_widget_show_all()
     * окна не должен раскрывать панель при каждом открытии настроек и не должен
     * показывать список и надпись одновременно. */
    gtk_widget_show_all(popover_box);
    gtk_widget_set_no_show_all(a->sensor_popover, TRUE);
    gtk_widget_set_no_show_all(a->sensor_scroll, TRUE);
    gtk_widget_set_no_show_all(a->sensor_empty, TRUE);
    sensor_update_empty_state(a);

    /* --- Диапазон температуры --- */
    gtk_grid_attach(grid, label_new("Диапазон температуры:", 0, FALSE), 0, 1, 1, 1);
    GtkWidget *range = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->min_spin = spin_new(60, 0, TEMP_ABS_MAX - 1, 1, 5, 0);
    gtk_widget_set_tooltip_text(a->min_spin, "Нижняя граница диапазона. Вентиляторы крутятся на минимуме, "
                                              "пока температура ниже начала разгона.");
    a->max_spin = spin_new(85, 1, TEMP_ABS_MAX, 1, 5, 0);
    gtk_widget_set_tooltip_text(a->max_spin, "Выше этой температуры вентиляторы крутятся на максимуме.");
    g_signal_connect(a->min_spin, "value-changed", G_CALLBACK(on_range_changed), a);
    g_signal_connect(a->max_spin, "value-changed", G_CALLBACK(on_range_changed), a);
    gtk_box_pack_start(GTK_BOX(range), a->min_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(range), label_new("°C  …", 0.5, FALSE), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(range), a->max_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(range), label_new("°C", 0, FALSE), FALSE, FALSE, 0);
    gtk_grid_attach(grid, range, 1, 1, 1, 1);

    /* --- Начало разгона --- */
    gtk_grid_attach(grid, label_new("Начало разгона:", 0, FALSE), 0, 2, 1, 1);
    GtkWidget *ramp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->ramp_spin = spin_new(40, 0, 100, 5, 25, 0);
    gtk_widget_set_tooltip_text(a->ramp_spin,
                                "Какую долю диапазона вентиляторы держат минимум; дальше начинается\n"
                                "разгон до максимума. 0 % — разгон сразу от минимальной температуры,\n"
                                "100 % — минимум до самого максимума. Задаётся долей диапазона, поэтому\n"
                                "при изменении минимума или максимума править его не нужно.");
    g_signal_connect(a->ramp_spin, "value-changed", G_CALLBACK(on_ramp_changed), a);
    a->ramp_label = gtk_label_new("");
    gtk_widget_set_hexpand(a->ramp_label, TRUE);
    gtk_label_set_xalign(GTK_LABEL(a->ramp_label), 0);
    gtk_box_pack_start(GTK_BOX(ramp_row), a->ramp_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ramp_row), a->ramp_label, TRUE, TRUE, 0);
    gtk_grid_attach(grid, ramp_row, 1, 2, 1, 1);

    /* --- Устройство вентиляторов --- */
    gtk_grid_attach(grid, label_new("Устройство вентиляторов:", 0, FALSE), 0, 3, 1, 1);
    GtkListStore *fandevs = gtk_list_store_new(N_FANDEV_COLS, G_TYPE_POINTER, G_TYPE_STRING);
    for (guint d = 0; d < a->devs->len; d++) {
        HwmonDev *dev = a->devs->pdata[d];
        if (dev->fans->len == 0)
            continue;
        GtkTreeIter iter;
        gchar *count = fan_count_text(dev->fans->len);
        gchar *title = g_strdup_printf("%s (%s)", dev->name, count);
        gtk_list_store_append(fandevs, &iter);
        gtk_list_store_set(fandevs, &iter, COL_FANDEV_PTR, dev, COL_FANDEV_TITLE, title, -1);
        g_free(title);
        g_free(count);
    }
    a->fan_combo = gtk_combo_box_new_with_model(GTK_TREE_MODEL(fandevs));
    g_object_unref(fandevs);
    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(a->fan_combo), renderer, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(a->fan_combo), renderer, "text", COL_FANDEV_TITLE);
    g_signal_connect(a->fan_combo, "changed", G_CALLBACK(on_fandev_changed), a);
    gtk_grid_attach(grid, a->fan_combo, 1, 3, 1, 1);

    /* --- Интервал опроса и подпись в трее --- */
    gtk_grid_attach(grid, label_new("Интервал опроса:", 0, FALSE), 0, 4, 1, 1);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->interval_spin = spin_new(2, 1, 10, 1, 1, 0);
    g_signal_connect(a->interval_spin, "value-changed", G_CALLBACK(on_interval_changed), a);
    gtk_box_pack_start(GTK_BOX(row), a->interval_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), label_new("сек", 0, FALSE), FALSE, FALSE, 0);
    a->tray_check = gtk_check_button_new_with_label("Показывать температуру рядом со значком в трее");
    g_signal_connect(a->tray_check, "toggled", G_CALLBACK(on_tray_label_toggled), a);
    gtk_box_pack_start(GTK_BOX(row), a->tray_check, FALSE, FALSE, 12);
    gtk_grid_attach(grid, row, 1, 4, 1, 1);

    /* --- Автозапуск при входе --- */
    gtk_grid_attach(grid, label_new("При входе в систему:", 0, FALSE), 0, 5, 1, 1);
    a->autostart_check = gtk_check_button_new_with_label("Запускать программу автоматически (свернутой в трей)");
    gtk_widget_set_tooltip_text(a->autostart_check,
                                "Права на управление вентиляторами выдаются без запроса пароля "
                                "(так настроена политика polkit при установке программы).");
    g_signal_connect(a->autostart_check, "toggled", G_CALLBACK(on_autostart_toggled), a);
    gtk_widget_set_halign(a->autostart_check, GTK_ALIGN_START);
    gtk_grid_attach(grid, a->autostart_check, 1, 5, 1, 1);

    /* --- Вентиляторы --- */
    GtkWidget *frame = gtk_frame_new("Вентиляторы");
    gtk_box_pack_start(GTK_BOX(box), frame, FALSE, FALSE, 0);
    a->fans_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(a->fans_grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(a->fans_grid), 16);
    gtk_container_set_border_width(GTK_CONTAINER(a->fans_grid), 8);
    gtk_container_add(GTK_CONTAINER(frame), a->fans_grid);

    /* --- Включение управления --- */
    a->control_check = gtk_check_button_new_with_label("Управлять вентиляторами");
    gtk_widget_set_tooltip_text(a->control_check,
                                "Снятие флажка возвращает вентиляторы системному управлению "
                                "и замораживает настройки.");
    g_signal_connect(a->control_check, "toggled", G_CALLBACK(on_control_toggled), a);
    gtk_box_pack_start(GTK_BOX(box), a->control_check, FALSE, FALSE, 0);

    /* --- Статус --- */
    a->status_label = gtk_label_new(a->status_text ? a->status_text : "");
    gtk_label_set_line_wrap(GTK_LABEL(a->status_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(a->status_label), 0);
    gtk_widget_set_hexpand(a->status_label, TRUE);
    gtk_widget_set_valign(a->status_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), a->status_label, FALSE, FALSE, 0);

    /* --- Кнопки --- */
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->retry_button = gtk_button_new_with_label("Повторить подключение");
    gtk_widget_set_no_show_all(a->retry_button, TRUE);
    g_signal_connect(a->retry_button, "clicked", G_CALLBACK(on_retry_clicked), a);
    gtk_box_pack_start(GTK_BOX(buttons), a->retry_button, FALSE, FALSE, 0);
    GtkWidget *reset = gtk_button_new_with_label("По умолчанию");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_clicked), a);
    gtk_box_pack_start(GTK_BOX(buttons), reset, FALSE, FALSE, 0);
    GtkWidget *close = gtk_button_new_with_label("Закрыть");
    g_signal_connect(close, "clicked", G_CALLBACK(on_close_clicked), a);
    gtk_box_pack_end(GTK_BOX(buttons), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), buttons, FALSE, FALSE, 0);

    return box;
}

/* ---------- синхронизация и обновление ---------- */

void settings_sync(App *a)
{
    a->in_update = TRUE;

    /* Датчик: название текущего — на кнопке. */
    gchar *title = a->sensor != NULL ? hwmon_temp_title(a->sensor_dev, a->sensor) : NULL;
    gtk_label_set_text(GTK_LABEL(a->sensor_label), title != NULL ? title : "—");
    g_free(title);

    /* Устройство вентиляторов. */
    GtkTreeIter iter;
    gint pos = -1, i = 0;
    gboolean valid = gtk_tree_model_get_iter_first(gtk_combo_box_get_model(GTK_COMBO_BOX(a->fan_combo)), &iter);
    while (valid) {
        HwmonDev *d = NULL;
        gtk_tree_model_get(gtk_combo_box_get_model(GTK_COMBO_BOX(a->fan_combo)), &iter, COL_FANDEV_PTR, &d, -1);
        if (d == a->fan_dev) {
            pos = i;
            break;
        }
        i++;
        valid = gtk_tree_model_iter_next(gtk_combo_box_get_model(GTK_COMBO_BOX(a->fan_combo)), &iter);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(a->fan_combo), pos);

    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->min_spin), a->cfg->min_temp);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->max_spin), a->cfg->max_temp);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->ramp_spin), a->cfg->ramp_percent);
    ramp_label_update(a);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->interval_spin), a->cfg->interval);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->tray_check), a->cfg->tray_label);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->autostart_check), autostart_is_enabled());

    a->in_update = FALSE;
    app_set_control_widgets(a);
    if (a->status_label != NULL)
        gtk_label_set_text(GTK_LABEL(a->status_label), a->status_text ? a->status_text : "");
}

void settings_rebuild_fans(App *a)
{
    GtkGrid *grid = GTK_GRID(a->fans_grid);

    GList *children = gtk_container_get_children(GTK_CONTAINER(grid));
    g_list_free_full(children, (GDestroyNotify)gtk_widget_destroy);

    const gchar *headers[] = { "Вентилятор", "Обороты: сейчас → цель", "Диапазон", "Коэффициент" };
    for (gint c = 0; c < 4; c++) {
        GtkWidget *label = label_new(headers[c], (c == 1 || c == 2) ? 1.0 : 0.0, TRUE);
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_grid_attach(grid, label, c, 0, 1, 1);
    }

    for (guint i = 0; i < a->fans_ui->len; i++) {
        FanUi *fu = a->fans_ui->pdata[i];
        HwmonFan *f = fu->fan;
        gint row = (gint)i + 1;

        gchar *name = g_strdup_printf("%s (%s)", f->label, f->name);
        fu->row_name = gtk_label_new(name);
        g_free(name);
        gtk_widget_set_hexpand(fu->row_name, TRUE);
        gtk_widget_set_halign(fu->row_name, GTK_ALIGN_START);

        fu->row_now = gtk_label_new("—");
        gtk_widget_set_halign(fu->row_now, GTK_ALIGN_END);

        if (f->has_limits) {
            gchar *text = g_strdup_printf("%d – %d", f->min, f->max);
            fu->row_range = gtk_label_new(text);
            g_free(text);
        } else {
            fu->row_range = gtk_label_new("нет данных");
            gtk_widget_set_tooltip_text(fu->row_range, "У вентилятора нет fanN_min/fanN_max — он не управляется.");
        }
        gtk_widget_set_halign(fu->row_range, GTK_ALIGN_END);

        fu->row_coef = spin_new(config_get_coef(a->cfg, f->name), FC_COEF_MIN, FC_COEF_MAX, 0.05, 0.1, 2);
        gtk_widget_set_tooltip_text(fu->row_coef,
                                    "Во сколько раз увеличить превышение расчётной скорости над минимумом.\n"
                                    "1.00 — как рассчитано; 1.20 — на 20 % быстрее; 0.80 — медленнее.\n"
                                    "Скорость всегда остаётся в пределах диапазона вентилятора.");
        gtk_widget_set_sensitive(fu->row_coef, f->has_limits);
        g_signal_connect(fu->row_coef, "value-changed", G_CALLBACK(on_coef_changed), fu);

        gtk_grid_attach(grid, fu->row_name, 0, row, 1, 1);
        gtk_grid_attach(grid, fu->row_now, 1, row, 1, 1);
        gtk_grid_attach(grid, fu->row_range, 2, row, 1, 1);
        gtk_grid_attach(grid, fu->row_coef, 3, row, 1, 1);
    }

    if (a->fans_ui->len == 0) {
        GtkWidget *label = gtk_label_new("Вентиляторы не найдены.");
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_grid_attach(grid, label, 0, 1, 4, 1);
    }

    gtk_widget_show_all(a->fans_grid);
}

/* Живые значения: обороты и цель у каждого вентилятора. */
void settings_update_live(App *a)
{
    for (guint i = 0; i < a->fans_ui->len; i++) {
        FanUi *fu = a->fans_ui->pdata[i];
        if (fu->row_now == NULL)
            continue;
        HwmonFan *f = fu->fan;

        gint rpm = 0;
        gboolean have = hwmon_read_fan_rpm(f, &rpm);
        gchar *text;
        if (f->has_limits && a->temp_valid && a->controlling) {
            gint target = control_target_rpm(a->cur_temp, config_ramp_temp(a->cfg), a->cfg->max_temp,
                                             f->min, f->max, config_get_coef(a->cfg, f->name));
            text = have ? g_strdup_printf("%d → %d", rpm, target) : g_strdup_printf("— → %d", target);
        } else {
            text = have ? g_strdup_printf("%d", rpm) : g_strdup("—");
        }
        gtk_label_set_text(GTK_LABEL(fu->row_now), text);
        g_free(text);
    }

    /* Пока открыт список датчиков, температуры в нём обновляются — так видно,
     * какой датчик нагревается. */
    if (gtk_widget_get_visible(a->sensor_popover))
        settings_refresh_temp_values(a);

    app_set_control_widgets(a);
}

void settings_refresh_temp_values(App *a)
{
    GList *rows = gtk_container_get_children(GTK_CONTAINER(a->sensor_list));
    for (GList *l = rows; l != NULL; l = l->next) {
        HwmonTemp *temp = g_object_get_data(G_OBJECT(l->data), ROW_TEMP);
        GtkWidget *value_label = g_object_get_data(G_OBJECT(l->data), ROW_VALUE);
        gint value = 0;
        /* Прочерк — если датчик не читается или отвечает «-127 °C». */
        gchar *text = (temp != NULL && hwmon_read_temp(temp, &value) && value > TEMP_NONSENSE)
                          ? g_strdup_printf("%d °C", value)
                          : g_strdup("—");
        gtk_label_set_text(GTK_LABEL(value_label), text);
        g_free(text);
    }
    g_list_free(rows);
}
