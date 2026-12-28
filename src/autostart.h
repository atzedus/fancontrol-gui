/*
 * autostart.h — автоматический запуск программы при входе в систему.
 *
 * Используется тот же механизм, что и «Запускаемые приложения» Cinnamon:
 * файл ~/.config/autostart/org.fancontrol.gui.desktop. Прав root не нужно.
 */
#ifndef FC_AUTOSTART_H
#define FC_AUTOSTART_H

#include <glib.h>

G_BEGIN_DECLS

gchar    *autostart_file_path(void);
gboolean  autostart_is_enabled(void);

/* Включает автозапуск (программа стартует свернутой в трей) или удаляет его. */
gboolean  autostart_set_enabled(gboolean enabled, GError **error);

G_END_DECLS

#endif /* FC_AUTOSTART_H */
