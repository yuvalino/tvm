/*
 * startd: an optional init for the VM, in the manner of init or launchd.
 * TVM does not need it: any program can be the init task. Run as the init
 * task, startd starts and stops services on request, read from its stdin
 * (one end of a socketpair, say).
 *
 * Protocol: one request per line and one reply line per request, at most
 * STARTD_LINE_MAX bytes each. Fields are separated by single spaces; inside
 * a field `\\` is a backslash, `\s` a space and `\n` a newline.
 *
 *   svc-add <name> <path>              0             | EEXIST
 *   svc-start <name> [arg...]          0 <pid>       | ENOENT, EALREADY, <errno>
 *   svc-stop <name> [timeout_ms]       0 <status>    | ENOENT, ESRCH
 *   svc-status <name>                  0 running <pid> | 0 stopped [<status>]
 *                                                    | ENOENT
 *   anything else                      EINVAL
 *
 * A reply is `<retcode> [text]`: 0 and the result on success, otherwise the
 * errno number and an optional text. <status> is `exit N` or `signal N`.
 *
 * svc-start runs <path> with argv `<path> [arg...]`, in a session of its own,
 * stdin /dev/null and startd's stdout/stderr. svc-stop sends SIGTERM to the
 * service's process group, SIGKILL once timeout_ms (default 3000) has passed,
 * and replies once the service has been reaped.
 *
 * Unlike init, startd reaps its services only: TVM does not reparent
 * orphans to the init task. A service that exits by itself is reaped on the
 * next request or within a second, and is not restarted. startd itself
 * never exits: the init task's exit ends the process. EOF on the channel
 * only stops the reading.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STARTD_LINE_MAX 4096
#define STARTD_MAX_ARGS 128
#define STARTD_STOP_TIMEOUT_MS 3000

struct service {
    struct service *next;
    char *name;
    char *path;
    pid_t pid;      // 0 when stopped
    int status;     // the last wait status, valid when has_status
    int has_status;
};

static struct service *services;
static int ctl_fd = -1;

static void logmsg(const char *fmt, ...)
{
    char buf[STARTD_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((size_t)n > sizeof(buf) - 2)
        n = sizeof(buf) - 2;
    buf[n++] = '\n';
    fputs("startd: ", stderr);
    fwrite(buf, 1, n, stderr);
    fflush(stderr);
}

static void write_all(int fd, const char *buf, size_t len)
{
    while (len) {
        ssize_t n = write(fd, buf, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return; // the requester is gone; nothing to tell
        }
        buf += n;
        len -= n;
    }
}

static void reply(int code, const char *fmt, ...)
{
    char buf[STARTD_LINE_MAX];
    int n = snprintf(buf, sizeof(buf), "%d", code);
    if (fmt) {
        buf[n++] = ' ';
        va_list ap;
        va_start(ap, fmt);
        size_t room = sizeof(buf) - n - 1; // one byte kept for the newline
        int m = vsnprintf(buf + n, room, fmt, ap);
        va_end(ap);
        if (m > 0)
            n += (size_t)m < room ? (size_t)m : room - 1;
    }
    // a reply is one line, whatever strerror() said
    for (int i = 0; i < n; i++)
        if (buf[i] == '\n')
            buf[i] = ' ';
    buf[n++] = '\n';
    write_all(ctl_fd, buf, n);
}

static void reply_err(int code, const char *text)
{
    reply(code, text ? "%s" : NULL, text);
}

static const char *status_text(int status, char *buf, size_t len)
{
    if (WIFSIGNALED(status))
        snprintf(buf, len, "signal %d", WTERMSIG(status));
    else
        snprintf(buf, len, "exit %d", WEXITSTATUS(status));
    return buf;
}

static struct service *find(const char *name)
{
    for (struct service *s = services; s; s = s->next)
        if (strcmp(s->name, name) == 0)
            return s;
    return NULL;
}

static void reaped(struct service *s, int status)
{
    char st[32];
    logmsg("%s (pid %d) %s", s->name, (int)s->pid, status_text(status, st, sizeof(st)));
    s->pid = 0;
    s->status = status;
    s->has_status = 1;
}

// Services that exited by themselves. Only services: no orphan reaping.
static void reap_services(void)
{
    for (struct service *s = services; s; s = s->next) {
        if (!s->pid)
            continue;
        int status;
        pid_t r = waitpid(s->pid, &status, WNOHANG);
        if (r == s->pid)
            reaped(s, status);
        else if (r < 0 && errno == ECHILD)
            s->pid = 0, s->has_status = 0;
    }
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Stops a running service: SIGTERM to its process group, SIGKILL after
// timeout_ms, and returns once it has been reaped.
static void stop_service(struct service *s, long timeout_ms)
{
    pid_t pid = s->pid;
    int status;
    logmsg("stopping %s (pid %d)", s->name, (int)pid);
    if (kill(-pid, SIGTERM) != 0)
        kill(pid, SIGTERM);

    long long deadline = now_ms() + timeout_ms;
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            reaped(s, status);
            return;
        }
        if (r < 0 && errno != EINTR) {
            s->pid = 0;
            s->has_status = 0;
            return;
        }
        if (now_ms() >= deadline)
            break;
        usleep(10 * 1000);
    }

    logmsg("%s (pid %d) did not stop in %ld ms, killing", s->name, (int)pid, timeout_ms);
    if (kill(-pid, SIGKILL) != 0)
        kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            s->pid = 0;
            s->has_status = 0;
            return;
        }
    }
    reaped(s, status);
}

// Forks and execs the service with argv. Returns 0, or an errno (the
// exec's own errno comes back through a CLOEXEC pipe).
static int start_service(struct service *s, char **argv)
{
    int p[2];
    if (pipe(p) != 0)
        return errno;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        close(p[0]);
        close(p[1]);
        return e;
    }
    if (pid == 0) {
        close(p[0]);
        setsid();
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0 && null != STDIN_FILENO) {
            dup2(null, STDIN_FILENO);
            close(null);
        }
        signal(SIGPIPE, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        execv(s->path, argv);
        int e = errno;
        write_all(p[1], (const char *)&e, sizeof(e));
        _exit(127);
    }

    close(p[1]);
    int e = 0;
    ssize_t n;
    while ((n = read(p[0], &e, sizeof(e))) < 0 && errno == EINTR)
        ;
    close(p[0]);
    if (n == (ssize_t)sizeof(e)) {
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
            ;
        return e ? e : ENOEXEC;
    }
    s->pid = pid;
    s->has_status = 0;
    logmsg("started %s (pid %d)", s->name, (int)pid);
    return 0;
}

static void cmd_add(int argc, char **argv)
{
    if (argc != 3)
        return reply_err(EINVAL, "usage: svc-add <name> <path>");
    if (find(argv[1]))
        return reply_err(EEXIST, "service exists");
    struct service *s = calloc(1, sizeof(*s));
    if (!s || !(s->name = strdup(argv[1])) || !(s->path = strdup(argv[2]))) {
        if (s) {
            free(s->name);
            free(s);
        }
        return reply_err(ENOMEM, NULL);
    }
    s->next = services;
    services = s;
    logmsg("added %s: %s", s->name, s->path);
    reply(0, NULL);
}

static void cmd_start(int argc, char **argv)
{
    if (argc < 2)
        return reply_err(EINVAL, "usage: svc-start <name> [arg...]");
    struct service *s = find(argv[1]);
    if (!s)
        return reply_err(ENOENT, "no such service");
    if (s->pid)
        return reply(EALREADY, "running %d", (int)s->pid);

    // the service's argv: its path (multi-call programs go by their
    // argv[0]), then the request's arguments
    char *svc_argv[STARTD_MAX_ARGS + 1];
    svc_argv[0] = s->path;
    for (int i = 2; i < argc; i++)
        svc_argv[i - 1] = argv[i];
    svc_argv[argc - 1] = NULL;

    int e = start_service(s, svc_argv);
    if (e)
        return reply_err(e, strerror(e));
    reply(0, "%d", (int)s->pid);
}

static void cmd_stop(int argc, char **argv)
{
    if (argc != 2 && argc != 3)
        return reply_err(EINVAL, "usage: svc-stop <name> [timeout_ms]");
    long timeout_ms = STARTD_STOP_TIMEOUT_MS;
    if (argc == 3) {
        char *end;
        errno = 0;
        timeout_ms = strtol(argv[2], &end, 10);
        if (errno || *end || end == argv[2] || timeout_ms < 0)
            return reply_err(EINVAL, "bad timeout");
    }
    struct service *s = find(argv[1]);
    if (!s)
        return reply_err(ENOENT, "no such service");
    if (!s->pid)
        return reply_err(ESRCH, "not running");
    stop_service(s, timeout_ms);
    char st[32];
    if (s->has_status)
        reply(0, "%s", status_text(s->status, st, sizeof(st)));
    else
        reply(0, NULL);
}

static void cmd_status(int argc, char **argv)
{
    if (argc != 2)
        return reply_err(EINVAL, "usage: svc-status <name>");
    struct service *s = find(argv[1]);
    if (!s)
        return reply_err(ENOENT, "no such service");
    char st[32];
    if (s->pid)
        reply(0, "running %d", (int)s->pid);
    else if (s->has_status)
        reply(0, "stopped %s", status_text(s->status, st, sizeof(st)));
    else
        reply(0, "stopped");
}

// Splits a line into fields in place, undoing the escapes. Returns the
// field count, or -1 for a bad escape or too many fields.
static int split(char *line, char **f, int max)
{
    int nf = 0;
    char *r = line, *w = line;
    while (*r) {
        if (nf == max)
            return -1;
        f[nf++] = w;
        while (*r && *r != ' ') {
            if (*r == '\\') {
                r++;
                switch (*r) {
                case '\\': *w++ = '\\'; break;
                case 's':  *w++ = ' ';  break;
                case 'n':  *w++ = '\n'; break;
                default:   return -1;
                }
                r++;
            } else {
                *w++ = *r++;
            }
        }
        if (*r == ' ')
            r++;
        *w++ = '\0';
    }
    return nf;
}

static void handle(char *line)
{
    char *argv[STARTD_MAX_ARGS + 2];
    int argc = split(line, argv, STARTD_MAX_ARGS + 1);
    if (argc < 0)
        return reply_err(EINVAL, "bad request");
    if (argc == 0)
        return reply_err(EINVAL, "empty request");

    reap_services();
    if (strcmp(argv[0], "svc-add") == 0)
        cmd_add(argc, argv);
    else if (strcmp(argv[0], "svc-start") == 0)
        cmd_start(argc, argv);
    else if (strcmp(argv[0], "svc-stop") == 0)
        cmd_stop(argc, argv);
    else if (strcmp(argv[0], "svc-status") == 0)
        cmd_status(argc, argv);
    else
        reply_err(EINVAL, "unknown request");
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);

    // The channel arrives as stdin. Move it out of the way of the services
    // (close-on-exec), and give stdin /dev/null.
    ctl_fd = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
    if (ctl_fd < 0) {
        logmsg("no channel on stdin: %s", strerror(errno));
        for (;;)
            pause();
    }
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0) {
        dup2(null, STDIN_FILENO);
        if (null != STDIN_FILENO)
            close(null);
    }
    logmsg("ready");

    static char buf[STARTD_LINE_MAX + 1];
    size_t len = 0;
    int discarding = 0; // inside an over-long line
    for (;;) {
        struct pollfd pfd = { .fd = ctl_fd, .events = POLLIN };
        int r = poll(&pfd, 1, 1000);
        if (r < 0 && errno != EINTR) {
            logmsg("poll: %s", strerror(errno));
            sleep(1);
        }
        reap_services();
        if (r <= 0)
            continue;

        ssize_t n = read(ctl_fd, buf + len, STARTD_LINE_MAX - len);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            logmsg("read: %s", strerror(errno));
            n = 0;
        }
        if (n == 0) {
            // The requester is gone (or never was there): stop reading but
            // stay, as the init task's exit would end the process.
            logmsg("channel closed");
            close(ctl_fd);
            for (;;) {
                sleep(1);
                reap_services();
            }
        }
        len += n;

        char *start = buf, *nl;
        while ((nl = memchr(start, '\n', buf + len - start))) {
            *nl = '\0';
            if (discarding)
                discarding = 0;
            else
                handle(start);
            start = nl + 1;
        }
        len -= start - buf;
        memmove(buf, start, len);
        if (len == STARTD_LINE_MAX) {
            if (!discarding)
                reply_err(EINVAL, "request too long");
            discarding = 1;
            len = 0;
        }
    }
}
