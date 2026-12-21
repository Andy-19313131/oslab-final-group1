# 操作系统设计与实践 · 期末综合实验（1组）

- 姓名：刘子靖（1 组，单人独立完成）
- 学号：2024302181142
- 学院：武汉大学国家网络安全学院
- 课程：操作系统设计与实践（2026 秋）
- 目标系统：xv6-riscv（基于 xv6-labs-2025 各实验分支合并的 `LAB=final` 综合树）
- 实测环境：WSL2 Ubuntu 24.04（x86-64 宿主），`riscv64-linux-gnu-gcc` 13.3.0，QEMU 8.2.2，`-m 128M -smp 4`

本仓库是期末综合实验的完整代码，包含两项内容：

- **任务一**：把本学期各次实验（util、syscall、traps、pgtbl、lock、fs、COW 等）集成为一棵统一的 OS 代码树，形成一个功能较为完整的小型操作系统；
- **任务四**：在 xv6-riscv 中实现 `mmap` / `munmap` 内存映射子系统（VMA 管理、按需调页、`MAP_SHARED` 脏页写回、`MAP_PRIVATE` + 写时复制 COW、`munmap` 区间拆分、`fork` 继承、`exit`/`exec` 清理与文件引用计数）。

实验报告见 [`report/`](report/)：`1组-操作系统期末实验报告.docx` / `.pdf`。按照课程要求，报告只记录本人选择的任务四（mmap）；任务一以组为单位验收展示，不写入报告，故在本文档第三节详细说明。

## 一、构建与运行

需要 RISC-V 交叉工具链（`riscv64-linux-gnu-gcc` 等）、`qemu-system-riscv64` 与 GNU make。

```sh
make -j$(nproc)     # 编译内核与全部用户程序（42 个 UPROGS + 3 个 UEXTRA）
make qemu           # 启动 QEMU，进入 xv6 shell；退出按 Ctrl-A 再按 X
```

- `conf/lab.mk` 中设置 `LAB=final`。
- `Makefile` 在 `LAB=final` 时于 `XCFLAGS` 中同时定义
  `-DLAB_MMAP -DLAB_LOCK -DLAB_PGTBL -DLAB_UTIL -DLAB_SYSCALL -DLAB_TRAPS -DLAB_FS`，
  把各次实验的代码路径一并编入同一内核；`OBJS`、`UPROGS` 汇总了全部模块与用户态测试/工具程序。
- `CPUS := 4`，QEMU 以 `-m 128M -smp 4 -nographic` 运行。
- 仓库不包含各实验的 `grade-lab-*` 评分脚本（课程评分脚手架，不属于 OS 本体），
  所有测试直接在 xv6 shell 中运行。

## 二、目录结构

```
.
├── Makefile、conf/lab.mk        编译配置（LAB=final，合并全部 LAB_* 宏）
├── kernel/                      内核
│   ├── mmap.c                   任务四：VMA 管理、sys_mmap/sys_munmap、mmap_fault、vma_flush 等
│   ├── vm.c                     Sv39 页表、COW（uvmcopy/cowalloc）、vmfault、超级页、页表打印
│   ├── kalloc.c                 每 CPU 空闲链表 + 窃取；物理页引用计数 pageref[]
│   ├── spinlock.c / spinlock.h  自旋锁竞争统计；rwspinlock 读写锁
│   ├── proc.c / proc.h          MLFQ 调度、trace/沙箱/alarm 状态、USYSCALL 页、cpupin
│   ├── trap.c                   缺页分发、时钟 tick 记账、alarm 定时器
│   ├── syscall.c / syscall.h    系统调用分发（22–36 号）、trace 打印
│   ├── sysproc.c                各任务一系统调用（trace/interpose/sigalarm/sigreturn/…）
│   ├── fs.c / fs.h / stat.h     大文件（二级间接索引）、符号链接
│   ├── stats.c                  statistics 设备（锁竞争统计）
│   ├── sprintf.c                snprintf 等字符串格式化
│   ├── printf.c                 printf + backtrace
│   └── …                        xv6 原有内核文件
├── user/                        用户态程序
│   ├── mmapdemo.c / mmaptest.c  任务四验收演示与自测
│   ├── alarmtest.c bttest.c call.c cowtest.c pgtbltest.c kalloctest.c ksupertest.c
│   │   rwlktest.c stats.c mlfqtest.c tracetest.c sysinfotest.c sandbox.c
│   │   bigfile.c symlinktest.c  任务一各实验自测程序
│   ├── sleep.c sixfive.c memdump.c find.c    util 实验工具（find 支持 -exec）
│   ├── attack.c secret.c         syscall 实验内存泄漏演示程序（见"已知限制"）
│   └── …                        xv6 原有用户程序与 usertests.c
├── mkfs/                        文件系统镜像生成
├── README                        xv6 原始说明
└── report/                      期末实验报告（docx / pdf）
```

