// mmap() 子系统：VMA 管理、缺页时按需装入文件页、
// MAP_SHARED 脏页写回、munmap 的区间拆分、
// 以及 fork 时 VMA 继承与已装入页的共享（私有页写时复制）。

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"

// 查找包含虚拟地址 va 的 VMA，找不到返回 0。
static struct vma *
vma_lookup(struct proc *p, uint64 va)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(v->used && va >= v->addr && va - v->addr < v->maplen)
      return v;
  }
  return 0;
}

// 在 [MMAPBASE, TRAPFRAME) 内为长度 maplen 的映射寻找一段
// 不与任何已有 VMA 重叠的页对齐空间（从低地址开始首次适配）。
// 返回 0 表示没有足够空间。
static uint64
vma_place(struct proc *p, uint64 maplen)
{
  uint64 cand = MMAPBASE;

  // 堆可能已经越过 MMAPBASE，此时从堆顶之后开始找。
  if(PGROUNDUP(p->sz) > cand)
    cand = PGROUNDUP(p->sz);

  for(;;){
    if(cand + maplen < cand || cand + maplen > TRAPFRAME)
      return 0;

    struct vma *hit = 0;
    for(int i = 0; i < NVMA; i++){
      struct vma *v = &p->vmas[i];
      if(!v->used)
        continue;
      if(cand < v->addr + v->maplen && cand + maplen > v->addr){
        hit = v;
        break;
      }
    }
    if(hit == 0)
      return cand;
    // 与命中区域重叠：移到它的末尾继续找。
    cand = hit->addr + hit->maplen;
  }
}

// mmap(addr, len, prot, flags, fd, offset) 系统调用的实现。
// addr 只是地址提示，本实现忽略它，由内核在 mmap 区选地址。
// 只建立 VMA，不分配物理页也不读文件；真正装入发生在缺页时。
uint64
sys_mmap(void)
{
  uint64 hint;
  int len, prot, flags, offset, fd;
  struct file *f;
  struct proc *p = myproc();

  argaddr(0, &hint);
  argint(1, &len);
  argint(2, &prot);
  argint(3, &flags);
  argint(4, &fd);
  argint(5, &offset);
  (void)hint;

  if(fd < 0 || fd >= NOFILE || (f = p->ofile[fd]) == 0)
    return (uint64)-1;

  if(len <= 0 || offset < 0 || (offset % PGSIZE) != 0)
    return (uint64)-1;

  // prot 只支持 READ/WRITE 的非空组合；exec 等标志不支持。
  if((prot & ~(PROT_READ | PROT_WRITE)) != 0 ||
     (prot & (PROT_READ | PROT_WRITE)) == 0)
    return (uint64)-1;

  // flags 必须恰好是 MAP_SHARED 或 MAP_PRIVATE。
  if(flags != MAP_SHARED && flags != MAP_PRIVATE)
    return (uint64)-1;

  // 只能映射普通的 inode 文件，而且文件必须可读。
  if(f->type != FD_INODE || f->readable == 0)
    return (uint64)-1;

  // 共享的可写映射会把脏页写回文件，因此要求 fd 可写；
  // 私有映射只在内存里做写时拷贝，只读 fd 也可以映射为可写。
  if(flags == MAP_SHARED && (prot & PROT_WRITE) && f->writable == 0)
    return (uint64)-1;

  int slot = -1;
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used){
      slot = i;
      break;
    }
  }
  if(slot < 0)
    return (uint64)-1;

  uint64 maplen = PGROUNDUP((uint64)len);
  if(maplen < (uint64)len)
    return (uint64)-1;          // 长度向上取整溢出

  uint64 base = vma_place(p, maplen);
  if(base == 0)
    return (uint64)-1;

  // VMA 独立持有文件引用：用户随后 close(fd) 不影响映射。
  filedup(f);

  struct vma *v = &p->vmas[slot];
  memset(v, 0, sizeof(*v));
  v->used = 1;
  v->addr = base;
  v->len = (uint64)len;
  v->maplen = maplen;
  v->prot = prot;
  v->flags = flags;
  v->offset = (uint64)offset;
  v->file = f;

  return base;
}

// munmap(addr, len) 系统调用的实现。
uint64
sys_munmap(void)
{
  uint64 addr;
  int len;

  argaddr(0, &addr);
  argint(1, &len);

  if(len <= 0 || (addr % PGSIZE) != 0)
    return (uint64)-1;

  return (uint64)mmap_unmap(myproc(), addr, (uint64)len);
}

