/*
 * i18n.c — где искать перевод.
 *
 * Перевод берётся из системного каталога share/locale. Если в нём нет
 * перевода для текущего языка (программа запущена без установки, из build/),
 * каталогом становится build/locale рядом со сборкой. Нет перевода нигде —
 * остаётся исходный английский текст.
 */
#include "i18n.h"

#include <locale.h>
#include <libintl.h>
#include <string.h>

/* Добавить имя языка в список, если его там ещё нет. */
static void add_language(GPtrArray *out, const gchar *name)
{
    if (*name == '\0')
        return;
    for (guint i = 0; i < out->len; i++) {
        if (strcmp(out->pdata[i], name) == 0)
            return;
    }
    g_ptr_array_add(out, g_strdup(name));
}

/*
 * "ru_RU.UTF-8@euro" -> "ru_RU.UTF-8@euro", "ru_RU.UTF-8", "ru_RU", "ru":
 * каждый раз отрезаем крайний справа разделитель (кодировка, модификатор,
 * страна).
 */
static void add_language_variants(GPtrArray *out, const gchar *value)
{
    const gchar *end = value + strlen(value);
    for (;;) {
        gchar *name = g_strndup(value, end - value);
        add_language(out, name);
        g_free(name);

        const gchar *cut = NULL;
        for (const gchar *sep = ".@_"; *sep != '\0'; sep++) {
            for (const gchar *p = value; p < end; p++) {
                if (*p == *sep && (cut == NULL || p > cut))
                    cut = p;
            }
        }
        if (cut == NULL)
            break;
        end = cut;
    }
}

/*
 * Языки, в которых ищется перевод, по убыванию приоритета — как у самого
 * gettext: сначала LANGUAGE (может быть списком через ':'), потом локаль
 * из LC_ALL, LC_MESSAGES, LANG.
 */
static gchar **language_names(void)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    static const gchar *vars[] = { "LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG" };
    for (guint i = 0; i < G_N_ELEMENTS(vars); i++) {
        const gchar *value = g_getenv(vars[i]);
        if (value == NULL || g_strcmp0(value, "C") == 0 || g_strcmp0(value, "POSIX") == 0)
            continue;
        gchar **items = g_strsplit(value, ":", -1);
        for (guint j = 0; items[j] != NULL; j++)
            add_language_variants(out, items[j]);
        g_strfreev(items);
    }
    g_ptr_array_add(out, NULL);
    return (gchar **)g_ptr_array_free(out, FALSE);
}

/* Есть ли в каталоге перевод хотя бы для одного из языков. */
static gboolean has_catalog(const gchar *dir, const gchar *const *languages)
{
    for (guint i = 0; languages[i] != NULL; i++) {
        gchar *path = g_build_filename(dir, languages[i], "LC_MESSAGES", FC_GETTEXT_PACKAGE ".mo", NULL);
        gboolean found = g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_free(path);
        if (found)
            return TRUE;
    }
    return FALSE;
}

void fc_init_locale(void)
{
    setlocale(LC_ALL, "");

    const gchar *dir = LOCALEDIR;
    gchar **languages = language_names();
    if (!has_catalog(LOCALEDIR, (const gchar *const *)languages) &&
        has_catalog(DEV_LOCALE_DIR, (const gchar *const *)languages))
        dir = DEV_LOCALE_DIR;
    g_strfreev(languages);

    bindtextdomain(FC_GETTEXT_PACKAGE, dir);
    bind_textdomain_codeset(FC_GETTEXT_PACKAGE, "UTF-8");
}

const gchar *fc_gettext(const gchar *msgid)
{
    return dgettext(FC_GETTEXT_PACKAGE, msgid);
}

const gchar *fc_ngettext(const gchar *singular, const gchar *plural, gulong n)
{
    return dngettext(FC_GETTEXT_PACKAGE, singular, plural, n);
}
