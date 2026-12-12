#include <sys/types.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <signal.h>
#include <fcntl.h>

#ifdef __sun
# include <sys/stropts.h> 
#endif

#define DEFAULT_SOCK "/tmp/upper_socket_d.shadrin2"
#define MAX_CLIENTS  128

static volatile sig_atomic_t stop = 0;
static int listen_fd = -1;
static int clients[MAX_CLIENTS];
static int nclients = 0;

static void die(const char *m) { perror(m); exit(1); }

static socklen_t make_addr(struct sockaddr_un *a, const char *p)
{
    socklen_t len;
    memset(a, 0, sizeof(*a));
    a->sun_family = AF_UNIX;
    if (strlen(p) >= sizeof(a->sun_path)) {
        fprintf(stderr, "socket path too long: %s\n", p);
        exit(1);
    }
    strcpy(a->sun_path, p);
    len = (socklen_t)(offsetof(struct sockaddr_un, sun_path)
                      + strlen(p) + 1);
#if defined(__APPLE__) || defined(__FreeBSD__) || \
    defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
    a->sun_len = (unsigned char)len;
#endif
    return len;
}


static void write_all(int fd, const unsigned char *b, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, b + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return;                     /* stdout закрыт — не падаем */
        }
        off += (size_t)w;
    }
}

/* ASCII-only toupper: безопасно вызывать из signal handler. */
static unsigned char up(unsigned char c)
{
    return (c >= 'a' && c <= 'z') ? (unsigned char)(c - 'a' + 'A') : c;
}

static int set_async(int fd)
{
    int fl;

    fl = fcntl(fd, F_GETFL);
    if (fl == -1) return -1;
    if (fcntl(fd, F_SETFL, fl | O_NONBLOCK) == -1) return -1;

    if (fcntl(fd, F_SETOWN, (int)getpid()) == -1) return -1;

#ifdef O_ASYNC
    /* BSD / Linux */
    fl = fcntl(fd, F_GETFL);
    if (fl == -1) return -1;
    if (fcntl(fd, F_SETFL, fl | O_ASYNC) == -1) return -1;
#else
    /* Solaris / System V: уведомлять SIGPOLL/SIGIO о появлении данных */
    if (ioctl(fd, I_SETSIG, (int)S_INPUT) == -1) return -1;
#endif
    return 0;
}

/* Дренаж одного клиента. 1 — жив, 0 — удалён (EOF или ошибка). */
static int drain_client(int idx)
{
    unsigned char buf[4096];
    int fd = clients[idx];

    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t j = 0; j < n; j++)
                buf[j] = up(buf[j]);
            write_all(STDOUT_FILENO, buf, (size_t)n);
        } else if (n == 0) {
            close(fd);
            clients[idx] = clients[nclients - 1];
            nclients--;
            return 0;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 1;
            close(fd);
            clients[idx] = clients[nclients - 1];
            nclients--;
            return 0;
        }
    }
}

static void accept_new(void)
{
    for (;;) {
        int cfd = accept(listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            return;                     /* EAGAIN или ошибка */
        }
        if (nclients >= MAX_CLIENTS) { close(cfd); continue; }
        if (set_async(cfd) == -1)    { close(cfd); continue; }
        clients[nclients++] = cfd;
    }
}

static void sigio_handler(int sig)
{
    (void)sig;
    int saved_errno = errno;

    if (listen_fd >= 0)
        accept_new();

    int i = 0;
    while (i < nclients) {
        if (drain_client(i))
            i++;
    }

    errno = saved_errno;
}

static void stop_handler(int s) { (void)s; stop = 1; }

int main(int argc, char **argv)
{
    const char *path = (argc > 1) ? argv[1] : DEFAULT_SOCK;
    struct sockaddr_un addr;
    socklen_t alen;
    struct sigaction sa, st;
    sigset_t block, empty;

    /* 1) Сначала обработчики сигналов — иначе SIGIO убьёт процесс. */
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigio_handler;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGIO, &sa, NULL) == -1) die("sigaction SIGIO");
#ifdef SIGPOLL
# if SIGPOLL != SIGIO
    if (sigaction(SIGPOLL, &sa, NULL) == -1) die("sigaction SIGPOLL");
# endif
#endif

    memset(&st, 0, sizeof(st));
    st.sa_handler = stop_handler;
    sigemptyset(&st.sa_mask);
    sigaction(SIGINT,  &st, NULL);
    sigaction(SIGTERM, &st, NULL);

    /* 2) Сокет, bind, listen. */
    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd == -1) die("socket");

    alen = make_addr(&addr, path);
    unlink(path);                       /* убрать старый файл сокета */
    if (bind(listen_fd, (struct sockaddr *)&addr, alen) == -1) die("bind");
    if (listen(listen_fd, 16) == -1) die("listen");

    /* 3) Включаем SIGIO/SIGPOLL на слушающем сокете. */
    if (set_async(listen_fd) == -1) die("set_async on listener");

    fprintf(stderr, "[server] listening on %s, pid=%d\n", path, (int)getpid());

    /* 4) Основной поток спит в sigsuspend; работа — в обработчике.
     *    Блокируем сигналы, потом sigsuspend атомарно разблокирует их
     *    на время сна. Это устраняет race между «проверить stop» и «уснуть». */
    sigemptyset(&block);
    sigaddset(&block, SIGIO);
#ifdef SIGPOLL
    sigaddset(&block, SIGPOLL);
#endif
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    sigprocmask(SIG_BLOCK, &block, NULL);
    sigemptyset(&empty);

    while (!stop)
        sigsuspend(&empty);

    fprintf(stderr, "\n[server] shutting down\n");
    close(listen_fd);
    for (int i = 0; i < nclients; i++)
        close(clients[i]);
    unlink(path);
    return 0;
}
