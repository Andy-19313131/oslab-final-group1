// System call numbers
#define SYS_fork    1
#define SYS_exit    2
#define SYS_wait    3
#define SYS_pipe    4
#define SYS_read    5
#define SYS_kill    6
#define SYS_exec    7
#define SYS_fstat   8
#define SYS_chdir    9
#define SYS_dup    10
#define SYS_getpid 11
#define SYS_sbrk   12
#define SYS_pause  13
#define SYS_uptime 14
#define SYS_open   15
#define SYS_write  16
#define SYS_mknod  17
#define SYS_unlink 18
#define SYS_link   19
#define SYS_mkdir  20
#define SYS_close  21

// 任务四：mmap / munmap
#define SYS_mmap     22
#define SYS_munmap   23

// 任务一：各类系统调用工具
#define SYS_trace     24   // 系统调用过程跟踪
#define SYS_interpose 25   // 系统调用可配置沙箱
#define SYS_sigalarm  26   // 用户态定时器
#define SYS_sigreturn 27   // 从定时器处理函数返回
#define SYS_symlink   28   // 符号链接
#define SYS_pgpte     29   // 查询页表项属性
#define SYS_kpgtbl    30   // 打印当前进程页表映射关系图
#define SYS_rwlktest  31   // 读写锁测试
#define SYS_cpupin    32   // 将进程绑定到指定 CPU
#define SYS_sysinfo   33   // 内核数据结构查询（空闲内存/进程数）
#define SYS_setprio   34   // 设置 MLFQ 优先级
#define SYS_getprio   35   // 查询 MLFQ 优先级
#define SYS_ksuperstat 36  // 查询内核超级页数量
