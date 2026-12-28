/*
 * config.h — сохранение настроек в ~/.config/fancontrol-gui/config.ini
 */
#ifndef FC_CONFIG_H
#define FC_CONFIG_H

#include <glib.h>

G_BEGIN_DECLS

/* Умолчания подобраны по датчику видеокарты iMac 12,1 (в покое 54–56 °C,
 * в игре 62–76 °C): вентиляторы молчат до 61 °C, максимум при 85 °C. */
#define FC_CONFIG_DEFAULT_MIN_TEMP 50
#define FC_CONFIG_DEFAULT_MAX_TEMP 85
#define FC_CONFIG_DEFAULT_RAMP_PERCENT 30 /* начало разгона: 30 % диапазона (50..85 -> 61 °C) */
#define FC_CONFIG_DEFAULT_INTERVAL 2    /* секунды, как в исходной программе */
/* Коэффициент умножает превышение над минимумом. Больше 1 — вентилятор
 * обгоняет кривую и доходит до максимума на доле разгона 1/coef (2.0 — на
 * середине, 20.0 — практически сразу); 0 — всегда минимум. */
#define FC_COEF_MIN 0.0
#define FC_COEF_MAX 20.0

typedef struct {
    gchar     *sensor_id;    /* id (realpath) устройства датчика или NULL */
    gint       sensor_index; /* N в tempN_input */
    gchar     *fan_id;       /* id устройства вентиляторов или NULL */
    gint       min_temp;     /* °C: нижняя граница диапазона */
    gint       max_temp;     /* °C: выше — максимум вентилятора */
    gint       ramp_percent; /* % диапазона: до этой доли — минимум, дальше линейный разгон */
    gint       interval;     /* секунд между замерами */
    gboolean   tray_label;   /* показывать температуру рядом со значком */
    GHashTable *coef;        /* "fanN" -> gdouble, коэффициент на вентилятор */
} Config;

Config    *config_load(void);
void       config_free(Config *cfg);
gboolean   config_save(Config *cfg, GError **error);
gchar     *config_path(void);

/* Температура начала разгона: min_temp + ramp_percent % ширины диапазона.
 * Задаётся долей диапазона, а не градусами, чтобы при изменении минимума или
 * максимума кривая сохраняла форму и её не приходилось править. */
gint       config_ramp_temp(const Config *cfg);

/* Возвращает 1.0, если для вентилятора коэффициент не задан. */
gdouble    config_get_coef(const Config *cfg, const gchar *fan);
void       config_set_coef(Config *cfg, const gchar *fan, gdouble value);

/* Мин./макс. температура, интервал, подпись и коэффициенты — по умолчанию.
 * Выбор датчика и устройства не трогает. */
void       config_reset(Config *cfg);

G_END_DECLS

#endif /* FC_CONFIG_H */
