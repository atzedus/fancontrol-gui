#include "helper_client.h"
#include "i18n.h"

#include <errno.h>
#include <glib-unix.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>   /* sscanf */
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define REPLY_TIMEOUT_MS 3000  /* помощник отвечает за миллисекунды */
#define QUIT_WAIT_MS     2000  /* сколько ждать выхода после QUIT */
#define PKEXEC_PATH      "/usr/bin/pkexec"

struct _Helper {
    GPid     pid;
    gint     in_fd, out_fd;
    GString *buf;              /* прочитанное из stdout без завершённой строки */
    guint    io_id, child_id;
    gboolean alive;
    gboolean ready;            /* получил ответ на PING (или уже не получит) */
    gboolean disposing;        /* идёт освобождение — helper_quit() игнорируется */
    gboolean eof;
    gboolean via_pkexec;

    HelperReadyFunc ready_cb;
    gpointer        ready_ud;
    HelperDeadFunc  dead_cb;
    gpointer        dead_ud;
};

GQuark fc_helper_error_quark(void)
{
    return g_quark_from_static_string("fc-helper-error-quark");
}

gchar *helper_locate(void)
{
    /* 1. Рядом с самой программой — запуск из build/ без установки. */
    gchar *exe = g_file_read_link("/proc/self/exe", NULL);
    if (exe != NULL) {
        gchar *dir = g_path_get_dirname(exe);
        gchar *path = g_build_filename(dir, "fancontrol-helper", NULL);
        g_free(dir);
        g_free(exe);
        if (g_file_test(path, G_FILE_TEST_IS_EXECUTABLE))
            return path;
        g_free(path);
    }
    /* 2. Туда, куда его кладёт make install. */
    if (g_file_test(HELPER_INSTALL_PATH, G_FILE_TEST_IS_EXECUTABLE))
        return g_strdup(HELPER_INSTALL_PATH);
    return NULL;
}

gboolean helper_is_alive(const Helper *h)
{
    return h != NULL && h->alive && h->ready;
}

static void helper_free(Helper *h)
{
    if (h == NULL)
        return;
    g_clear_handle_id(&h->io_id, g_source_remove);
    g_clear_handle_id(&h->child_id, g_source_remove);
    if (h->in_fd >= 0)
        close(h->in_fd);
    if (h->out_fd >= 0)
        close(h->out_fd);
    if (h->buf != NULL)
        g_string_free(h->buf, TRUE);
    g_free(h);
}

static gboolean write_all(gint fd, const gchar *data, gsize len, GError **error)
{
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_IO,
                        _("error writing to the helper: %s"), g_strerror(errno));
            return FALSE;
        }
        data += n;
        len -= (gsize)n;
    }
    return TRUE;
}

/* Блокирующе читает одну строку ответа (без '\n') не дольше timeout_ms. */
static gboolean read_line(Helper *h, gint timeout_ms, gchar **line, GError **error)
{
    for (;;) {
        gchar *nl = strchr(h->buf->str, '\n');
        if (nl != NULL) {
            *line = g_strndup(h->buf->str, nl - h->buf->str);
            g_string_erase(h->buf, 0, nl - h->buf->str + 1);
            return TRUE;
        }

        struct pollfd pfd = { h->out_fd, POLLIN, 0 };
        gint r = poll(&pfd, 1, timeout_ms);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_IO,
                        _("error reading from the helper: %s"), g_strerror(errno));
            return FALSE;
        }
        if (r == 0) {
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_IO,
                        _("the helper has not answered for %d ms"), timeout_ms);
            return FALSE;
        }

        gchar tmp[4096];
        ssize_t n = read(h->out_fd, tmp, sizeof tmp);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_IO,
                        _("error reading from the helper: %s"), g_strerror(errno));
            return FALSE;
        }
        if (n == 0) {
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_DEAD, "%s",
                        _("the helper has exited"));
            return FALSE;
        }
        g_string_append_len(h->buf, tmp, n);
    }
}

static void set_exit_error(GError **error, gint status, gboolean via_pkexec)
{
    if (WIFEXITED(status)) {
        gint code = WEXITSTATUS(status);
        if (via_pkexec && code == 126) {
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_NOT_AUTHORIZED, "%s",
                        _("Helper not started: access not granted — the authorization dialog was cancelled or "
                           "declined"));
        } else if (via_pkexec && code == 127) {
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_NOT_AUTHORIZED, "%s",
                        _("Helper not started: could not run pkexec or fancontrol-helper"));
        } else {
            g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_START,
                        _("The helper exited with code %d without answering the request"), code);
        }
    } else if (WIFSIGNALED(status)) {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_START,
                    _("The helper was terminated by signal %d without answering the request"), WTERMSIG(status));
    } else {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_START, "%s",
                    _("The helper exited without answering the request"));
    }
}

static void reap_child(GPid pid, gint status, gpointer user_data)
{
    (void)status;
    (void)user_data;
    g_spawn_close_pid(pid);
}