## 三、任务一：集成各次实验

### 3.1 要求与实现对照

| # | 要求 | 实现位置 | 实测结果 |
| --- | --- | --- | --- |
| 1 | 统一目录树、完整编译配置、必要注释 | 单一 `kernel/` + `user/` 树；`conf/lab.mk` 设 `LAB=final`；`Makefile` 汇总 `OBJS`/`UPROGS` 并同时定义 7 个 `LAB_*` 宏；新增/修改处均有中文注释 | `make -j8` 一次编译通过 |
| 2 | 系统调用测试工具集：时钟中断、进程管理、同步与互斥、进程间通信、目录与文件元数据访问 | 时钟中断：`sigalarm`/`sigreturn`（`trap.c`、`sysproc.c`）与 `alarmtest`；进程管理：`sysinfo`/`setprio`/`getprio` + `sysinfotest`、`mlfqtest`、`call` 及 `usertests` 的 fork/exit/wait/kill 用例；同步与互斥：`kalloctest`、`rwlktest`、`stats`；进程间通信：`pipe.c` 与 `usertests` 的 pipe 用例；目录与文件元数据：`ls`、`find`、`statistics` 设备与 `usertests` 文件系统用例 | 见 3.3 实测结果 |
| 3 | 系统调用管理工具集：系统调用过程跟踪、内核数据结构查询工具、可配置沙箱 | `SYS_trace`：按掩码跟踪调用并打印 `pid: syscall name -> ret`（`syscall.c`，fork 继承）；查询：`SYS_sysinfo`（空闲内存字节数 / 进程数，`sysproc.c` + `sysinfo.h`）、`statistics` 设备与 `stats` 程序（`kernel/stats.c`，输出锁竞争统计）、`memdump`；沙箱：`SYS_interpose(mask, path)` + `user/sandbox.c`（系统调用位图禁止 + 路径白名单） | `tracetest: done`；`sysinfotest: OK`；`stats` 输出锁统计；`sandbox` 交互脚本全部符合预期 |
| 4 | 内存管理工具集：页表映射关系图、页表项属性集、基于内存共享的内核数据查询工具、可配置超级页 | `SYS_pgpte`（返回 PTE 属性值）、`SYS_kpgtbl`（`vmprint(kernel_pagetable)` 打印页表映射图，`vm.c`）、只读共享的 `USYSCALL` 页与 `ugetpid()`；超级页开关 `KSUPER`（`param.h`）+ 2 MiB 叶子 PTE + `SYS_ksuperstat`（`ksupercount`） | `pgtbltest: all tests succeeded`（print_pgtbl / ugetpid_test / print_kpgtbl）；`ksupertest: kernel super pages = 95`，OK |
| 5 | 基于 Trap 的工具集：Backtrace 工具、定时器工具 | `printf.c` 的 `backtrace()` 沿 `s0/fp` 栈帧链打印返回地址（panic / trap 路径调用）；定时器 = `sigalarm`/`sigreturn`（`trap.c` 每 tick 计数，到点调用用户 handler 并保存/恢复现场） | `bttest` 打印 3 行 backtrace；`alarmtest`：test0–test3 passed |
| 6 | 添加 COW 机制 | `vm.c`：`uvmcopy` 对可写页清 `PTE_W` 置 `PTE_COW`（`PTE_COW = 1L << 8`），`cowalloc` 完成写时复制，`copyout` 遇 COW 页先复制；`kalloc.c`：物理页引用计数 `pageref[]`、`kaddref()` | `cowtest`: ALL COW TESTS PASSED |
| 7 | 多核内存分配器、读写锁 | `kalloc.c`：每 CPU 独立空闲链表 `kmem[NCPU]` + `steal_one_page` 窃取；`spinlock.c/h`：`rwspinlock` 读写自旋锁（写者优先）、自旋锁竞争统计 | `kalloctest`：test1–test4 OK；`rwlktest`：4/4 CPUs succeeded |
| 8 | 多核多级反馈队列调度 | `param.h` `NMLFQ = 3`；`proc.c` 按 `(mlfq_level, mlfq_seq)` 选进程、`mlfq_setprio`；`trap.c` tick 记账、时间片耗尽降级、周期提升防饥饿；`SYS_setprio` / `SYS_getprio` | `mlfqtest`：setprio/getprio OK，demotion Q0→Q1→Q2 OK，all tests passed |
| 9 | 大文件支持、符号链接支持 | `fs.h`：`NDIRECT = 11`、`NINDIRECT = 256`、`NDINDIRECT = 65536`、`MAXFILE = 65803`；`fs.c`：`bmap` 二级间接索引、`itrunc` 回收；`FSSIZE = 200000`；符号链接：`SYS_symlink`、`T_SYMLINK` inode、`open` 递归解引用 | `bigfile`：写入 65803 块，bigfile done; ok；`symlinktest`：test symlinks ok、concurrent symlinks ok |

