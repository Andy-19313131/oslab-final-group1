// mmapdemo.c - 操作系统期末实验 任务四(mmap) 验收演示程序
//
// 用法: 在 xv6 shell 中执行 mmapdemo
// 程序逐项演示并自检:
//   1. MAP_SHARED 的写回(含 EOF 后补零页不写回)
//   2. MAP_PRIVATE 的修改不写回文件
//   3. mmap 参数校验
//   4. fork 继承 VMA: 私有页写时复制(COW)，未装入页按需装入
//   5. fork 继承 VMA: MAP_SHARED 页父子共享同一物理页
//   6. munmap: 整段/开头/末尾/中间拆分，以及访问已解除页被终止
//   7. exec 时撤销全部映射并写回共享页
//   8. VMA 表容量上限

#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/riscv.h"
#include "kernel/fs.h"
#include "user/user.h"

#define MAP_FAILED ((char *)-1)

static char buf[PGSIZE * 4];
static struct stat stbuf;
static volatile char sink;
static int fails = 0;

static void
check(int cond, char *what)
{
  if(cond){
    printf("[OK]   %s\n", what);
  } else {
    printf("[FAIL] %s\n", what);
    fails++;
  }
}

// 创建/覆盖文件 name，写入 nbytes 字节的字符 fill。
static int
makefile(char *name, int nbytes, char fill)
{
  int fd, n;

  unlink(name);
  fd = open(name, O_WRONLY | O_CREATE);
  if(fd < 0)
    return -1;
  memset(buf, fill, sizeof(buf));
  while(nbytes > 0){
    n = nbytes;
    if(n > (int)sizeof(buf))
      n = (int)sizeof(buf);
    if(write(fd, buf, n) != n){
      close(fd);
      return -1;
    }
    nbytes -= n;
  }
  close(fd);
  return 0;
}

// 读取文件 name 的整个第一页到 buf，返回读到的字节数。
static int
readpage(char *name)
{
  int fd, n;

  fd = open(name, O_RDONLY);
  if(fd < 0)
    return -1;
  memset(buf, 0, PGSIZE);
  n = read(fd, buf, PGSIZE);
  close(fd);
  return n;
}

