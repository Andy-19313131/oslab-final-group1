#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "sysinfo.h"
#include "vm.h"
#include "syscall.h"

extern struct proc proc[NPROC];

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if(t == SBRK_EAGER || n < 0) {
    if(growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if(addr + n < addr)
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  backtrace();                 // bttest：调用 pause 时打印内核调用链

  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

// 任务一：trace(mask) —— 记录当前进程的跟踪掩码，
// 之后每次调用掩码中置位的系统调用都会打印一行跟踪信息。
uint64
sys_trace(void)
{
  int mask;

  argint(0, &mask);
  myproc()->trace_mask = (uint64)(uint)mask;
  return 0;
}

// 任务一：interpose(mask, path) —— 配置当前进程的沙箱策略。
// mask 中置位的系统调用会被拒绝；path 为 "-" 表示不使用路径白名单。
uint64
sys_interpose(void)
{
  int mask;
  char path[MAXPATH];
  struct proc *p = myproc();

  argint(0, &mask);
  if(argstr(1, path, sizeof(path)) < 0)
    return -1;
  p->syscall_mask = (uint64)(uint)mask;
  safestrcpy(p->allowed_path, path, sizeof(p->allowed_path));
  return 0;
}

// 任务一：sigalarm(ticks, handler) —— 每 ticks 个时钟 tick 后
// 跳转到 handler 执行一次；ticks==0 表示取消定时器。
uint64
sys_sigalarm(void)
{
  int ticks;
  uint64 handler;
  struct proc *p = myproc();

  argint(0, &ticks);
  argaddr(1, &handler);

  if(ticks < 0)
    return -1;

  p->alarm_interval = ticks;
  p->alarm_handler = handler;
  p->alarm_ticks = 0;

  // sigalarm(0, 0) disables future alarms.
  if(ticks == 0)
    p->alarm_active = 0;

  return 0;
}

uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  uint64 saved_a0 = p->alarm_tf.a0;

  // Restore epc and every user-visible register.
  *p->trapframe = p->alarm_tf;

  // The handler has finished; the next timer interval may be counted.
  p->alarm_active = 0;

  // syscall() will store this return value into trapframe->a0.
  // Returning the interrupted a0 preserves the restored value.
  return saved_a0;
}

// 任务一：pgpte(va) —— 返回用户页表中虚拟地址 va 对应的 PTE 值。
uint64
sys_pgpte(void)
{
  uint64 va;
  struct proc *p = myproc();

  argaddr(0, &va);
  pte_t *pte = pgpte(p->pagetable, va);
  if(pte != 0)
    return (uint64)*pte;
  return 0;
}

// 任务一：kpgtbl() —— 打印内核页表映射关系图（含 2MiB 超级页）。
uint64
sys_kpgtbl(void)
{
  vmprint(kernel_pagetable);
  return 0;
}

// 任务一：cpupin(cpu) —— 将当前进程绑定到指定 CPU。
uint64
sys_cpupin(void)
{
  struct proc *p = myproc();
  int cpu;

  argint(0, &cpu);
  if(cpu < 0 || cpu >= NCPU)
    return -1;
  acquire(&p->lock);
  p->pincpu = &cpus[cpu];
  release(&p->lock);
  return 0;
}

// 任务一：sysinfo() —— 统计空闲内存字节数与进程数。
uint64
sys_sysinfo(void)
{
  uint64 addr;
  struct sysinfo info;
  struct proc *p;

  argaddr(0, &addr);
  info.freemem = freemem();
  info.nproc = 0;
  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->state != UNUSED)
      info.nproc++;
    release(&p->lock);
  }
  if(copyout(myproc()->pagetable, addr, (char*)&info, sizeof(info)) < 0)
    return -1;
  return 0;
}

// 任务一：setprio(level) —— 设置当前进程的 MLFQ 优先级并重新入队。
uint64
sys_setprio(void)
{
  int level;

  argint(0, &level);
  return mlfq_setprio(myproc(), level);
}

// 任务一：getprio(pid) —— 查询指定进程的 MLFQ 优先级。
uint64
sys_getprio(void)
{
  int pid;
  struct proc *p;

  argint(0, &pid);
  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->state != UNUSED && p->pid == pid){
      int level = p->mlfq_level;
      release(&p->lock);
      return level;
    }
    release(&p->lock);
  }
  return -1;
}

// 任务一：ksuperstat() —— 返回内核页表中 2MiB 超级页的数量。
uint64
sys_ksuperstat(void)
{
  return ksupercount();
}
