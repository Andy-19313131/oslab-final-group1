// 任务一 sysinfo 系统调用的返回结构。
struct sysinfo {
  uint64 freemem;   // 空闲物理内存字节数
  uint64 nproc;     // 当前存在的进程数（state != UNUSED）
};
