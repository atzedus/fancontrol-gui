/*
 * test_autostart.c — проверки включения/отключения автозапуска.
 * Запускается из tests/run-tests.sh с XDG_CONFIG_HOME во временном каталоге.
 */
#include "autostart.h"

static gint failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            g_printerr("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

int main(void)
{
    CHECK(!autostart_is_enabled());

    GError *error = NULL;
    CHECK(autostart_set_enabled(TRUE, &error));
    if (error != NULL) {
        g_printerr("  FAIL включить автозапуск: %s\n", error->message);
        g_clear_error(&error);
        failures++;
    }
    CHECK(autostart_is_enabled());

    gchar *path = autostart_file_path();
    CHECK(g_str_has_suffix(path, "/autostart/org.fancontrol.gui.desktop"));
    gchar *content = NULL;
    CHECK(g_file_get_contents(path, &content, NULL, NULL));
    CHECK(content != NULL && strstr(content, "Exec=") != NULL);
    CHECK(content != NULL && strstr(content, "--hidden") != NULL);
    CHECK(content != NULL && strstr(content, "X-GNOME-Autostart-enabled=true") != NULL);
    CHECK(content != NULL && strstr(content, "Type=Application") != NULL);
    g_free(content);
    g_free(path);

    CHECK(autostart_set_enabled(FALSE, &error));
    if (error != NULL) {
        g_printerr("  FAIL отключить автозапуск: %s\n", error->message);
        g_clear_error(&error);
        failures++;
    }
    CHECK(!autostart_is_enabled());

    /* Повторное отключение не ошибка. */
    CHECK(autostart_set_enabled(FALSE, &error));
    if (error != NULL) {
        g_printerr("  FAIL повторное отключение: %s\n", error->message);
        g_clear_error(&error);
        failures++;
    }

    if (failures > 0) {
        g_printerr("test_autostart: не прошло проверок: %d\n", failures);
        return 1;
    }
    g_print("  ok   автозапуск: файл создаётся, читается и удаляется\n");
    return 0;
}
