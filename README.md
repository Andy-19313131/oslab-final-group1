# xv6-riscv 期末综合实验 · 任务四：mmap 子系统

- 姓名：刘子靖
- 学号：2024302181142
- 实验环境：xv6-riscv（xv6-labs-2025，`LAB=mmap`）
- 任务：在 xv6-riscv 中实现 `mmap()` / `munmap()` 系统调用，支持 VMA 管理、按需调页（Lazy Allocation）、
  `MAP_SHARED` 脏页写回、`MAP_PRIVATE` 写时复制（COW）、`munmap` 区间拆分、`fork` 继承、
  `exit`/`exec` 清理与文件引用计数。

## 一、目录与改动文件

在原始实验代码基础上的改动（其余文件未变）：

| 文件 | 说明 |
| --- | --- |
| `kernel/mmap.c` | **新增**。VMA 查找/选址、`sys_mmap` / `sys_munmap`、缺页装入 `mmap_fault`、脏页写回 `vma_flush`、区间解除与拆分 `mmap_unmap`、`mmap_fork`、`mmap_release_all` |
| `kernel/vm.c` | 新增 `cowalloc`、`vmfault`、`ismapped`；`uvmcopy` 改为写时复制版本；`copyout` 支持 COW 页写时复制；删除原实验遗留的 VMA 相关代码 |
| `kernel/kalloc.c` | 新增物理页引用计数 `pageref[]`、`kaddref()`；`kalloc()` 置 1，`kfree()` 只在最后一个引用释放时回收 |
| `kernel/riscv.h` | 新增软件位 `PTE_COW (1L << 8)`（PTE 的 RSW 保留位） |
| `kernel/proc.h` / `kernel/param.h` / `kernel/memlayout.h` | `struct vma`、`NVMA=16`、`MMAPBASE=0xC0000000L`（沿用初始代码中的定义） |
| `kernel/defs.h` | 新增 `kaddref`、`cowalloc`、`mmap_*` 等函数原型 |
| `kernel/proc.c` | `kfork` 中调用 `mmap_fork` 继承映射；`kexit` 中调用 `mmap_release_all` |
| `kernel/exec.c` | 提交新地址空间前调用 `mmap_release_all`，避免旧页表残留映射 |
| `kernel/sysfile.c` | 仅保留原文件内容（已移除初始代码自带的另一套 mmap 实现） |
| `Makefile` | `OBJS` 增加 `$K/mmap.o`，`UPROGS` 增加 `$U/_mmapdemo` |
| `user/mmapdemo.c` | **新增**。验收演示程序，逐项自检并打印 `[OK]` / `[FAIL]` |

## 二、构建与运行

需要 RISC-V 工具链（`riscv64-linux-gnu-*`）与 QEMU（`qemu-system-riscv64`）。
本机的 `conf/lab.mk` 已设置 `LAB=mmap`。

```sh
make clean
make qemu            # 编译内核与用户程序并启动 xv6
```

在 xv6 shell 中：

```sh
$ mmaptest           # 实验自带测试，全部输出 OK 后打印 mmaptest: all tests succeeded
$ mmapdemo           # 本实验新增的验收演示程序，最后输出 mmapdemo: all checks passed
$ Ctrl-A X           # 退出 QEMU
```

自动评分：

```sh
make grade           # 运行 grade-lab-mmap 与 usertests
```

## 三、设计说明

### 1. VMA 表与地址选择

每个进程在 `struct proc` 中维护 `struct vma vmas[NVMA]`（`NVMA = 16`）。一个 VMA 记录
`addr / len / maplen / prot / flags / offset / file`。`len` 是用户请求的字节数，`maplen`
是向上取整到页的虚拟跨度。`mmap` 只填写 VMA 并 `filedup()` 文件，**不分配物理页、不读文件**。

地址提示 `addr` 被忽略，内核在 `[max(MMAPBASE, PGROUNDUP(sz)), TRAPFRAME)` 内用首次适配
（`vma_place`）寻找不与已有 VMA 重叠的页对齐区间。

参数校验（任一不满足返回 -1）：`len > 0`、`offset` 非负且页对齐、`prot` 是
`PROT_READ/PROT_WRITE` 的非空子集、`flags` 恰为 `MAP_SHARED` 或 `MAP_PRIVATE`、
fd 有效且为可读的 inode 文件；`MAP_SHARED | PROT_WRITE` 还要求 fd 可写。

### 2. 按需调页（Lazy Allocation）

用户访问映射区触发缺页异常后，`trap.c` 调用 `vmfault(pagetable, va, read)`：

1. 若该页已被映射且是 `PTE_COW` 写故障 → `cowalloc` 复制私有页；
2. 否则调用 `mmap_fault`：查 VMA、检查读/写权限；若页未装入则 `kalloc` 一页并清零，
   对 `delta < len` 的页用 `readi` 从文件 `offset + delta` 读入至多 `min(PGSIZE, len - delta)` 字节；
   超过 `len` 或文件末尾的部分保持为 0；
3. 若不是 mmap 区域，则继续处理 sbrk 的堆页（`va < p->sz`）。

