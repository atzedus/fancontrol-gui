#include "hwmon.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static gchar *root_override = NULL;

void hwmon_set_root(const gchar *root)
{
    g_free(root_override);
    root_override = g_strdup(root);
}

const gchar *hwmon_get_root(void)
{
    return root_override ? root_override : "/sys";
}

static void temp_free(gpointer p)
{
    HwmonTemp *t = p;
    g_free(t->label);
    g_free(t->input);
    g_free(t);
}

static void fan_free(gpointer p)
{
    HwmonFan *f = p;
    g_free(f->name);
    g_free(f->label);
    g_free(f->dir);
    g_free(f);
}

void hwmon_dev_free(gpointer p)
{
    HwmonDev *d = p;
    if (d == NULL)
        return;
    g_free(d->id);
    g_free(d->sysdir);
    g_free(d->name);
    if (d->temps)
        g_ptr_array_unref(d->temps);
    if (d->fans)
        g_ptr_array_unref(d->fans);
    g_free(d);
}

/* ---------- чтение атрибутов ---------- */

gboolean hwmon_read_str(const gchar *path, gchar **out)
{
    if (out)
        *out = NULL;
    gchar *buf = NULL;
    if (!g_file_get_contents(path, &buf, NULL, NULL))
        return FALSE;
    g_strstrip(buf);
    if (out)
        *out = buf;
    else
        g_free(buf);
    return TRUE;
}

gboolean hwmon_read_int(const gchar *path, gint *out)
{
    gchar *s = NULL;
    if (!hwmon_read_str(path, &s) || s == NULL || *s == '\0') {
        g_free(s);
        return FALSE;
    }
    if (out)
        *out = (gint)g_ascii_strtoll(s, NULL, 10);
    g_free(s);
    return TRUE;
}

gboolean hwmon_read_temp(const HwmonTemp *temp, gint *temp_c)
{
    gint milli;
    if (!hwmon_read_int(temp->input, &milli))
        return FALSE;
    *temp_c = milli / 1000; /* как в исходной программе — без округления */
    return TRUE;
}

gboolean hwmon_read_fan_rpm(const HwmonFan *fan, gint *rpm)
{
    gchar *path = g_strdup_printf("%s/%s_input", fan->dir, fan->name);
    gboolean ok = hwmon_read_int(path, rpm);
    g_free(path);
    return ok;
}

gboolean hwmon_fan_writable(const HwmonFan *fan)
{
    const gchar *suffixes[] = { "manual", "output" };
    for (guint i = 0; i < G_N_ELEMENTS(suffixes); i++) {
        gchar *path = g_strdup_printf("%s/%s_%s", fan->dir, fan->name, suffixes[i]);
        gboolean ok = g_file_test(path, G_FILE_TEST_EXISTS) && access(path, W_OK) == 0;
        g_free(path);
        if (!ok)
            return FALSE;
    }
    return TRUE;
}

/* ---------- сканирование ---------- */

/* "temp12_input" с prefix "temp" и suffix "_input" -> index 12 */
static gboolean parse_attr(const gchar *name, const gchar *prefix, const gchar *suffix, gint *index)
{
    if (!g_str_has_prefix(name, prefix) || !g_str_has_suffix(name, suffix))
        return FALSE;
    const gchar *digits = name + strlen(prefix);
    gsize n = strlen(name) - strlen(prefix) - strlen(suffix);
    if (n == 0 || n > 4)
        return FALSE;
    for (gsize i = 0; i < n; i++)
        if (!g_ascii_isdigit(digits[i]))
            return FALSE;
    *index = (gint)g_ascii_strtoll(digits, NULL, 10);
    return TRUE;
}

static gint fan_number(const HwmonFan *f)
{
    return (gint)g_ascii_strtoll(f->name + 3, NULL, 10);
}

static HwmonTemp *find_temp(GPtrArray *temps, gint index)
{
    for (guint i = 0; i < temps->len; i++)
        if (((HwmonTemp *)temps->pdata[i])->index == index)
            return temps->pdata[i];
    return NULL;
}

static HwmonFan *find_fan(GPtrArray *fans, gint number)
{
    for (guint i = 0; i < fans->len; i++)
        if (fan_number(fans->pdata[i]) == number)
            return fans->pdata[i];
    return NULL;
}

static gint cmp_temp(gconstpointer a, gconstpointer b)
{
    const HwmonTemp *ta = *(HwmonTemp *const *)a, *tb = *(HwmonTemp *const *)b;
    return (ta->index > tb->index) - (ta->index < tb->index);
}

static gint cmp_fan(gconstpointer a, gconstpointer b)
{
    gint na = fan_number(*(HwmonFan *const *)a), nb = fan_number(*(HwmonFan *const *)b);
    return (na > nb) - (na < nb);
}