static void on_child_exited(GPid pid, gint status, gpointer user_data)
{
    Helper *h = user_data;
    h->child_id = 0;
    h->alive = FALSE;
    g_spawn_close_pid(pid);
    g_clear_handle_id(&h->io_id, g_source_remove);
    h->disposing = TRUE;

    if (!h->ready) {
        /* Так и не ответил на PING. */
        h->ready = TRUE;
        GError *error = NULL;
        set_exit_error(&error, status, h->via_pkexec);
        HelperReadyFunc cb = h->ready_cb;
        gpointer ud = h->ready_ud;
        h->ready_cb = NULL;
        if (cb != NULL)
            cb(NULL, error, ud);
        else
            g_error_free(error);
        helper_free(h);
        return;
    }

    /* Работавший помощник умер. */
    HelperDeadFunc cb = h->dead_cb;
    gpointer ud = h->dead_ud;
    h->dead_cb = NULL;
    if (cb != NULL)
        cb(h, ud);
    helper_free(h);
}

static gboolean on_ready_io(gint fd, GIOCondition cond, gpointer user_data)
{
    Helper *h = user_data;

    gchar tmp[4096];
    ssize_t n = read(fd, tmp, sizeof tmp);
    if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        return G_SOURCE_CONTINUE;
    if (n < 0 || n == 0) {
        /* Помощник закрыл stdout — причина станет известна в on_child_exited. */
        h->eof = TRUE;
        g_clear_handle_id(&h->io_id, g_source_remove);
        return G_SOURCE_REMOVE;
    }
    g_string_append_len(h->buf, tmp, n);

    gchar *nl = strchr(h->buf->str, '\n');
    if (nl == NULL)
        return G_SOURCE_CONTINUE;

    gchar *line = g_strndup(h->buf->str, nl - h->buf->str);
    g_string_erase(h->buf, 0, nl - h->buf->str + 1);
    gboolean ok = g_str_has_prefix(line, "OK");
    h->ready = TRUE;
    g_clear_handle_id(&h->io_id, g_source_remove);

    HelperReadyFunc cb = h->ready_cb;
    gpointer ud = h->ready_ud;
    h->ready_cb = NULL;

    if (ok) {
        g_free(line);
        if (cb != NULL)
            cb(h, NULL, ud);
        return G_SOURCE_REMOVE;
    }

    /* Жив, но отвечает нечто странное — считаем это ошибкой запуска. */
    GError *error = NULL;
    g_set_error(&error, FC_HELPER_ERROR, FC_HELPER_ERR_REPLY,
                _("The helper answered PING with: %s"), line);
    g_free(line);
    if (cb != NULL)
        cb(NULL, error, ud);
    else
        g_error_free(error);
    helper_quit(h);
    return G_SOURCE_REMOVE;
}

void helper_start_async(const gchar *path, gboolean via_pkexec, const gchar *sys_root,
                        const gchar *locale_dir, HelperReadyFunc ready, gpointer user_data)
{
    GPtrArray *argv = g_ptr_array_new();
    /* Полный путь к pkexec: при автозапуске PATH может быть коротким. */
    const gchar *pkexec = g_file_test(PKEXEC_PATH, G_FILE_TEST_IS_EXECUTABLE) ? PKEXEC_PATH : "pkexec";
    g_ptr_array_add(argv, via_pkexec ? (gpointer) pkexec : (gpointer) path);
    if (via_pkexec)
        g_ptr_array_add(argv, (gpointer) path);
    if (sys_root != NULL && *sys_root != '\0') {
        g_ptr_array_add(argv, (gpointer) "--sys-root");
        g_ptr_array_add(argv, (gpointer) sys_root);
    }
    if (locale_dir != NULL && *locale_dir != '\0' && !via_pkexec) {
        g_ptr_array_add(argv, (gpointer) "--locale-dir");
        g_ptr_array_add(argv, (gpointer) locale_dir);
    }
    g_ptr_array_add(argv, NULL);

    Helper *h = g_new0(Helper, 1);
    h->in_fd = h->out_fd = -1;
    h->buf = g_string_new(NULL);
    h->ready_cb = ready;
    h->ready_ud = user_data;
    h->via_pkexec = via_pkexec;

    GError *error = NULL;
    if (!g_spawn_async_with_pipes(NULL, (gchar **) argv->pdata, NULL, G_SPAWN_DO_NOT_REAP_CHILD,
                                  NULL, NULL, &h->pid, &h->in_fd, &h->out_fd, NULL, &error)) {
        g_ptr_array_unref(argv);
        if (ready != NULL)
            ready(NULL, error, user_data);
        else
            g_error_free(error);
        helper_free(h);
        return;
    }
    g_ptr_array_unref(argv);
    h->alive = TRUE;

    if (!write_all(h->in_fd, "PING\n", 5, &error)) {
        /* Помощник увидит EOF на stdin и завершится сам; забираем статус, чтобы не остался зомби. */
        h->alive = FALSE;
        g_child_watch_add(h->pid, reap_child, NULL);
        if (ready != NULL)
            ready(NULL, error, user_data);
        else
            g_error_free(error);
        helper_free(h);
        return;
    }

    h->io_id = g_unix_fd_add(h->out_fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_ready_io, h);
    h->child_id = g_child_watch_add(h->pid, on_child_exited, h);
}