**mmap 不会预读文件**，因此 `mmap` 之后、首次访问之前对文件内容的修改可以被看到（lazy 语义）。

### 3. MAP_SHARED 脏页写回

`munmap`、`exit`、`exec` 撤销映射时，对 `MAP_SHARED && PROT_WRITE` 的 VMA 调用 `vma_flush`：
只写回已经装入的页；写回范围裁剪到 `min(文件大小 - offset, len)`，**不会把文件末尾之后的
补零页写回从而扩展文件**；按 `filewrite()` 相同的日志事务上限
（`((MAXOPBLOCKS-1-1-2)/2)*BSIZE` 字节）分段执行 `begin_op/ilock/writei/iunlock/end_op`。

### 4. MAP_PRIVATE 与写时复制（COW）

- `MAP_PRIVATE` 的修改不写回文件；只读 fd 也允许建立私有可写映射。
- 物理页引用计数：`kalloc.c` 中的 `pageref[]` 记录每个物理页被多少页表项引用，
  `kaddref()` 增加引用，`kfree()` 仅在计数为 1 时真正回收页面。
- `uvmcopy()`（fork 复制堆页）把可写用户页清 `PTE_W` 并置 `PTE_COW`，父子共享物理页；
  只读页直接共享并计数。
- 访问 `PTE_COW` 页的写操作触发缺页，`cowalloc()` 分配新页、拷贝内容、恢复 `PTE_W`、
  清除 `PTE_COW`，并 `kfree()` 旧页（引用计数减一）。
- 内核态写入用户内存（`copyout`）遇到 COW 页时也先 `cowalloc`，保证系统调用写用户缓冲区
  不会绕过 COW 或破坏父子隔离。

### 5. munmap 与 VMA 拆分

`munmap(addr, len)` 要求 `addr` 页对齐、`len > 0`。区间未覆盖任何 VMA 时返回 0；
区间跨越 VMA 边界或越界返回 -1。支持：

- 整段删除：写回（若需要）→ 解除页表映射并释放物理页 → `fileclose` → 清空槽位；
- 删除开头一段：余下部分留在原槽位，调整 `addr/offset/maplen/len`；
- 删除末尾一段：直接缩短 `maplen/len`；
- 删除中间一段：先找空闲槽位，把后半段拆成一个新 VMA（`filedup` 文件、调整 `offset`），
  再缩短前半段。

### 6. fork 继承、exit / exec 清理与文件引用

- `kfork` 在复制堆页之后调用 `mmap_fork`：复制 VMA 元数据并 `filedup` 文件；父进程已装入的页
  - 私有可写页：父子两侧清 `PTE_W` 置 `PTE_COW`，共享物理页（`kaddref`）；
  - 只读页 / `MAP_SHARED` 页：保持原权限共享并 `kaddref`；
  - 尚未装入的页不复制，子进程首次访问时仍按需装入。
  - 失败的清理路径在持有子进程 `p->lock` 时不能睡眠：只 `uvmunmap` 释放子进程映射并
    `fileclose` 子进程多出的文件引用（父进程 VMA 仍持有引用，不会走到睡眠路径）。
- `kexit` 与 `kexec` 调用 `mmap_release_all`，按 `munmap` 语义写回共享脏页、解除映射、
  关闭 VMA 文件引用；`exec` 在切换到新页表之前完成清理，旧页表才能安全释放。

## 四、演示程序 `user/mmapdemo.c`

在 xv6 shell 中运行 `mmapdemo`，程序共 9 组自检，每组输出 `[OK]` 或 `[FAIL]`：

1. `MAP_SHARED` 映射 2 页（文件 1 页）：读文件内容、EOF 后页读 0、写脏页、`close(fd)` 后仍可访问；
2. `munmap` 后文件仍为 1 页（EOF 后不写回）且内容已更新；
3. `MAP_PRIVATE` 用只读 fd 可写、修改不写回文件；
4. 参数校验：只读 fd 共享可写、`len=0`、offset 非对齐、非法 flags、`prot=0`、无效 fd 均返回 `MAP_FAILED`；
5. fork 继承 VMA + 私有页 COW（含子进程按需装入未访问页），父子互不干扰；
6. fork 继承 `MAP_SHARED` 页：父子共享同一物理页，`munmap` 后写回文件；
7. `munmap` 中间页触发 VMA 拆分，首尾仍可读，访问已解除页的子进程被终止；
8. 子进程修改共享页后 `exec`，`exec` 时写回文件并成功执行 `echo`；
9. `NVMA` 个 VMA 槽位全部可用，再多申请 1 个被拒绝。

全部通过后输出 `mmapdemo: all checks passed` 并以 0 退出。

## 五、已知限制

- 每个进程最多 `NVMA = 16` 个 VMA。
- `addr` 仅为提示，不支持 `MAP_FIXED` 语义；不支持 `PROT_EXEC`、`MAP_ANONYMOUS`、映射管道/设备文件。
- 不处理 `sbrk` 之后堆增长越过 `MMAPBASE` 与已有 VMA 重叠的情形（VMA 选址时已避开当时堆顶）。
- `vma_flush` 只写回已装入的页（未访问的页与文件保持一致，无需写回）。
