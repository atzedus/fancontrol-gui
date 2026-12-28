/*
 * helper_client.h — связь графической программы с привилегированным помощником
 * fancontrol-helper (см. src/helper/fancontrol-helper.c).
 *
 * Помощник запускается один раз — напрямую, если атрибуты уже доступны на
 * запись (запуск от root), или через pkexec. Дальше программа синхронно
 * обменивается с ним строками по каналам stdin/stdout.
 */
#ifndef FC_HELPER_CLIENT_H
#define FC_HELPER_CLIENT_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct _Helper Helper;

/* Вызывается один раз, когда помощник ответил на PING. При ошибке helper == NULL
 * и error описывает причину (например, отменён диалог pkexec). */
typedef void (*HelperReadyFunc)(Helper *helper, GError *error, gpointer user_data);

/* Вызывается, когда уже работавший помощник неожиданно завершился.
 * После возврата объект helper освобождается — сохранять указатель нельзя. */
typedef void (*HelperDeadFunc)(Helper *helper, gpointer user_data);

#define FC_HELPER_ERROR fc_helper_error_quark()
GQuark fc_helper_error_quark(void);

enum {
    FC_HELPER_ERR_START,        /* не удалось запустить */
    FC_HELPER_ERR_NOT_AUTHORIZED, /* polkit не дал прав или диалог отменён — повторять бессмысленно */
    FC_HELPER_ERR_IO,           /* ошибка обмена */
    FC_HELPER_ERR_DEAD,         /* помощник не запущен или завершился */
    FC_HELPER_ERR_REPLY         /* помощник ответил ERR */
};

/* Путь к fancontrol-helper: рядом с fancontrol-gui (запуск без установки)
 * или там, куда его кладёт make install. NULL, если не найден. */
gchar   *helper_locate(void);

/* Запускает помощника и ждёт ответа на PING (асинхронно — диалог pkexec может
 * занимать сколько угодно времени). sys_root (поддельное sysfs) и locale_dir
 * (каталог переводов) передаются только без pkexec: в тестах и при запуске
 * без установки. */
void     helper_start_async(const gchar *path, gboolean via_pkexec, const gchar *sys_root,
                            const gchar *locale_dir, HelperReadyFunc ready, gpointer user_data);

void     helper_set_on_dead(Helper *h, HelperDeadFunc dead, gpointer user_data);
gboolean helper_is_alive(const Helper *h);

gboolean helper_add_fan(Helper *h, const gchar *dir, const gchar *fan, gint *min, gint *max, GError **error);
gboolean helper_set_mode(Helper *h, gboolean manual, GError **error);
gboolean helper_set_fan(Helper *h, const gchar *fan, gint rpm, gint *written, GError **error);

/* Просит помощника вернуть вентиляторы системе (QUIT), дожидается ответа
 * до 2 секунд и освобождает объект. Безопасно вызывать с NULL. */
void     helper_quit(Helper *h);

/* Просит помощника выйти, НЕ возвращая вентиляторы системе (KEEP): они остаются
 * в ручном режиме на последних записанных оборотах. Освобождает объект.
 * Возвращает TRUE, если помощник подтвердил команду; иначе состояние
 * вентиляторов неизвестно, и они возвращаются системе, как при helper_quit(). */
gboolean helper_keep(Helper *h);

G_END_DECLS

#endif /* FC_HELPER_CLIENT_H */