### 3.2 新增系统调用（`kernel/syscall.h`）

| 编号 | 名称 | 作用 |
| --- | --- | --- |
| 22 / 23 | `mmap` / `munmap` | 任务四：文件内存映射 / 解除映射 |
| 24 | `trace` | 设置系统调用跟踪掩码（位 n 跟踪第 n 号调用） |
| 25 | `interpose` | 配置沙箱：禁止的系统调用位图 + 允许访问的路径白名单（`-` 表示不限） |
| 26 / 27 | `sigalarm` / `sigreturn` | 用户态定时器：每 ticks 个时钟 tick 调用一次 handler，结束后恢复现场 |
| 28 | `symlink` | 创建符号链接 |
| 29 | `pgpte` | 查询用户页表中某虚拟地址的 PTE 值（页表项属性） |
| 30 | `kpgtbl` | 打印内核页表映射关系图（含 2 MiB 超级页） |
| 31 | `rwlktest` | 在内核中运行读写锁并发自测（`rwlktest` 程序让每个 CPU 各跑一份） |
| 32 | `cpupin` | 将当前进程绑定到指定 CPU（`p->pincpu`） |
| 33 | `sysinfo` | 返回空闲内存字节数与进程数（`struct sysinfo`） |
| 34 / 35 | `setprio` / `getprio` | 设置 / 查询 MLFQ 优先级（0 最高） |
| 36 | `ksuperstat` | 返回内核页表中 2 MiB 超级页的数量 |

### 3.3 实测结果（干净构建后逐项运行）