/* Собирает tempN_input и fanN_output из одного каталога. */
static void scan_dir(const gchar *dir, GPtrArray *temps, GPtrArray *fans)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return;

    const gchar *name;
    while ((name = g_dir_read_name(d)) != NULL) {
        gint index;

        if (parse_attr(name, "temp", "_input", &index) && find_temp(temps, index) == NULL) {
            HwmonTemp *t = g_new0(HwmonTemp, 1);
            t->index = index;
            t->input = g_build_filename(dir, name, NULL);
            gchar *label_file = g_strdup_printf("%s/temp%d_label", dir, index);
            t->has_label = hwmon_read_str(label_file, &t->label) && t->label != NULL && *t->label != '\0';
            g_free(label_file);
            g_ptr_array_add(temps, t);

        } else if (parse_attr(name, "fan", "_output", &index) && find_fan(fans, index) == NULL) {
            HwmonFan *f = g_new0(HwmonFan, 1);
            f->name = g_strdup_printf("fan%d", index);
            f->dir = g_strdup(dir);
            gchar *label_file = g_strdup_printf("%s/fan%d_label", dir, index);
            if (!hwmon_read_str(label_file, &f->label) || f->label == NULL || *f->label == '\0') {
                g_free(f->label);
                f->label = g_strdup(f->name);
            }
            g_free(label_file);
            gchar *min_file = g_strdup_printf("%s/fan%d_min", dir, index);
            gchar *max_file = g_strdup_printf("%s/fan%d_max", dir, index);
            f->has_limits = hwmon_read_int(min_file, &f->min) && hwmon_read_int(max_file, &f->max) &&
                            f->min <= f->max;
            g_free(min_file);
            g_free(max_file);
            g_ptr_array_add(fans, f);
        }
    }
    g_dir_close(d);
}

static gchar *canonical(const gchar *path)
{
    gchar buf[PATH_MAX];
    if (realpath(path, buf) != NULL)
        return g_strdup(buf);
    return g_strdup(path);
}

static gchar *device_name(const gchar *sysdir)
{
    const gchar *candidates[] = { "name", "device/name" };
    for (guint i = 0; i < G_N_ELEMENTS(candidates); i++) {
        gchar *path = g_build_filename(sysdir, candidates[i], NULL);
        gchar *s = NULL;
        gboolean ok = hwmon_read_str(path, &s);
        g_free(path);
        if (ok && s != NULL && *s != '\0')
            return s;
        g_free(s);
    }
    return g_path_get_basename(sysdir);
}

static gint cmp_hwmon_dir(gconstpointer a, gconstpointer b)
{
    gint64 ia = g_ascii_strtoll((const gchar *)a + 5, NULL, 10);
    gint64 ib = g_ascii_strtoll((const gchar *)b + 5, NULL, 10);
    return (ia > ib) - (ia < ib);
}

GPtrArray *hwmon_scan(void)
{
    GPtrArray *devs = g_ptr_array_new_with_free_func(hwmon_dev_free);
    gchar *class_dir = g_build_filename(hwmon_get_root(), "class", "hwmon", NULL);

    GList *names = NULL;
    GDir *d = g_dir_open(class_dir, 0, NULL);
    if (d != NULL) {
        const gchar *name;
        while ((name = g_dir_read_name(d)) != NULL)
            if (g_str_has_prefix(name, "hwmon"))
                names = g_list_insert_sorted(names, g_strdup(name), cmp_hwmon_dir);
        g_dir_close(d);
    }

    for (GList *l = names; l != NULL; l = l->next) {
        HwmonDev *dev = g_new0(HwmonDev, 1);
        dev->sysdir = g_build_filename(class_dir, l->data, NULL);
        dev->temps = g_ptr_array_new_with_free_func(temp_free);
        dev->fans = g_ptr_array_new_with_free_func(fan_free);

        /* Современные драйверы кладут атрибуты в сам hwmonN, старые (applesmc)
         * — в родительский каталог устройства. */
        scan_dir(dev->sysdir, dev->temps, dev->fans);
        gchar *devdir = g_build_filename(dev->sysdir, "device", NULL);
        if (g_file_test(devdir, G_FILE_TEST_IS_DIR))
            scan_dir(devdir, dev->temps, dev->fans);
        g_free(devdir);

        if (dev->temps->len == 0 && dev->fans->len == 0) {
            hwmon_dev_free(dev);
            continue;
        }

        g_ptr_array_sort(dev->temps, cmp_temp);
        g_ptr_array_sort(dev->fans, cmp_fan);
        dev->id = canonical(dev->sysdir);
        dev->name = device_name(dev->sysdir);
        g_ptr_array_add(devs, dev);
    }

    g_list_free_full(names, g_free);
    g_free(class_dir);
    return devs;
}

/* ---------- поиск ---------- */

HwmonDev *hwmon_find_by_id(GPtrArray *devs, const gchar *id)
{
    if (id == NULL)
        return NULL;
    for (guint i = 0; i < devs->len; i++)
        if (g_strcmp0(((HwmonDev *)devs->pdata[i])->id, id) == 0)
            return devs->pdata[i];
    return NULL;
}

HwmonTemp *hwmon_find_temp(const HwmonDev *dev, gint index)
{
    if (dev == NULL)
        return NULL;
    return find_temp(dev->temps, index);
}

HwmonFan *hwmon_find_fan(const HwmonDev *dev, const gchar *name)
{
    if (dev == NULL || name == NULL || !g_str_has_prefix(name, "fan"))
        return NULL;
    return find_fan(dev->fans, (gint)g_ascii_strtoll(name + 3, NULL, 10));
}

gchar *hwmon_temp_title(const HwmonDev *dev, const HwmonTemp *temp)
{
    if (temp->has_label)
        return g_strdup_printf("%s — %s (temp%d)", dev->name, temp->label, temp->index);
    return g_strdup_printf("%s — temp%d", dev->name, temp->index);
}
