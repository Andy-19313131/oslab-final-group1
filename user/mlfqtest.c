#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// 任务一：MLFQ 调度自测。
// 1) getprio/setprio 的参数校验与读写；
// 2) CPU 密集型子进程随着时间片耗尽从 Q0 逐级降到 Q2。
int
main(void)
{
  printf("mlfqtest starting\n");

  int me = getpid();
  if(getprio(me) != 0){
    printf("mlfqtest: FAIL initial level = %d (want 0)\n", getprio(me));
    exit(1);
  }
  if(setprio(-1) != -1 || setprio(3) != -1){
    printf("mlfqtest: FAIL invalid setprio accepted\n");
    exit(1);
  }
  if(setprio(2) != 0 || getprio(me) != 2){
    printf("mlfqtest: FAIL setprio(2) -> %d\n", getprio(me));
    exit(1);
  }
  if(setprio(0) != 0 || getprio(me) != 0){
    printf("mlfqtest: FAIL setprio(0) -> %d\n", getprio(me));
    exit(1);
  }
  if(getprio(9999) != -1){
    printf("mlfqtest: FAIL getprio(bad pid)\n");
    exit(1);
  }
  printf("mlfqtest: setprio/getprio OK\n");

  int pid = fork();
  if(pid < 0){
    printf("mlfqtest: fork failed\n");
    exit(1);
  }
  if(pid == 0){
    // CPU 密集型忙等：Q0 时间片 2 tick，Q1 为 4 tick，之后进入 Q2。
    int maxlevel = 0;
    int start = uptime();
    while(uptime() - start < 40){
      volatile int x = 0;
      for(int i = 0; i < 200000; i++)
        x += i;
      int lv = getprio(getpid());
      if(lv > maxlevel)
        maxlevel = lv;
    }
    printf("mlfqtest: busy child reached level %d\n", maxlevel);
    exit(maxlevel == 2 ? 0 : 1);
  }

  int status = 0;
  wait(&status);
  if(status != 0){
    printf("mlfqtest: FAIL demotion (status %d)\n", status);
    exit(1);
  }
  printf("mlfqtest: demotion Q0->Q1->Q2 OK\n");
  printf("mlfqtest: all tests passed\n");
  exit(0);
}
