#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(int argc, char *argv[])
{
  int p2c[2];  // 管道：父进程 → 子进程
  int c2p[2];  // 管道：子进程 → 父进程
  char buf[1];
  int pid;

  pipe(p2c);
  pipe(c2p);

  if (fork() == 0) {
    // 子进程
    close(p2c[1]);  // 关闭父→子管道的写端
    close(c2p[0]);  // 关闭子→父管道的读端

    read(p2c[0], buf, 1);
    pid = getpid();
    printf("%d: received ping\n", pid);

    write(c2p[1], buf, 1);

    close(p2c[0]);
    close(c2p[1]);
    exit(0);
  } else {
    // 父进程
    close(p2c[0]);  // 关闭父→子管道的读端
    close(c2p[1]);  // 关闭子→父管道的写端

    buf[0] = 'a';
    write(p2c[1], buf, 1);

    read(c2p[0], buf, 1);
    pid = getpid();
    printf("%d: received pong\n", pid);

    close(p2c[1]);
    close(c2p[0]);
    exit(0);
  }
}