// 把 VMA 中 [from, to) 区间内已经装入的 MAP_SHARED 可写页写回文件。
// from/to 是页对齐的字节地址且落在该 VMA 内。
// 写回范围会被裁剪到文件真实大小并受 v->len 限制，
// 以免把文件末尾之后用于补零的页写回而意外扩展文件。
// 返回 0 成功，-1 表示写文件失败。
static int
vma_flush(struct proc *p, struct vma *v, uint64 from, uint64 to)
{
  if(v->flags != MAP_SHARED || (v->prot & PROT_WRITE) == 0)
    return 0;
  if(from >= to)
    return 0;

  uint64 fsize;
  ilock(v->file->ip);
  fsize = v->file->ip->size;
  iunlock(v->file->ip);

  uint64 valid = 0;                // 本 VMA 对应的有效文件字节数
  if(fsize > v->offset){
    valid = fsize - v->offset;
    if(valid > v->len)
      valid = v->len;
  }
  uint64 limit = v->addr + valid;
  if(to > limit)
    to = limit;
  if(from >= to)
    return 0;

  // 与 filewrite() 一致：单个日志事务最多写这么多字节。
  int max = ((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE;

  uint64 cur = from;
  while(cur < to){
    uint64 pageva = PGROUNDDOWN(cur);
    pte_t *pte = walk(p->pagetable, pageva, 0);
    if(pte == 0 || (*pte & PTE_V) == 0 || (*pte & PTE_U) == 0){
      // 该页尚未装入（仍是按需状态），没有需要写回的内容。
      cur = pageva + PGSIZE;
      continue;
    }

    uint64 n = PGSIZE - (cur - pageva);
    if(n > to - cur)
      n = to - cur;
    if(n > (uint64)max)
      n = (uint64)max;

    uint64 pa = PTE2PA(*pte) + (cur - pageva);
    uint64 off = v->offset + (cur - v->addr);

    int w;
    begin_op();
    ilock(v->file->ip);
    w = writei(v->file->ip, 0, pa, (uint)off, (uint)n);
    iunlock(v->file->ip);
    end_op();
    if(w != (int)n)
      return -1;

    cur += n;
  }
  return 0;
}

// 去掉 VMA v 的 [from, to) 区间（页对齐且完整落在 v 内）：
// 需要时先写回，然后解除页表映射并释放物理页。
// 返回 vma_flush 的结果。
static int
vma_drop_range(struct proc *p, struct vma *v, uint64 from, uint64 to, int flush)
{
  int r = 0;
  if(flush)
    r = vma_flush(p, v, from, to);
  uvmunmap(p->pagetable, from, (to - from) / PGSIZE, 1);
  return r;
}

// 解除进程 p 在 [addr, addr+len) 上的映射。
// 支持整段、开头一段、末尾一段，以及中间任意页对齐的子区间
// （此时把后半段拆成一个新的 VMA，并 extra filedup 文件）。
// 返回 0 成功，-1 参数非法/空间不足/写回失败。
int
mmap_unmap(struct proc *p, uint64 addr, uint64 len)
{
  if(len == 0 || (addr % PGSIZE) != 0)
    return -1;

  uint64 maplen = PGROUNDUP(len);
  if(maplen < len || addr + maplen < addr || addr + maplen > TRAPFRAME)
    return -1;

  uint64 end = addr + maplen;

  // 找到与 [addr, end) 相交的 VMA；区间不允许跨越 VMA 边界。
  struct vma *v = 0;
  for(int i = 0; i < NVMA; i++){
    struct vma *cur = &p->vmas[i];
    if(!cur->used)
      continue;
    uint64 vend = cur->addr + cur->maplen;
    if(addr < vend && end > cur->addr){
      if(addr < cur->addr || end > vend)
        return -1;
      v = cur;
      break;
    }
  }
  if(v == 0)
    return 0;                    // 这段区间本来就没有映射

  uint64 vend = v->addr + v->maplen;

  // 整段删除。
  if(addr == v->addr && end == vend){
    int r = vma_drop_range(p, v, addr, end, 1);
    struct file *f = v->file;
    memset(v, 0, sizeof(*v));
    fileclose(f);
    return r;
  }

  // 删除开头一段：余下的部分继续使用原槽位。
  if(addr == v->addr){
    int r = vma_drop_range(p, v, addr, end, 1);
    uint64 cut = end - v->addr;
    v->addr = end;
    v->offset += cut;
    v->maplen -= cut;
    v->len = (v->len > cut) ? v->len - cut : 0;
    return r;
  }

  // 删除末尾一段。
  if(end == vend){
    int r = vma_drop_range(p, v, addr, end, 1);
    v->maplen = addr - v->addr;
    if(v->len > v->maplen)
      v->len = v->maplen;
    return r;
  }

  // 删除中间一段：后半段需要一个空闲槽位来存放拆分出的 VMA。
  int slot = -1;
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used){
      slot = i;
      break;
    }
  }
  if(slot < 0)
    return -1;

  int r = vma_drop_range(p, v, addr, end, 1);

  struct vma *tail = &p->vmas[slot];
  *tail = *v;
  tail->file = filedup(v->file);
  tail->addr = end;
  tail->offset = v->offset + (end - v->addr);
  tail->maplen = vend - end;
  tail->len = (v->len > (end - v->addr)) ? v->len - (end - v->addr) : 0;

  v->maplen = addr - v->addr;
  if(v->len > v->maplen)
    v->len = v->maplen;

  return r;
}