| 程序 | 输出要点 | 结论 |
| --- | --- | --- |
| `alarmtest` | test0 passed、test1 passed、test2 passed、test3 passed | 通过 |
| `bttest` | `backtrace:` + 3 行内核返回地址 | 通过 |
| `pgtbltest` | print_pgtbl: OK；ugetpid_test: OK；print_kpgtbl: OK；all tests succeeded | 通过 |
| `ksupertest` | kernel super pages = 95；OK | 通过 |
| `tracetest` | child traced getpid -> 5；done | 通过 |
| `sysinfotest` | freemem=133382144 nproc=3；nproc increased ok (3 -> 4)；OK | 通过 |
| `mlfqtest` | setprio/getprio OK；busy child reached level 2；demotion Q0->Q1->Q2 OK；all tests passed | 通过 |
| `kalloctest` | test1 OK、test2 OK、test3 OK、test4 OK（锁竞争统计 tot=0；子进程用 `cpupin` 绑定到各 CPU） | 通过 |
| `rwlktest` | rwspinlock_test: step 30: done；4/4 CPUs succeeded | 通过 |
| `stats` | 打印 `lock: kmem: …` 等锁竞争统计 | 通过 |
| `sandbox` | 读/写/执行 mask、路径白名单、`sh` / `grep` / `echo` 子进程等十余种组合，输出与预期一致 | 通过 |
| `cowtest` | ALL COW TESTS PASSED | 通过 |
| `bigfile` | wrote 65803 blocks；reading bigfile；bigfile done; ok | 通过 |
| `symlinktest` | test symlinks: ok；test concurrent symlinks: ok | 通过 |
| `usertests -q` | 全部 quicktests 通过，ALL TESTS PASSED | 通过 |
| `call` | 输出 `12 13`（系统调用参数传递） | 通过 |

配套 util 工具也一并保留并实测：`sleep`（按 tick 睡眠）、`sixfive`（筛出能被 5 或 6 整除的数）、`memdump`（按格式串打印内存）、`find . name` 与 `find . name -exec cmd`（通过 `sh < findtest.sh` 验证）。

## 四、任务四：mmap 子系统

### 4.1 改动文件

| 文件 | 类型 | 说明 |
| --- | --- | --- |
| `kernel/mmap.c` | 新增 | VMA 查找与选址（`vma_lookup`、`vma_place`）、`sys_mmap` / `sys_munmap`、缺页装入 `mmap_fault`、脏页写回 `vma_flush`、区间解除与拆分 `mmap_unmap`、`mmap_fork`、`mmap_release_all` |
| `kernel/vm.c` | 修改 | 新增 `vmfault`、`ismapped`、`cowalloc`；`uvmcopy` 改为写时复制版本；`copyout` 支持对 COW 页写入 |
| `kernel/kalloc.c` | 修改 | 物理页引用计数 `pageref[]`、`kaddref()`：`kalloc` 置 1，`kfree` 仅在最后一个引用释放时回收 |
| `kernel/riscv.h` | 修改 | 软件位 `PTE_COW (1L << 8)`（借用 PTE 的 RSW 保留位） |
| `kernel/proc.h` / `param.h` / `memlayout.h` | 修改 | `struct vma`、`vmas[NVMA]`、`NVMA = 16`、`MMAPBASE = 0xC0000000L` |
| `kernel/defs.h` | 修改 | 声明 `kaddref`、`cowalloc`、`vmfault`、`mmap_*` 等函数原型 |
| `kernel/proc.c` | 修改 | `allocproc` 清空 VMA 表；`kfork` 中调用 `mmap_fork`；`kexit` 中调用 `mmap_release_all` |
| `kernel/exec.c` | 修改 | 提交新地址空间前调用 `mmap_release_all`，写回共享脏页并释放旧映射 |
| `kernel/syscall.h` / `syscall.c` / `sysfile.c` | 修改 | 注册 `SYS_mmap = 22`、`SYS_munmap = 23` 及分发入口 |
| `Makefile` | 修改 | `OBJS` 增加 `$K/mmap.o`，`UPROGS` 增加 `$U/_mmapdemo` |
| `user/mmapdemo.c` | 新增 | 验收演示程序：9 组、38 项带中文说明的自检，打印 `[OK]` / `[FAIL]` |

