#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/syscall.h"
#include "user/user.h"

// 任务一：trace 系统调用过程跟踪自测。
// 子进程设置跟踪掩码后，内核会打印形如
//   "4: syscall getpid -> 4"
// 的跟踪行；孙进程通过 fork 继承同一掩码。
int
main(void)
{
  printf("tracetest starting\n");

  int pid = fork();
  if(pid < 0){
    printf("tracetest: fork failed\n");
    exit(1);
  }
  if(pid == 0){
    trace(1 << SYS_getpid);
    int p = getpid();
    int cpid = fork();
    if(cpid < 0){
      printf("tracetest: fork2 failed\n");
      exit(1);
    }
    if(cpid == 0){
      getpid();
      exit(0);
    }
    wait(0);
    printf("tracetest: child traced getpid -> %d\n", p);
    exit(0);
  }
  wait(0);
  printf("tracetest: done\n");
  exit(0);
}