// 撤销进程的全部 VMA：exit/exec 时调用。
// 逐个按 munmap 的语义写回、解除映射并关闭文件引用。
void
mmap_release_all(struct proc *p)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(!v->used)
      continue;
    mmap_unmap(p, v->addr, v->maplen);
  }
}

// 处理 mmap 区域内的一次缺页：检查 VMA 与访问权限，
// 第一次访问某页时从文件读入该页并建立页表项（按需调页）。
// 返回装入的物理页地址；va 不在任何 VMA 内或出错时返回 0。
uint64
mmap_fault(pagetable_t pagetable, uint64 va, int read)
{
  struct proc *p = myproc();
  uint64 pageva = PGROUNDDOWN(va);
  struct vma *v = vma_lookup(p, pageva);
  pte_t *pte;
  char *mem;

  if(v == 0)
    return 0;

  if(read){
    if((v->prot & PROT_READ) == 0)
      return 0;
  } else {
    if((v->prot & PROT_WRITE) == 0)
      return 0;
  }

  pte = walk(pagetable, pageva, 0);
  if(pte != 0 && (*pte & PTE_V)){
    // 页已经装入：COW 页的写访问转为私有拷贝，其余是权限错误。
    if(!read && (*pte & PTE_COW) != 0)
      return cowalloc(pte);
    return 0;
  }

  mem = kalloc();
  if(mem == 0)
    return 0;
  memset(mem, 0, PGSIZE);

  // 页内偏移超出 v->len 的部分保持为零（文件末尾之外的补零）。
  uint64 delta = pageva - v->addr;
  if(delta < v->len){
    uint64 n = v->len - delta;
    if(n > PGSIZE)
      n = PGSIZE;
    ilock(v->file->ip);
    int r = readi(v->file->ip, 0, (uint64)mem,
                  (uint)(v->offset + delta), (uint)n);
    iunlock(v->file->ip);
    if(r < 0){
      kfree(mem);
      return 0;
    }
  }

  int perm = PTE_U | PTE_R;
  if(v->prot & PROT_WRITE)
    perm |= PTE_W;

  if(mappages(pagetable, pageva, PGSIZE, (uint64)mem, perm) != 0){
    kfree(mem);
    return 0;
  }
  return (uint64)mem;
}

// fork 时让 child 继承 parent 的全部 mmap 映射：
//  - 复制 VMA 元数据并 filedup 对应文件；
//  - parent 已装入的页直接共享给 child：
//    私有可写页在父子两侧改为只读并置 PTE_COW（写时复制），
//    只读页与 MAP_SHARED 页保持原权限共享（kaddref 增加引用计数）。
// 尚未装入的页不复制，child 第一次访问时仍按需装入。
// 失败时把 child 已继承的部分全部撤销并返回 -1。
int
mmap_fork(struct proc *parent, struct proc *child)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *pv = &parent->vmas[i];
    if(!pv->used)
      continue;
    child->vmas[i] = *pv;
    child->vmas[i].file = filedup(pv->file);
  }

  for(int i = 0; i < NVMA; i++){
    struct vma *pv = &parent->vmas[i];
    if(!pv->used)
      continue;

    uint64 end = pv->addr + pv->maplen;
    for(uint64 va = pv->addr; va < end; va += PGSIZE){
      pte_t *ppte = walk(parent->pagetable, va, 0);
      if(ppte == 0 || (*ppte & PTE_V) == 0)
        continue;                // 未装入的页留待按需装入

      uint64 pa = PTE2PA(*ppte);
      uint64 flags = PTE_FLAGS(*ppte);

      if((flags & PTE_W) != 0 && pv->flags == MAP_PRIVATE){
        // 私有可写页：父子都改成只读 COW，写时再复制。
        flags = (flags & ~PTE_W) | PTE_COW;
        *ppte = PA2PTE(pa) | flags;
      }
      // 只读页、已是 COW 的页以及 MAP_SHARED 页权限保持原样。

      if(mappages(child->pagetable, va, PGSIZE, pa, flags) != 0)
        goto bad;
      kaddref((void*)pa);
    }
  }
  sfence_vma();
  return 0;

 bad:
  // 此时仍持有 child 的 p->lock，不能睡眠：只撤销页表映射，
  // 并释放 child 的 VMA 通过 filedup 多出来的文件引用
  // （parent 的 VMA 仍持有引用，fileclose 不会走到睡眠路径）。
  for(int i = 0; i < NVMA; i++){
    struct vma *cv = &child->vmas[i];
    if(!cv->used)
      continue;
    uvmunmap(child->pagetable, cv->addr, cv->maplen / PGSIZE, 1);
    fileclose(cv->file);
    memset(cv, 0, sizeof(*cv));
  }
  return -1;
}
