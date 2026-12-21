// Saved registers for kernel context switches.
struct context {
  uint64 ra;
  uint64 sp;

  // callee-saved
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 s9;
  uint64 s10;
  uint64 s11;
};

// Per-CPU state.
struct cpu {
  struct proc *proc;          // The process running on this cpu, or null.
  struct context context;     // swtch() here to enter scheduler().
  int noff;                   // Depth of push_off() nesting.
  int intena;                 // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

// per-process data for the trap handling code in trampoline.S.
// sits in a page by itself just under the trampoline page in the
// user page table. not specially mapped in the kernel page table.
// uservec in trampoline.S saves user registers in the trapframe,
// then initializes registers from the trapframe's
// kernel_sp, kernel_hartid, kernel_satp, and jumps to kernel_trap.
// usertrapret() and userret in trampoline.S set up
// the trapframe's kernel_*, restore user registers from the
// trapframe, switch to the user page table, and enter user space.
// the trapframe includes callee-saved user registers like s0-s11 because the
// return-to-user path via usertrapret() doesn't return through
// the entire kernel call stack.
struct trapframe {
  /*   0 */ uint64 kernel_satp;   // kernel page table
  /*   8 */ uint64 kernel_sp;     // top of process's kernel stack
  /*  16 */ uint64 kernel_trap;   // usertrap()
  /*  24 */ uint64 epc;           // saved user program counter
  /*  32 */ uint64 kernel_hartid; // saved kernel tp
  /*  40 */ uint64 ra;
  /*  48 */ uint64 sp;
  /*  56 */ uint64 gp;
  /*  64 */ uint64 tp;
  /*  72 */ uint64 t0;
  /*  80 */ uint64 t1;
  /*  88 */ uint64 t2;
  /*  96 */ uint64 s0;
  /* 104 */ uint64 s1;
  /* 112 */ uint64 a0;
  /* 120 */ uint64 a1;
  /* 128 */ uint64 a2;
  /* 136 */ uint64 a3;
  /* 144 */ uint64 a4;
  /* 152 */ uint64 a5;
  /* 160 */ uint64 a6;
  /* 168 */ uint64 a7;
  /* 176 */ uint64 s2;
  /* 184 */ uint64 s3;
  /* 192 */ uint64 s4;
  /* 200 */ uint64 s5;
  /* 208 */ uint64 s6;
  /* 216 */ uint64 s7;
  /* 224 */ uint64 s8;
  /* 232 */ uint64 s9;
  /* 240 */ uint64 s10;
  /* 248 */ uint64 s11;
  /* 256 */ uint64 t3;
  /* 264 */ uint64 t4;
  /* 272 */ uint64 t5;
  /* 280 */ uint64 t6;
};

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

// 一个由 mmap() 创建的虚拟内存区域。
struct vma {
  int used;          // 该槽位是否正在使用
  uint64 addr;       // 当前映射起始虚拟地址，页对齐
  uint64 len;        // 当前有效映射字节数，可不页对齐
  uint64 maplen;     // 当前占用的页对齐虚拟跨度
  int prot;          // PROT_READ / PROT_WRITE
  int flags;         // MAP_SHARED / MAP_PRIVATE
  uint64 offset;     // addr 对应的文件偏移
  struct file *file; // 由 filedup() 保留的文件引用
};

struct usyscall;   // memlayout.h

// Per-process state
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state;        // Process state
  void *chan;                  // If non-zero, sleeping on chan
  int killed;                  // If non-zero, have been killed
  int xstate;                  // Exit status to be returned to parent's wait
  int pid;                     // Process ID

  // wait_lock must be held when using this:
  struct proc *parent;         // Parent process

  // these are private to the process, so p->lock need not be held.
  uint64 kstack;               // Virtual address of kernel stack
  uint64 sz;                   // Size of process memory (bytes)
  pagetable_t pagetable;       // User page table
  struct trapframe *trapframe; // data page for trampoline.S
  struct usyscall *usyscall;   // 任务一：只读共享的 USYSCALL 页 (ugetpid)
  struct context context;      // swtch() here to run process
  struct file *ofile[NOFILE];  // Open files
  struct inode *cwd;           // Current directory
  char name[16];               // Process name (debugging)
  struct vma vmas[NVMA];       // mmap() 创建的 VMA 表。

  // 任务一：strace 风格系统调用跟踪掩码（位 n 置 1 表示跟踪第 n 号调用）
  uint64 trace_mask;
  // 任务一：interpose 沙箱：syscall_mask 位图中置 1 的调用被禁止；
  // allowed_path 为 "-" 表示不设路径例外，否则 open/exec 该路径被放行。
  uint64 syscall_mask;
  char allowed_path[MAXPATH];

  // 任务一：alarm 定时器（traps 实验）
  int alarm_interval;          // 0 表示未启用
  int alarm_ticks;             // 距上次触发经过的 tick 数
  uint64 alarm_handler;        // 用户态处理函数地址
  int alarm_active;            // 1 表示处理函数尚未 sigreturn
  struct trapframe alarm_tf;   // 被打断时的用户寄存器现场

  // 任务一：MLFQ 多级反馈队列调度
  int mlfq_level;              // 当前所在队列 0..NMLFQ-1（0 最高）
  int mlfq_ticks;              // 在当前队列已用完的时间片 tick
  uint64 mlfq_seq;             // 入队序号（同级按序号 FIFO）

  // 任务一：把进程绑定到某个 CPU（lock 实验的 cpupin）
  struct cpu *pincpu;
};
