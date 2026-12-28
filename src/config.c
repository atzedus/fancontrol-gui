#include "config.h"
#include "i18n.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>

#define GROUP_CONTROL "Control"
#define GROUP_COEF    "FanCoef"

/* Максимально допустимые значения для настроек температуры. */
#define TEMP_ABS_MIN 0
#define TEMP_ABS_MAX 120

gchar *config_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "fancontrol-gui", "config.ini", NULL);
}

/* Переменные старого fancontrol.sh работают как значения по умолчанию,
 * если своего файла настроек ещё нет. */
static gint env_temp(const gchar *name, gint fallback)
{
    const gchar *v = g_getenv(name);
    if (v == NULL || *v == '\0')
        return fallback;
    gchar *end = NULL;
    gint64 parsed = g_ascii_strtoll(v, &end, 10);
    if (end == v || *end != '\0')
        return fallback;
    return (gint)CLAMP(parsed, TEMP_ABS_MIN, TEMP_ABS_MAX);
}

static void set_defaults(Config *c)
{
    c->min_temp = env_temp("FANCONTROL_MIN_TEMP", FC_CONFIG_DEFAULT_MIN_TEMP);
    c->max_temp = env_temp("FANCONTROL_MAX_TEMP", FC_CONFIG_DEFAULT_MAX_TEMP);
    if (c->min_temp >= c->max_temp) {
        c->min_temp = FC_CONFIG_DEFAULT_MIN_TEMP;
        c->max_temp = FC_CONFIG_DEFAULT_MAX_TEMP;
    }
    c->ramp_percent = FC_CONFIG_DEFAULT_RAMP_PERCENT;
    c->interval = FC_CONFIG_DEFAULT_INTERVAL;
    c->tray_label = TRUE;
    g_hash_table_remove_all(c->coef);
}

void config_reset(Config *c)
{
    set_defaults(c);
}

gint config_ramp_temp(const Config *cfg)
{
    return cfg->min_temp + (gint)lround((cfg->max_temp - cfg->min_temp) * cfg->ramp_percent / 100.0);
}

gdouble config_get_coef(const Config *cfg, const gchar *fan)
{
    gdouble *v = g_hash_table_lookup(cfg->coef, fan);
    return v ? CLAMP(*v, FC_COEF_MIN, FC_COEF_MAX) : 1.0;
}

void config_set_coef(Config *cfg, const gchar *fan, gdouble value)
{
    gdouble *v = g_new(gdouble, 1);
    /* Поле ввода идёт шагом 0.05 и оставляет погрешность двоичной арифметики
     * (0.40000000000000002); в файле храним ровно сотые. */
    *v = round(CLAMP(value, FC_COEF_MIN, FC_COEF_MAX) * 100.0) / 100.0;
    g_hash_table_insert(cfg->coef, g_strdup(fan), v);
}

static gboolean get_int(GKeyFile *kf, const gchar *key, gint *out)
{
    if (!g_key_file_has_key(kf, GROUP_CONTROL, key, NULL))
        return FALSE;
    gint v = g_key_file_get_integer(kf, GROUP_CONTROL, key, NULL);
    *out = v;
    return TRUE;
}

static void load_coefs(Config *c, GKeyFile *kf)
{
    if (!g_key_file_has_group(kf, GROUP_COEF))
        return;
    gsize n = 0;
    gchar **keys = g_key_file_get_keys(kf, GROUP_COEF, &n, NULL);
    if (keys == NULL)
        return;
    for (gsize i = 0; i < n; i++) {
        gchar *text = g_key_file_get_string(kf, GROUP_COEF, keys[i], NULL);
        if (text == NULL)
            continue;
        gchar *end = NULL;
        gdouble value = g_ascii_strtod(g_strstrip(text), &end);
        if (end != text && *end == '\0') /* иначе — опечатка в файле, берём 1.0 */
            config_set_coef(c, keys[i], value);
        g_free(text);
    }
    g_strfreev(keys);
}

