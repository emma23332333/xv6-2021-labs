#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void
primes(int *left_pipe)
{
  int prime;
  int buf;
  int right_pipe[2];

  // 读取第一个数字，即当前进程的素数
  if (read(left_pipe[0], &prime, sizeof(prime)) == 0) {
    // 没有数字了，退出
    close(left_pipe[0]);
    exit(0);
  }

  printf("prime %d\n", prime);

  // 创建右管道
  pipe(right_pipe);

  if (fork() == 0) {
    // 子进程：关闭右管道的写端，继续处理后续数字
    close(right_pipe[1]);
    close(left_pipe[0]);
    primes(right_pipe);
  } else {
    // 父进程：关闭右管道的读端
    close(right_pipe[0]);

    // 从左管道读取剩余数字，过滤掉能被当前素数整除的
    while (read(left_pipe[0], &buf, sizeof(buf)) > 0) {
      if (buf % prime != 0) {
        write(right_pipe[1], &buf, sizeof(buf));
      }
    }

    // 关闭管道并等待子进程
    close(left_pipe[0]);
    close(right_pipe[1]);
    wait(0);
    exit(0);
  }
}

int
main(int argc, char *argv[])
{
  int input_pipe[2];
  int i;

  // 创建初始管道
  pipe(input_pipe);

  if (fork() == 0) {
    // 子进程：关闭写端，运行 primes 处理
    close(input_pipe[1]);
    primes(input_pipe);
  } else {
    // 父进程：关闭读端，生成 2~35 的数字
    close(input_pipe[0]);

    for (i = 2; i <= 35; i++) {
      write(input_pipe[1], &i, sizeof(i));
    }

    close(input_pipe[1]);
    wait(0);
    exit(0);
  }
  return 0;
}
