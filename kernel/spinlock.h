// Mutual exclusion lock.
struct spinlock {
  uint locked;       // Is the lock held?

  // For debugging:
  char *name;        // Name of lock.
  struct cpu *cpu;   // The cpu holding the lock.

  // 竞争统计（任务一 lock 实验：kalloctest 通过 statistics 设备读取）：
  int nts;           // 自旋次数（test-and-set）
  int n;             // acquire() 调用次数
};

// 读写自旋锁（任务一 lock 实验，写者优先）。
struct rwspinlock {
  struct spinlock guard; // protects the fields below
  int readers;           // active readers
  int writer;            // 0 or 1
  int waiting_writers;   // registered but not yet active writers
};
