#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define DEFAULT_SOCK "/tmp/upper_socket_d.shadrin2"
#define MAX_CLIENTS 128

static volatile sig_atomic_t stop = 0;
static void on_signal(int s) {
  (void)s;
  stop = 1;
}

static void die(const char *m) {
  perror(m);
  exit(1);
}

static socklen_t make_addr(struct sockaddr_un *a, const char *p) {
  memset(a, 0, sizeof(*a));
  a->sun_family = AF_UNIX;
  if (strlen(p) >= sizeof(a->sun_path)) {
    fprintf(stderr, "socket path too long: %s\n", p);
    exit(1);
  }
  strcpy(a->sun_path, p);
  return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(p) + 1);
}

static void write_all(int fd, const unsigned char *b, size_t n) {
  size_t off = 0;
  while (off < n) {
    ssize_t w = write(fd, b + off, n - off);
    if (w < 0) {
      if (errno == EINTR)
        continue;
      return; /* stdout закрыт — не падаем */
    }
    off += (size_t)w;
  }
}

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : DEFAULT_SOCK;
  struct sockaddr_un addr;
  socklen_t alen;
  int sfd;
  struct pollfd fds[MAX_CLIENTS + 1];
  int nfds = 1; /* fds[0] — слушающий сокет */
  unsigned char buf[4096];

  struct sigaction sa = {0};
  sa.sa_handler = on_signal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);

  sfd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (sfd == -1)
    die("socket");

  alen = make_addr(&addr, path);
  unlink(path); /* убрать старый файл сокета */
  if (bind(sfd, (struct sockaddr *)&addr, alen) == -1)
    die("bind");
  if (listen(sfd, 16) == -1)
    die("listen");

  fprintf(stderr, "[server] listening on %s, pid=%d\n", path, getpid());

  fds[0].fd = sfd;
  fds[0].events = POLLIN;

  while (!stop) {
    int r = poll(fds, (nfds_t)nfds, -1);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      die("poll");
    }

    /* Новый клиент */
    if (fds[0].revents & POLLIN) {
      int cfd = accept(sfd, NULL, NULL);
      if (cfd >= 0) {
        if (nfds < MAX_CLIENTS + 1) {
          fds[nfds].fd = cfd;
          fds[nfds].events = POLLIN;
          fds[nfds].revents = 0;
          nfds++;
        } else {
          close(cfd); /* переполнение — отказываем */
        }
      }
    }

    /* Данные от клиентов (i=0 — слушающий, пропускаем) */
    for (int i = 1; i < nfds; i++) {
      if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
        continue;

      ssize_t n = read(fds[i].fd, buf, sizeof(buf));
      if (n > 0) {
        for (ssize_t j = 0; j < n; j++)
          buf[j] = (unsigned char)toupper(buf[j]);
        write_all(STDOUT_FILENO, buf, (size_t)n);
      } else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
        /* Клиент закрыл соединение или ошибка — убираем из poll */
        close(fds[i].fd);
        fds[i] = fds[nfds - 1]; /* переставить последний на место i */
        nfds--;
        i--; /* перепроверить эту же позицию */
      }
    }
  }

  fprintf(stderr, "\n[server] shutting down\n");
  for (int i = 0; i < nfds; i++)
    close(fds[i].fd);
  unlink(path);
  return 0;
}