Config *config_load(void)
{
    Config *c = g_new0(Config, 1);
    c->coef = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    set_defaults(c);

    GKeyFile *kf = g_key_file_new();
    gchar *path = config_path();
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        if (g_key_file_has_key(kf, GROUP_CONTROL, "Sensor", NULL))
            c->sensor_id = g_key_file_get_string(kf, GROUP_CONTROL, "Sensor", NULL);
        if (c->sensor_id != NULL && *c->sensor_id == '\0')
            g_clear_pointer(&c->sensor_id, g_free);
        if (g_key_file_has_key(kf, GROUP_CONTROL, "SensorIndex", NULL))
            c->sensor_index = g_key_file_get_integer(kf, GROUP_CONTROL, "SensorIndex", NULL);
        if (g_key_file_has_key(kf, GROUP_CONTROL, "Fans", NULL))
            c->fan_id = g_key_file_get_string(kf, GROUP_CONTROL, "Fans", NULL);
        if (c->fan_id != NULL && *c->fan_id == '\0')
            g_clear_pointer(&c->fan_id, g_free);

        get_int(kf, "MinTemp", &c->min_temp);
        get_int(kf, "MaxTemp", &c->max_temp);
        get_int(kf, "Interval", &c->interval);
        if (c->min_temp < TEMP_ABS_MIN || c->max_temp > TEMP_ABS_MAX || c->min_temp >= c->max_temp) {
            c->min_temp = FC_CONFIG_DEFAULT_MIN_TEMP;
            c->max_temp = FC_CONFIG_DEFAULT_MAX_TEMP;
        }
        get_int(kf, "RampPercent", &c->ramp_percent);
        c->ramp_percent = CLAMP(c->ramp_percent, 0, 100);
        c->interval = CLAMP(c->interval, 1, 10);
        if (g_key_file_has_key(kf, GROUP_CONTROL, "TrayLabel", NULL))
            c->tray_label = g_key_file_get_boolean(kf, GROUP_CONTROL, "TrayLabel", NULL);
        load_coefs(c, kf);
    }
    g_key_file_free(kf);
    g_free(path);
    return c;
}

void config_free(Config *cfg)
{
    if (cfg == NULL)
        return;
    g_free(cfg->sensor_id);
    g_free(cfg->fan_id);
    if (cfg->coef)
        g_hash_table_unref(cfg->coef);
    g_free(cfg);
}

gboolean config_save(Config *cfg, GError **error)
{
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_comment(kf, NULL, NULL, _("fancontrol-gui: fan control settings. This file is managed by the "
                                              "program."), NULL);

    g_key_file_set_string(kf, GROUP_CONTROL, "Sensor", cfg->sensor_id ? cfg->sensor_id : "");
    g_key_file_set_integer(kf, GROUP_CONTROL, "SensorIndex", cfg->sensor_index);
    g_key_file_set_string(kf, GROUP_CONTROL, "Fans", cfg->fan_id ? cfg->fan_id : "");
    g_key_file_set_integer(kf, GROUP_CONTROL, "MinTemp", cfg->min_temp);
    g_key_file_set_integer(kf, GROUP_CONTROL, "RampPercent", cfg->ramp_percent);
    g_key_file_set_integer(kf, GROUP_CONTROL, "MaxTemp", cfg->max_temp);
    g_key_file_set_integer(kf, GROUP_CONTROL, "Interval", cfg->interval);
    g_key_file_set_boolean(kf, GROUP_CONTROL, "TrayLabel", cfg->tray_label);

    GHashTableIter it;
    gpointer key, value;
    g_hash_table_iter_init(&it, cfg->coef);
    while (g_hash_table_iter_next(&it, &key, &value)) {
        /* Строкой с двумя знаками: GKeyFile печатает double с 17 знаками
         * (0.40000000000000002), а файл читает человек. Точка — всегда
         * точка: g_ascii_formatd не зависит от локали (в русской %.2f даёт
         * «1,25»). */
        gchar buf[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(buf, sizeof buf, "%.2f", *(gdouble *)value);
        g_key_file_set_string(kf, GROUP_COEF, key, buf);
    }

    gchar *data = g_key_file_to_data(kf, NULL, NULL);
    g_key_file_free(kf);

    gchar *path = config_path();
    gchar *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    gchar *tmp = g_strdup_printf("%s.tmp", path);

    gboolean ok = g_file_set_contents(tmp, data, -1, error);
    if (ok && g_rename(tmp, path) != 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                    _("Could not save %s: %s"), path, g_strerror(errno));
        ok = FALSE;
        g_unlink(tmp);
    }

    g_free(tmp);
    g_free(dir);
    g_free(path);
    g_free(data);
    return ok;
}
