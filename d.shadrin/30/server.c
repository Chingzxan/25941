#include <ctype.h>
#include <errno.h>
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

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : DEFAULT_SOCK;
  struct sockaddr_un addr;
  socklen_t addrlen;
  int sfd, cfd;
  unsigned char buf[4096];
  ssize_t n;

  sfd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (sfd == -1)
    die("socket");

  addrlen = make_addr(&addr, path);

  /* Удаляем старый файл сокета, если он остался от предыдущего запуска */
  unlink(path);

  if (bind(sfd, (struct sockaddr *)&addr, addrlen) == -1)
    die("bind");

  if (listen(sfd, 1) == -1)
    die("listen");

  fprintf(stderr, "[server] listening on %s\n", path);

  cfd = accept(sfd, NULL, NULL);
  if (cfd == -1)
    die("accept");

  /*
   * Больше клиентов не принимаем: закрываем слушающий сокет
   * и удаляем имя из файловой системы.
   */
  close(sfd);
  unlink(path);

  /* Читаем данные от клиента, преобразуем и пишем в stdout */
  for (;;) {
    n = read(cfd, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR)
        continue;
      die("read");
    }
    if (n == 0)
      break; /* клиент закрыл соединение */

    for (ssize_t i = 0; i < n; i++)
      buf[i] = (unsigned char)toupper(buf[i]);

    ssize_t off = 0;
    while (off < n) {
      ssize_t w = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
      if (w < 0) {
        if (errno == EINTR)
          continue;
        die("write stdout");
      }
      off += w;
    }
  }

  close(cfd);
  return 0;
}
