/*
 * fancontrol-helper — привилегированный помощник fancontrol-gui.
 *
 * Единственная причина его существования — запись в /sys/class/hwmon требует
 * прав root. Сам графический интерфейс работает от обычного пользователя и
 * общается с помощником по каналу stdin/stdout, который запускать через pkexec.
 *
 * Протокол: одна текстовая команда в stdin — одна строка ответа в stdout.
 *
 *   PING                        -> OK
 *   ADD <каталог> <fanN>        -> OK <min> <max>   запомнить вентилятор
 *   MODE <0|1>                  -> OK               0 — система, 1 — ручной режим
 *   SET <fanN> <обороты>        -> OK <записано>    обороты ограничиваются min..max
 *   QUIT                        -> OK               вернуть управление системе и выйти
 *   KEEP                        -> OK               выйти, НЕ возвращая управление системе
 *
 * Гарантии:
 *   — обороты никогда не записываются за пределами fanN_min..fanN_max;
 *   — при EOF в stdin, QUIT, SIGTERM/SIGINT/SIGHUP все зарегистрированные
 *     вентиляторы возвращаются системе (fanN_manual = 0), даже если GUI аварийно
 *     завершился. Единственное исключение — команда KEEP: после неё вентиляторы
 *     остаются в ручном режиме на последних записанных оборотах.
 *
 * Необязательные аргументы (GUI передаёт их только при запуске без установки,
 * через pkexec — никогда):
 *   --sys-root КАТАЛОГ    корень sysfs вместо /sys (автотесты на поддельном дереве)
 *   --locale-dir КАТАЛОГ  каталог с переводами сообщений; от root игнорируется
 *
 * Сборка: см. Makefile в корне проекта (цель build/fancontrol-helper).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* getline */
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libintl.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Сообщения переводятся тем же каталогом, что и интерфейс (po/ru.po). */
#define PACKAGE "fancontrol-gui"
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif
#define _(String) gettext(String)

#define MAX_FANS 64
#define MAX_FAN_NAME 16

typedef struct {
    char dir[PATH_MAX];   /* каталог с атрибутами, всегда начинается с /sys/ */
    char name[MAX_FAN_NAME];
    long min, max;
    int  manual;
} Fan;

static Fan fans[MAX_FANS];
static int n_fans = 0;

/* Корень sysfs. Переопределяется только опцией --sys-root (для автотестов
 * на поддельном дереве каталогов); GUI эту опцию через pkexec не передаёт. */
static const char *sys_root = "/sys";

static volatile sig_atomic_t stop_requested = 0;
/* Получена команда KEEP: выйти, не возвращая вентиляторы системе. */
static volatile sig_atomic_t keep_fans = 0;

static void on_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

/*
 * Превращает каталог в путь внутри sysfs. Допустимы два вида каталога:
 *   /sys/a/b                  -> <sys_root>/a/b
 *   <sys_root>/a/b            -> <sys_root>/a/b   (когда sys_root != /sys)
 * Всё остальное отвергается (возвращает 0).
 */
static int dir_path(char *buf, size_t size, const char *dir)
{
    size_t root_len = strlen(sys_root);
    const char *relative;

    if (strncmp(dir, sys_root, root_len) == 0 && dir[root_len] == '/')
        relative = dir + root_len;
    else if (strncmp(dir, "/sys/", 5) == 0)
        relative = dir + 4;
    else
        return 0;

    int n = snprintf(buf, size, "%s%s", sys_root, relative);
    return n >= 0 && (size_t)n < size;
}

/* /sys/a/b + fan1 + output -> <sys_root>/a/b/fan1_output */
static int attr_path(char *buf, size_t size, const char *dir, const char *name, const char *suffix)
{
    char base[PATH_MAX];
    if (!dir_path(base, sizeof base, dir))
        return 0;
    int n = snprintf(buf, size, "%s/%s_%s", base, name, suffix);
    return n >= 0 && (size_t)n < size;
}

static int read_attr_long(const char *dir, const char *name, const char *suffix, long *out)
{
    char path[PATH_MAX], buf[64];
    if (!attr_path(path, sizeof path, dir, name, suffix))
        return -1;

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = '\0';

    char *end;
    errno = 0;
    long v = strtol(buf, &end, 10);
    if (errno != 0 || end == buf)
        return -1;
    *out = v;
    return 0;
}

