#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

// 任务一：sysinfo 系统调用自测（空闲内存字节数与当前进程数）。
int
main(void)
{
  struct sysinfo si, si2;

  printf("sysinfotest starting\n");
  if(sysinfo(&si) < 0){
    printf("sysinfotest: sysinfo failed\n");
    exit(1);
  }
  printf("sysinfotest: freemem=%lu nproc=%lu\n", si.freemem, si.nproc);
  if(si.freemem == 0 || si.nproc == 0){
    printf("sysinfotest: FAIL bad values\n");
    exit(1);
  }

  // fork 一个睡眠中的子进程，进程数应加一。
  int pid = fork();
  if(pid < 0){
    printf("sysinfotest: fork failed\n");
    exit(1);
  }
  if(pid == 0){
    pause(1000);
    exit(0);
  }
  pause(2);
  if(sysinfo(&si2) < 0 || si2.nproc != si.nproc + 1){
    printf("sysinfotest: FAIL nproc %lu -> %lu (want +1)\n", si.nproc, si2.nproc);
    kill(pid);
    wait(0);
    exit(1);
  }
  printf("sysinfotest: nproc increased ok (%lu -> %lu)\n", si.nproc, si2.nproc);

  kill(pid);
  wait(0);

  // 子进程退出并被回收后，进程数应回落到初始值。
  if(sysinfo(&si2) < 0 || si2.nproc != si.nproc){
    printf("sysinfotest: FAIL nproc after reap = %lu (want %lu)\n",
           si2.nproc, si.nproc);
    exit(1);
  }
  printf("sysinfotest: OK\n");
  exit(0);
}
