#define NPROC        64  // maximum number of processes
#define NCPU          8  // maximum number of CPUs
#define NOFILE       16  // open files per process
#define NFILE       100  // open files per system
#define NINODE       50  // maximum number of active i-nodes
#define NDEV         10  // maximum major device number
#define ROOTDEV       1  // device number of file system root disk
#define MAXARG       32  // max exec arguments
#define MAXOPBLOCKS  10  // max # of blocks any FS op writes
#define LOGBLOCKS    (MAXOPBLOCKS*3)  // max data blocks in on-disk log
#define NBUF         (MAXOPBLOCKS*3)  // size of disk block cache
#define FSSIZE       200000  // size of file system in blocks (任务一 fs: 支持 65803 块大文件)
#define MAXPATH      128   // maximum file path name
#define USERSTACK    1     // user stack pages
#define NVMA 16          // 16个 VMA 槽位足够完成测试。

// 任务一：多级反馈队列调度(MLFQ)
#define NMLFQ            3   // 队列层数：Q0(最高) / Q1 / Q2(最低)
#define MLFQ_BOOST_TICKS 32  // 每隔多少 tick 将所有进程提升回 Q0 防饥饿

// 任务一：内核超级页配置开关（1=启用 2MiB 超级页映射内核大段内存）
#define KSUPER 1
