/*
 * i18n.h — перевод интерфейса.
 *
 * Тексты в коде написаны по-английски: это язык по умолчанию и он же запасной,
 * когда перевода для текущего языка нет. Переводы лежат в
 * share/locale/<язык>/LC_MESSAGES/fancontrol-gui.mo.
 *
 * _(текст)            — перевести текст;
 * _n(один, много, n)   — перевести с учётом числа (формы множественного).
 */
#ifndef FC_I18N_H
#define FC_I18N_H

#include <glib.h>

#define FC_GETTEXT_PACKAGE "fancontrol-gui"

/* Системный каталог переводов; задаётся при сборке. */
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif
/* Перевод рядом со сборкой (build/locale) — для запуска без установки. */
#ifndef DEV_LOCALE_DIR
#define DEV_LOCALE_DIR ""
#endif

/* Настроить язык по переменным окружения и подключить каталоги переводов.
 * Вызывается один раз при старте вместо setlocale(LC_ALL, ""). */
void fc_init_locale(void);

const gchar *fc_gettext(const gchar *msgid);
const gchar *fc_ngettext(const gchar *singular, const gchar *plural, gulong n);

#define _(String) fc_gettext(String)
#define _n(Singular, Plural, n) fc_ngettext(Singular, Plural, (gulong)(n))

#endif /* FC_I18N_H */
