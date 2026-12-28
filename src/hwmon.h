/*
 * hwmon.h — поиск и чтение датчиков температуры и вентиляторов в /sys/class/hwmon.
 *
 * Устройства идентифицируются realpath-ом каталога /sys/class/hwmon/hwmonN —
 * он не меняется между загрузками, в отличие от номера hwmonN.
 */
#ifndef FC_HWMON_H
#define FC_HWMON_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
    gint     index;     /* N в tempN_input */
    gchar   *label;     /* из tempN_label; NULL, если файла нет */
    gchar   *input;     /* полный путь к tempN_input */
    gboolean has_label; /* есть непустой tempN_label */
} HwmonTemp;

typedef struct {
    gchar    *name;  /* "fan1" */
    gchar    *label; /* из fan1_label или "fan1" */
    gchar    *dir;   /* каталог с fan1_input / fan1_output / fan1_manual */
    gint      min;   /* fan1_min, об/мин */
    gint      max;   /* fan1_max, об/мин */
    gboolean  has_limits; /* min и max прочитаны и min <= max */
} HwmonFan;

typedef struct {
    gchar     *id;     /* стабильный идентификатор: realpath(hwmonN) */
    gchar     *sysdir; /* /sys/class/hwmon/hwmonN */
    gchar     *name;   /* name, затем device/name, иначе hwmonN */
    GPtrArray *temps;  /* HwmonTemp *, по возрастанию index */
    GPtrArray *fans;   /* HwmonFan *, только те, у кого есть fanN_output */
} HwmonDev;

/* Переопределить корень sysfs (только для автотестов: $FANCONTROL_HWMON_ROOT). */
void        hwmon_set_root(const gchar *root);
const gchar *hwmon_get_root(void);

/* Обходит все /sys/class/hwmon/hwmon* (и их подкаталог device/, где старые
 * драйверы вроде applesmc держат атрибуты). Возвращает GPtrArray из HwmonDev *. */
GPtrArray  *hwmon_scan(void);
void        hwmon_dev_free(gpointer dev);

HwmonDev   *hwmon_find_by_id(GPtrArray *devs, const gchar *id);
HwmonTemp  *hwmon_find_temp(const HwmonDev *dev, gint index);
HwmonFan   *hwmon_find_fan(const HwmonDev *dev, const gchar *name);

/* Чтение атрибутов. Функции возвращают FALSE, если файл не читается. */
gboolean    hwmon_read_str(const gchar *path, gchar **out);
gboolean    hwmon_read_int(const gchar *path, gint *out);
gboolean    hwmon_read_temp(const HwmonTemp *temp, gint *temp_c);
gboolean    hwmon_read_fan_rpm(const HwmonFan *fan, gint *rpm);

/* "amdgpu — edge (temp1)". */
gchar      *hwmon_temp_title(const HwmonDev *dev, const HwmonTemp *temp);

/* TRUE, если fanN_manual и fanN_output доступны на запись текущему процессу. */
gboolean    hwmon_fan_writable(const HwmonFan *fan);

G_END_DECLS

#endif /* FC_HWMON_H */
