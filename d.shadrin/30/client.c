#include <errno.h>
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

static void die(const char *msg) {
  perror(msg);
  exit(1);
}

static socklen_t make_addr(struct sockaddr_un *addr, const char *path) {
  memset(addr, 0, sizeof(*addr));
  addr->sun_family = AF_UNIX;
  if (strlen(path) >= sizeof(addr->sun_path)) {
    fprintf(stderr, "socket path too long: %s\n", path);
    exit(1);
  }
  strcpy(addr->sun_path, path);
  return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(path) + 1);
}

static void write_all(int fd, const unsigned char *buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t w = write(fd, buf + off, len - off);
    if (w < 0) {
      if (errno == EINTR)
        continue;
      if (errno == EPIPE)
        exit(0); /* сервер закрылся */
      die("write socket");
    }
    off += (size_t)w;
  }
}

enum esc_state { ST_NORMAL, ST_ESC, ST_CSI };

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : DEFAULT_SOCK;
  struct sockaddr_un addr;
  socklen_t addrlen;
  int sfd;
  unsigned char buf[4096];
  unsigned char out[4096];
  size_t olen = 0;
  enum esc_state st = ST_NORMAL;
  ssize_t n;

  /* Если сервер закроется первым — не падать от SIGPIPE */
  signal(SIGPIPE, SIG_IGN);

  sfd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (sfd == -1)
    die("socket");

  addrlen = make_addr(&addr, path);

  if (connect(sfd, (struct sockaddr *)&addr, addrlen) == -1)
    die("connect");

  for (;;) {
    n = read(STDIN_FILENO, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR)
        continue;
      die("read stdin");
    }
    if (n == 0)
      break; /* EOF на stdin → закрываем соединение */

    for (ssize_t i = 0; i < n; i++) {
      unsigned char ch = buf[i];

      switch (st) {
      case ST_NORMAL:
        if (ch == 0x1B) {
          st = ST_ESC; /* начало управляющей послед. */
        } else {
          if (olen == sizeof(out)) {
            write_all(sfd, out, olen);
            olen = 0;
          }
          out[olen++] = ch;
        }
        break;

      case ST_ESC:
        if (ch == '[' || ch == 'O')
          st = ST_CSI; /* CSI (ESC [) или SS3 (ESC O) */
        else if (ch >= 0x40 && ch <= 0x7E)
          st = ST_NORMAL; /* ESC + одиночный финальный */
        else
          st = ST_NORMAL; /* ESC + мусор — выбрасываем */
        break;

      case ST_CSI:
        /* Финальный байт CSI/SS3 — 0x40..0x7E. Остальные — параметры. */
        if (ch >= 0x40 && ch <= 0x7E)
          st = ST_NORMAL;
        break;
      }
    }

    if (olen > 0) {
      write_all(sfd, out, olen);
      olen = 0;
    }
  }

  close(sfd);
  return 0;
}