static int attr_exists(const char *dir, const char *name, const char *suffix)
{
    char path[PATH_MAX];
    if (!attr_path(path, sizeof path, dir, name, suffix))
        return 0;
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int write_attr(const char *dir, const char *name, const char *suffix, const char *value)
{
    char path[PATH_MAX];
    if (!attr_path(path, sizeof path, dir, name, suffix))
        return -1;

    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t left = strlen(value);
    while (left > 0) {
        ssize_t n = write(fd, value, left);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        value += n;
        left -= (size_t)n;
    }
    return close(fd);
}

static int valid_dir(const char *dir)
{
    size_t len = strlen(dir);
    if (len < 5 || len >= PATH_MAX - 64 || strstr(dir, "..") != NULL)
        return 0;

    char path[PATH_MAX];
    if (!dir_path(path, sizeof path, dir))
        return 0;
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int valid_fan_name(const char *name)
{
    if (strncmp(name, "fan", 3) != 0 || name[3] == '\0' || strlen(name) >= MAX_FAN_NAME)
        return 0;
    for (const char *p = name + 3; *p; p++)
        if (!isdigit((unsigned char)*p))
            return 0;
    return 1;
}

static Fan *find_fan(const char *dir, const char *name)
{
    for (int i = 0; i < n_fans; i++)
        if (strcmp(fans[i].name, name) == 0 && strcmp(fans[i].dir, dir) == 0)
            return &fans[i];
    return NULL;
}

/* Актуальные пределы из sysfs; если вдруг не читаются — запомненные при ADD. */
static void fan_limits(const Fan *f, long *min, long *max)
{
    long mn = 0, mx = 0;
    if (read_attr_long(f->dir, f->name, "min", &mn) != 0 ||
        read_attr_long(f->dir, f->name, "max", &mx) != 0 || mx < mn) {
        mn = f->min;
        mx = f->max;
    }
    *min = mn;
    *max = mx;
}

/* Ищет вентилятор по имени. Если с таким именем зарегистрировано несколько
 * (разные устройства) — команда неоднозначна, возвращаем NULL. */
static Fan *find_fan_by_name(const char *name)
{
    Fan *found = NULL;
    for (int i = 0; i < n_fans; i++) {
        if (strcmp(fans[i].name, name) == 0) {
            if (found != NULL)
                return NULL;
            found = &fans[i];
        }
    }
    return found;
}

static void restore_auto(void)
{
    for (int i = 0; i < n_fans; i++) {
        write_attr(fans[i].dir, fans[i].name, "manual", "0");
        fans[i].manual = 0;
    }
}

static void handle_line(char *line)
{
    char *save = NULL;
    char *cmd = strtok_r(line, " \t\r\n", &save);
    if (cmd == NULL)
        return;

    if (strcmp(cmd, "PING") == 0) {
        puts("OK");
        return;
    }

    if (strcmp(cmd, "ADD") == 0) {
        char *dir = strtok_r(NULL, " \t\r\n", &save);
        char *name = strtok_r(NULL, " \t\r\n", &save);
        if (dir == NULL || name == NULL) {
            puts(_("ERR ADD requires two arguments: directory and fan name"));
            return;
        }
        if (!valid_dir(dir)) {
            puts(_("ERR invalid directory"));
            return;
        }
        if (!valid_fan_name(name)) {
            puts(_("ERR invalid fan name"));
            return;
        }
        if (find_fan(dir, name) != NULL) {
            puts(_("ERR fan already added"));
            return;
        }
        if (n_fans >= MAX_FANS) {
            puts(_("ERR too many fans"));
            return;
        }
        long min = 0, max = 0;
        if (read_attr_long(dir, name, "min", &min) != 0 || read_attr_long(dir, name, "max", &max) != 0 || max < min) {
            puts(_("ERR cannot read fanN_min/fanN_max"));
            return;
        }
        if (!attr_exists(dir, name, "manual") || !attr_exists(dir, name, "output")) {
            puts(_("ERR no fanN_manual or fanN_output"));
            return;
        }
        Fan *f = &fans[n_fans++];
        snprintf(f->dir, sizeof f->dir, "%s", dir);
        snprintf(f->name, sizeof f->name, "%s", name);
        f->min = min;
        f->max = max;
        f->manual = 0;
        printf("OK %ld %ld\n", min, max);
        return;
    }

    if (strcmp(cmd, "MODE") == 0) {
        char *v = strtok_r(NULL, " \t\r\n", &save);
        if (v == NULL || (strcmp(v, "0") != 0 && strcmp(v, "1") != 0)) {
            puts(_("ERR MODE requires 0 or 1"));
            return;
        }
        int manual = (*v == '1');
        int failed = 0;
        for (int i = 0; i < n_fans; i++) {
            if (write_attr(fans[i].dir, fans[i].name, "manual", manual ? "1" : "0") != 0)
                failed++;
            else
                fans[i].manual = manual;
        }
        puts(failed ? _("ERR could not write fanN_manual") : "OK");
        return;
    }

    if (strcmp(cmd, "SET") == 0) {
        char *name = strtok_r(NULL, " \t\r\n", &save);
        char *value = strtok_r(NULL, " \t\r\n", &save);
        if (name == NULL || value == NULL) {
            puts(_("ERR SET requires a fan name and a speed"));
            return;
        }
        Fan *f = find_fan_by_name(name);
        if (f == NULL) {
            puts(_("ERR fan not added (or the name is ambiguous)"));
            return;
        }
        char *end;
        errno = 0;
        long rpm = strtol(value, &end, 10);
        if (errno != 0 || end == value || *end != '\0') {
            puts(_("ERR invalid speed value"));
            return;
        }

        long min, max;
        fan_limits(f, &min, &max);
        if (rpm < min)
            rpm = min;
        if (rpm > max)
            rpm = max;

        /* Обороты имеют смысл только в ручном режиме. Режим мог сброситься
         * (другая программа, выход из сна), поэтому сверяемся с sysfs, а не с
         * собственной памятью. */
        long manual = 0;
        if (read_attr_long(f->dir, f->name, "manual", &manual) != 0 || manual != 1) {
            if (write_attr(f->dir, f->name, "manual", "1") != 0) {
                puts(_("ERR could not enable manual mode"));
                return;
            }
        }
        f->manual = 1;
        char buf[32];
        snprintf(buf, sizeof buf, "%ld", rpm);
        if (write_attr(f->dir, f->name, "output", buf) != 0) {
            puts(_("ERR could not write fanN_output"));
            return;
        }
        printf("OK %ld\n", rpm);
        return;
    }

    if (strcmp(cmd, "QUIT") == 0) {
        puts("OK");
        stop_requested = 1;
        return;
    }

    if (strcmp(cmd, "KEEP") == 0) {
        /* Выйти, оставив всё как есть: вентиляторы остаются в ручном режиме на
         * последних записанных оборотах. restore_auto() при выходе не делается. */
        puts("OK");
        keep_fans = 1;
        stop_requested = 1;
        return;
    }

    printf(_("ERR unknown command %s\n"), cmd);
}

int main(int argc, char **argv)
{
    /* Язык сообщений — как у пользователя, запустившего программу. */
    setlocale(LC_ALL, "");
    bindtextdomain(PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(PACKAGE, "UTF-8");
    textdomain(PACKAGE);

    const char *locale_dir = LOCALEDIR;
    for (int i = 1; i < argc; i++) {
        if (i + 1 < argc && strcmp(argv[i], "--sys-root") == 0) {
            sys_root = argv[++i];
        } else if (i + 1 < argc && strcmp(argv[i], "--locale-dir") == 0) {
            i++;
            /* Каталог переводов — это файлы, которые пользователь может
             * подменить; от root их не читаем. */
            if (geteuid() != 0)
                locale_dir = argv[i];
        } else {
            /* Сообщение о неправильном аргументе — уже с тем каталогом
             * переводов, который успели прочитать. */
            bindtextdomain(PACKAGE, locale_dir);
            fprintf(stderr, _("usage: %s [--sys-root DIR] [--locale-dir DIR]\n"), argv[0]);
            return 2;
        }
    }
    bindtextdomain(PACKAGE, locale_dir);

    /* Отвечаем сразу после каждой команды. */
    setvbuf(stdout, NULL, _IOLBF, 0);

    /* Без SA_RESTART: сигнал прерывает блокированное чтение stdin. */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    /* Если GUI исчез, пока мы писали ответ, SIGPIPE не должен помешать
     * вернуть вентиляторы системе. */
    signal(SIGPIPE, SIG_IGN);

    char *line = NULL;
    size_t cap = 0;
    for (;;) {
        if (stop_requested)
            break;
        errno = 0;
        if (getline(&line, &cap, stdin) < 0) {
            if (errno == EINTR)
                continue; /* сигнал — проверим stop_requested в начале цикла */
            break;        /* EOF: GUI завершился */
        }
        handle_line(line);
        fflush(stdout);
    }
    free(line);

    if (!keep_fans)
        restore_auto();
    return 0;
}
