#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"

#define MAXLINE 1024

int
main(int argc, char *argv[])
{
  char *cmd;
  char *args[MAXARG];
  char buf[MAXLINE];
  int i, n;

  if(argc < 2){
    fprintf(2, "Usage: xargs <command> [args...]\n");
    exit(0);
  }

  // 命令名
  cmd = argv[1];

  // 构建固定参数部分（从 argv[1] 开始）
  for(i = 1; i < argc && i < MAXARG - 1; i++){
    args[i - 1] = argv[i];
  }
  int fixed_args = i - 1;  // 固定参数个数

  // 逐行读取标准输入
  while(1){
    // 读取一行
    n = 0;
    while(n < MAXLINE - 1){
      if(read(0, &buf[n], 1) != 1){
        // EOF
        if(n == 0)
          exit(0);
        break;
      }
      if(buf[n] == '\n')
        break;
      n++;
    }
    buf[n] = 0;  // 字符串结束

    // 构建 argv 数组
    args[fixed_args] = buf;
    args[fixed_args + 1] = 0;

    if(fork() == 0){
      // 子进程执行命令
      exec(cmd, args);
      fprintf(2, "xargs: exec %s failed\n", cmd);
      exit(0);
    } else {
      wait(0);
    }
  }
}
