#include <sys/types.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <stddef.h>
#include <fcntl.h>

#define DEFAULT_SOCK "/tmp/upper_socket_d.shadrin2"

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
            if (errno == EPIPE) exit(0);    /* сервер закрылся */
            die("write socket");
        }
        off += (size_t)w;
    }
}

int main(int argc, char **argv)
{
    const char *path = DEFAULT_SOCK;
    const char *file;
    int ffd, sfd;
    struct sockaddr_un addr;
    socklen_t alen;
    unsigned char buf[4096];
    ssize_t n;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <file> [socket_path]\n", argv[0]);
        return 1;
    }
    file = argv[1];
    if (argc > 2)
        path = argv[2];

    /* Если сервер закроется первым — не падать от SIGPIPE */
    signal(SIGPIPE, SIG_IGN);

    ffd = open(file, O_RDONLY);
    if (ffd == -1)
        die(file);

    sfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sfd == -1)
        die("socket");

    alen = make_addr(&addr, path);
    if (connect(sfd, (struct sockaddr *)&addr, alen) == -1)
        die("connect");

    /* Читаем файл блоками и отправляем серверу */
    for (;;) {
        n = read(ffd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            die("read file");
        }
        if (n == 0)
            break;                          /* EOF — файл закончился */
        write_all(sfd, buf, (size_t)n);
    }

    close(ffd);
    close(sfd);                             /* разрываем соединение */
    return 0;
}
