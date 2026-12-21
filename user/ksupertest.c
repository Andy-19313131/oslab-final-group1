#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// 任务一：内核超级页自测。
// ksuperstat() 返回内核页表中 2MiB 超级页（level-1 叶子 PTE）的数量。
int
main(void)
{
  int n = ksuperstat();

  printf("ksupertest: kernel super pages = %d\n", n);
  if(n <= 0){
    printf("ksupertest: FAIL (no kernel super pages)\n");
    exit(1);
  }
  printf("ksupertest: OK\n");
  exit(0);
}