int
main(int argc, char *argv[])
{
  char *name = "mmdemo";
  char *p;
  char *argv2[2];
  char *ps[NVMA];
  int fd, pid, st, i, n, allok;

  (void)argc;
  (void)argv;

  printf("mmapdemo: start\n");

  // ------------------------------------------------------------
  printf("\n== 1. MAP_SHARED: 脏页写回文件 ==\n");
  makefile(name, PGSIZE, 'A');
  fd = open(name, O_RDWR);
  p = mmap(0, PGSIZE * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  check(p != MAP_FAILED, "MAP_SHARED|RW 映射成功");
  check(p[0] == 'A' && p[100] == 'A', "读到文件内容 'A'");
  check(p[PGSIZE + 200] == 0, "超出文件末尾的页读作 0");
  p[0] = 'S';
  p[100] = 'S';
  p[PGSIZE + 1] = 'X';             // 文件只有 1 页，这页不应写回
  close(fd);                       // VMA 持有文件引用，映射仍有效
  check(p[0] == 'S', "close(fd) 后映射仍可访问");

  // ------------------------------------------------------------
  printf("\n== 2. munmap 触发写回 ==\n");
  check(munmap(p, PGSIZE * 2) == 0, "munmap(2 页) 返回 0");
  fd = open(name, O_RDONLY);
  check(fstat(fd, &stbuf) == 0, "fstat 成功");
  check(stbuf.size == PGSIZE, "文件仍为 1 页(EOF 后不写回)");
  close(fd);
  n = readpage(name);
  check(n == PGSIZE && buf[0] == 'S' && buf[100] == 'S', "文件内容已更新为 'S'");

  // ------------------------------------------------------------
  printf("\n== 3. MAP_PRIVATE: 修改不写回文件 ==\n");
  makefile(name, PGSIZE, 'B');
  fd = open(name, O_RDONLY);       // 只读 fd 也可做私有可写映射
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  check(p != MAP_FAILED, "只读 fd + MAP_PRIVATE|RW 映射成功");
  check(p[0] == 'B', "读到文件内容 'B'");
  p[0] = 'P';
  p[10] = 'P';
  check(p[0] == 'P' && p[10] == 'P', "私有页可写");
  check(munmap(p, PGSIZE) == 0, "munmap 返回 0");
  close(fd);
  readpage(name);
  check(buf[0] == 'B', "文件未被修改(MAP_PRIVATE 不写回)");

  // ------------------------------------------------------------
  printf("\n== 4. mmap 参数校验 ==\n");
  fd = open(name, O_RDONLY);
  check(mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED,
        "只读 fd 上的共享可写映射被拒绝");
  check(mmap(0, 0, PROT_READ, MAP_PRIVATE, fd, 0) == MAP_FAILED,
        "len == 0 被拒绝");
  check(mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, fd, 1) == MAP_FAILED,
        "非页对齐 offset 被拒绝");
  check(mmap(0, PGSIZE, PROT_READ, 0, fd, 0) == MAP_FAILED,
        "非法 flags 被拒绝");
  check(mmap(0, PGSIZE, 0, MAP_PRIVATE, fd, 0) == MAP_FAILED,
        "prot == 0 被拒绝");
  check(mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, 99, 0) == MAP_FAILED,
        "无效 fd 被拒绝");
  close(fd);

  // ------------------------------------------------------------
  printf("\n== 5. fork: VMA 继承 + 私有页写时复制 ==\n");
  makefile(name, PGSIZE * 2, 'C');
  fd = open(name, O_RDONLY);
  p = mmap(0, PGSIZE * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  close(fd);
  check(p != MAP_FAILED, "MAP_PRIVATE|RW 映射 2 页成功");
  p[0] = 'P';                      // 父进程先写一字节
  pid = fork();
  if(pid == 0){
    if(p[0] != 'P')
      exit(1);                     // 子进程应看到父进程写入的值
    if(p[PGSIZE] != 'C')
      exit(2);                     // 第 2 页未装入，子进程按需装入
    p[0] = 'C';                    // 触发写时复制
    if(p[0] != 'C')
      exit(3);
    exit(0);
  }
  st = -1;
  wait(&st);
  check(pid > 0 && st == 0, "子进程读私有页并完成 COW 写(含按需装入)");
  check(p[0] == 'P', "父进程私有页仍为 'P'(父子互不干扰)");
  check(p[PGSIZE] == 'C', "父进程读取第 2 页: 内容为 'C'");
  check(munmap(p, PGSIZE * 2) == 0, "munmap 返回 0");

  // ------------------------------------------------------------
  printf("\n== 6. fork: MAP_SHARED 页父子共享同一物理页 ==\n");
  makefile(name, PGSIZE, 'D');
  fd = open(name, O_RDWR);
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  p[0] = 'M';                      // 只在内存中修改，尚未写回文件
  pid = fork();
  if(pid == 0){
    if(p[0] != 'M')
      exit(1);                     // 子进程应看到父进程的内存修改
    p[1] = 'N';                    // 子进程修改共享页
    exit(0);
  }
  st = -1;
  wait(&st);
  check(pid > 0 && st == 0, "子进程看到父进程对共享页的修改");
  check(p[1] == 'N', "父进程看到子进程对共享页的修改");
  check(munmap(p, PGSIZE) == 0, "munmap 返回 0");
  readpage(name);
  check(buf[0] == 'M' && buf[1] == 'N', "munmap 后共享页内容写回文件");

  // ------------------------------------------------------------
  printf("\n== 7. munmap 部分解除与中间拆分 ==\n");
  makefile(name, PGSIZE * 3, 'E');
  fd = open(name, O_RDONLY);
  p = mmap(0, PGSIZE * 3, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  check(p != MAP_FAILED && p[0] == 'E' && p[PGSIZE] == 'E'
        && p[PGSIZE * 2] == 'E', "3 页映射全部可读");
  check(munmap(p + PGSIZE, PGSIZE) == 0, "解除中间第 1 页(VMA 拆分为二)");
  check(p[0] == 'E' && p[PGSIZE * 2] == 'E', "拆分后的首尾两页仍可读");
  pid = fork();
  if(pid == 0){
    sink = p[PGSIZE];              // 访问已解除的中间页，应被终止
    exit(0);
  }
  st = 0;
  wait(&st);
  check(pid > 0 && st == -1, "访问已解除的页: 子进程被终止(status=-1)");
  check(munmap(p, PGSIZE) == 0, "解除首段");
  check(munmap(p + PGSIZE * 2, PGSIZE) == 0, "解除尾段");

  // ------------------------------------------------------------
  printf("\n== 8. exec 时撤销映射并写回共享页 ==\n");
  makefile(name, PGSIZE, 'F');
  pid = fork();
  if(pid == 0){
    fd = open(name, O_RDWR);
    p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if(p == MAP_FAILED)
      exit(1);
    p[0] = 'G';
    argv2[0] = "echo";
    argv2[1] = 0;
    exec("echo", argv2);
    exit(2);                       // exec 成功时不会返回
  }
  st = -1;
  wait(&st);
  check(pid > 0 && st == 0, "子进程 exec 成功");
  readpage(name);
  check(buf[0] == 'G', "exec 前修改的共享页在 exec 时写回文件");

  // ------------------------------------------------------------
  printf("\n== 9. VMA 表容量 ==\n");
  fd = open(name, O_RDONLY);
  allok = 1;
  for(i = 0; i < NVMA; i++){
    ps[i] = mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, fd, 0);
    if(ps[i] == MAP_FAILED)
      allok = 0;
  }
  check(allok, "NVMA 个 VMA 槽位全部可用");
  check(mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, fd, 0) == MAP_FAILED,
        "再申请 1 个映射因无空槽被拒绝");
  for(i = 0; i < NVMA; i++)
    if(ps[i] != MAP_FAILED)
      munmap(ps[i], PGSIZE);
  close(fd);

  unlink(name);
  printf("\n");
  if(fails == 0){
    printf("mmapdemo: all checks passed\n");
    exit(0);
  }
  printf("mmapdemo: %d check(s) FAILED\n", fails);
  exit(1);
}
