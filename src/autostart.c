#include "autostart.h"
#include "i18n.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <unistd.h>

#define DESKTOP_FILE "org.fancontrol.gui.desktop"
#define GROUP "Desktop Entry"

/* Насколько секунд отложить запуск после входа — дать панели и службам
 * подняться (у старого fancontrol.sh стояло 15). */
#define AUTOSTART_DELAY_SECONDS 5

gchar *autostart_file_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "autostart", DESKTOP_FILE, NULL);
}

/* Путь к исполняемому файлу этой программы — по нему и пойдёт автозапуск. */
static gchar *program_path(void)
{
    gchar *exe = g_file_read_link("/proc/self/exe", NULL);
    return exe != NULL ? exe : g_strdup("fancontrol-gui");
}

gboolean autostart_is_enabled(void)
{
    gchar *path = autostart_file_path();
    GKeyFile *kf = g_key_file_new();
    gboolean enabled = FALSE;

    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        gboolean hidden = g_key_file_get_boolean(kf, GROUP, "Hidden", NULL);
        gboolean on = !g_key_file_has_key(kf, GROUP, "X-GNOME-Autostart-enabled", NULL) ||
                      g_key_file_get_boolean(kf, GROUP, "X-GNOME-Autostart-enabled", NULL);
        enabled = !hidden && on;
    }

    g_key_file_free(kf);
    g_free(path);
    return enabled;
}

/*
 * Код текущего языка ("ru", "ru_RU") — так же, как его выбирает gettext:
 * сначала LANGUAGE (может быть списком через ':'), потом LC_ALL, LC_MESSAGES,
 * LANG. NULL — язык не задан (C, POSIX).
 */
static gchar *current_language(void)
{
    static const gchar *vars[] = { "LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG" };
    for (guint i = 0; i < G_N_ELEMENTS(vars); i++) {
        const gchar *v = g_getenv(vars[i]);
        if (v == NULL || *v == '\0' || g_strcmp0(v, "C") == 0 || g_strcmp0(v, "POSIX") == 0)
            continue;
        const gchar *colon = strchr(v, ':');
        gsize len = colon != NULL ? (gsize)(colon - v) : strlen(v);
        const gchar *dot = memchr(v, '.', len);
        const gchar *at = memchr(v, '@', len);
        if (dot != NULL)
            len = MIN(len, (gsize)(dot - v));
        if (at != NULL)
            len = MIN(len, (gsize)(at - v));
        if (len == 1 && v[0] == 'C')
            return NULL; /* C.UTF-8 */
        return g_strndup(v, len);
    }
    return NULL;
}

gboolean autostart_set_enabled(gboolean enabled, GError **error)
{
    gchar *path = autostart_file_path();

    if (!enabled) {
        gboolean ok = g_unlink(path) == 0 || errno == ENOENT;
        if (!ok)
            g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                        _("Could not remove %s: %s"), path, g_strerror(errno));
        g_free(path);
        return ok;
    }

    gchar *exe = program_path();
    gchar *exec = g_strdup_printf("%s --hidden", exe);
    g_free(exe);

    GKeyFile *kf = g_key_file_new();
    g_key_file_set_string(kf, GROUP, "Type", "Application");
    /* Как в data/org.fancontrol.gui.desktop: без локали в ключе — английский,
     * с локалью — перевод на текущий язык. */
    g_key_file_set_string(kf, GROUP, "Name", "Fan Control");
    g_key_file_set_string(kf, GROUP, "Comment", "Controls fan speeds from a temperature sensor");
    gchar *lang = current_language();
    if (lang != NULL) {
        gchar *key = g_strdup_printf("Name[%s]", lang);
        g_key_file_set_string(kf, GROUP, key, _("Fan Control"));
        g_free(key);
        key = g_strdup_printf("Comment[%s]", lang);
        g_key_file_set_string(kf, GROUP, key, _("Controls fan speeds from a temperature sensor"));
        g_free(key);
        g_free(lang);
    }
    g_key_file_set_string(kf, GROUP, "Exec", exec);
    g_key_file_set_string(kf, GROUP, "Icon", "org.fancontrol.gui");
    g_key_file_set_boolean(kf, GROUP, "X-GNOME-Autostart-enabled", TRUE);
    g_key_file_set_integer(kf, GROUP, "X-GNOME-Autostart-Delay", AUTOSTART_DELAY_SECONDS);
    g_free(exec);

    gchar *data = g_key_file_to_data(kf, NULL, NULL);
    g_key_file_free(kf);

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