void helper_set_on_dead(Helper *h, HelperDeadFunc dead, gpointer user_data)
{
    if (h == NULL)
        return;
    h->dead_cb = dead;
    h->dead_ud = user_data;
}

/* Отправляет команду и ждёт строку ответа, начинающуюся с OK. */
static gboolean helper_request(Helper *h, const gchar *line, gchar **reply, GError **error)
{
    if (h == NULL || !h->alive || !h->ready) {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_DEAD, "%s", _("the helper is not running"));
        return FALSE;
    }

    GString *req = g_string_new(line);
    g_string_append_c(req, '\n');
    gboolean ok = write_all(h->in_fd, req->str, req->len, error);
    g_string_free(req, TRUE);
    if (!ok)
        return FALSE;

    gchar *rep = NULL;
    if (!read_line(h, REPLY_TIMEOUT_MS, &rep, error))
        return FALSE;

    if (!g_str_has_prefix(rep, "OK")) {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_REPLY, _("helper: %s"),
                    g_str_has_prefix(rep, "ERR ") ? rep + 4 : rep);
        g_free(rep);
        return FALSE;
    }
    if (reply != NULL)
        *reply = rep;
    else
        g_free(rep);
    return TRUE;
}

gboolean helper_add_fan(Helper *h, const gchar *dir, const gchar *fan, gint *min, gint *max, GError **error)
{
    gchar *cmd = g_strdup_printf("ADD %s %s", dir, fan);
    gchar *rep = NULL;
    gboolean ok = helper_request(h, cmd, &rep, error);
    g_free(cmd);
    if (!ok)
        return FALSE;

    gint mn = 0, mx = 0;
    ok = sscanf(rep, "OK %d %d", &mn, &mx) == 2 && mx >= mn;
    if (ok) {
        if (min != NULL)
            *min = mn;
        if (max != NULL)
            *max = mx;
    } else {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_REPLY,
                    _("unexpected reply from the helper: %s"), rep);
    }
    g_free(rep);
    return ok;
}

gboolean helper_set_mode(Helper *h, gboolean manual, GError **error)
{
    return helper_request(h, manual ? "MODE 1" : "MODE 0", NULL, error);
}

gboolean helper_set_fan(Helper *h, const gchar *fan, gint rpm, gint *written, GError **error)
{
    gchar *cmd = g_strdup_printf("SET %s %d", fan, rpm);
    gchar *rep = NULL;
    gboolean ok = helper_request(h, cmd, &rep, error);
    g_free(cmd);
    if (!ok)
        return FALSE;

    gint value = rpm;
    ok = sscanf(rep, "OK %d", &value) == 1;
    if (ok) {
        if (written != NULL)
            *written = value;
    } else {
        g_set_error(error, FC_HELPER_ERROR, FC_HELPER_ERR_REPLY,
                    _("unexpected reply from the helper: %s"), rep);
    }
    g_free(rep);
    return ok;
}

/* Ждёт выхода помощника не дольше QUIT_WAIT_MS. */
static gboolean wait_exit(Helper *h)
{
    for (gint i = 0; i < QUIT_WAIT_MS / 10; i++) {
        gint status;
        pid_t r = waitpid(h->pid, &status, WNOHANG);
        if (r == h->pid || (r < 0 && errno == ECHILD))
            return TRUE;
        g_usleep(10000);
    }
    return FALSE;
}

void helper_quit(Helper *h)
{
    if (h == NULL || h->disposing)
        return;

    if (h->alive) {
        write_all(h->in_fd, "QUIT\n", 5, NULL);
        /* Дождёмся, пока помощник вернёт вентиляторы системе. */
        /* Завис? SIGTERM обрабатывается помощником: он вернёт вентиляторы и выйдёт. */
        if (!wait_exit(h))
            kill(h->pid, SIGTERM);
    }
    helper_free(h);
}

gboolean helper_keep(Helper *h)
{
    if (h == NULL || h->disposing)
        return FALSE;

    gboolean kept = FALSE;
    if (h->alive) {
        gchar *reply = NULL;
        if (write_all(h->in_fd, "KEEP\n", 5, NULL) && read_line(h, REPLY_TIMEOUT_MS, &reply, NULL)) {
            kept = g_str_has_prefix(reply, "OK");
            g_free(reply);
        }
    }

    if (kept) {
        wait_exit(h); /* помощник выходит сам — SIGTERM не нужен */
        helper_free(h);
        return TRUE;
    }

    /* Помощник не подтвердил команду — состояние вентиляторов неизвестно,
     * надёжнее вернуть их системе, как при обычном выходе. */
    helper_quit(h);
    return FALSE;
}