### 4.2 设计要点（摘要）

- **VMA 表**：每个进程内嵌 `struct vma vmas[16]`（`addr/len/maplen/prot/flags/offset/file`）。`mmap` 只登记 VMA 并 `filedup()` 文件，不分配物理页、不读文件；`addr` 仅作提示，由 `vma_place` 在 `[max(MMAPBASE, PGROUNDUP(sz)), TRAPFRAME)` 内首次适配选址。
- **按需调页**：缺页时 `trap.c` 调 `vmfault(pagetable, va, read)`：先处理 `PTE_COW` 页写故障，再 `mmap_fault` 查 VMA、校验权限、`kalloc` 清零并用 `readi` 从 `offset + delta` 读入至多 `min(PGSIZE, len - delta)` 字节（文件末尾之外补零），最后回退到 lazy sbrk 堆页。
- **`MAP_SHARED` 写回**：`munmap` / `exit` / `exec` 撤销映射时对 `MAP_SHARED && PROT_WRITE` 的已装入页调用 `vma_flush`，写回范围裁剪到 `min(文件大小 - offset, len)`（不扩展文件），并按日志事务上限（`((MAXOPBLOCKS-1-1-2)/2)*BSIZE`）分段 `begin_op/ilock/writei/iunlock/end_op`。
- **`MAP_PRIVATE` 与 COW**：`uvmcopy` / `mmap_fork` 把可写共享页清 `PTE_W` 置 `PTE_COW` 并 `kaddref`；写缺页时 `cowalloc` 分配新页、拷贝、恢复 `PTE_W`、`kfree` 旧页；`copyout` 写 COW 页前同样先复制。物理页只在 `pageref[]` 归零时回收。
- **`munmap` 拆分**：支持整段删除、删开头（调整 `addr/offset`）、删末尾（缩短 `maplen/len`）与删中间（找空闲槽位把后半段拆成新 VMA 并 `filedup`）。
- **fork / exit / exec**：`mmap_fork` 复制 VMA 元数据并 `filedup` 文件，已装入页按私有/只读/共享分别共享并 `kaddref`，未装入页留待子进程按需装入；`kexit` 与 `kexec` 调 `mmap_release_all` 写回脏页、解除映射、`fileclose`。

完整原理、代码与测试见报告 2.3.1 节。

### 4.3 测试结果

```sh
$ mmaptest
test basic mmap: OK
test mmap private: OK
test mmap read-only: OK
test mmap read/write: OK
test mmap dirty: OK
test not-mapped unmap: OK
test lazy access: OK
test mmap two files: OK
test fork: OK
test munmap prevents access: OK
test writes to read-only mapped memory: OK
mmaptest: all tests succeeded

$ mmapdemo
（9 组 38 项自检全部 [OK]）
mmapdemo: all checks passed

$ usertests -q
ALL TESTS PASSED
```

## 五、已知限制与说明

- 每个进程最多 `NVMA = 16` 个 VMA；`addr` 仅为提示，不支持 `MAP_FIXED`、`PROT_EXEC`、`MAP_ANONYMOUS`，不支持映射管道/设备文件。
- `vma_flush` 只写回已装入的页（未访问的页与文件保持一致，无需写回）。
- 大文件上限 `MAXFILE = 65803` 块（约 32 MB）；文件系统 `FSSIZE = 200000` 块。
- `user/attack.c` 与 `user/secret.c` 保留自 syscall 实验。本综合树为支持 usertests 与多核分配器，`kalloc`/`uvmalloc` 会清零新页，且每 CPU 空闲链表改变了物理页的复用顺序，因此该内存泄漏演示攻击不保证复现（不属于任务一九项要求的验收项）。
- 选做任务二（网络）、任务三（调度类）、任务五（安全增强）未在本仓库范围内。
