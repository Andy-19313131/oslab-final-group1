#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"

/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t) kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);
  
  return kpgtbl;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
static void kvm_mappages(pagetable_t, uint64, uint64, uint64, int);

void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  kvm_mappages(kpgtbl, va, pa, sz, perm);
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)
    panic("walk");

  for(int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if(*pte & PTE_V) {
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if(!alloc || (pagetable = (pde_t*)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if(va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if(pte == 0)
    return 0;
  if((*pte & PTE_V) == 0)
    return 0;
  if((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  return pa;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if(size == 0)
    panic("mappages: size");
  
  a = va;
  last = va + size - PGSIZE;
  for(;;){
    if((pte = walk(pagetable, a, 1)) == 0)
      return -1;
    if(*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if(a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  for(a = va; a < va + npages*PGSIZE; a += PGSIZE){
    if((pte = walk(pagetable, a, 0)) == 0) // leaf page table entry allocated?
      continue;   
    if((*pte & PTE_V) == 0)  // has physical page been allocated?
      continue;
    if(do_free){
      uint64 pa = PTE2PA(*pte);
      kfree((void*)pa);
    }
    *pte = 0;
  }
}

// Allocate PTEs and physical memory to grow a process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;

  if(newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for(a = oldsz; a < newsz; a += PGSIZE){
    mem = kalloc();
    if(mem == 0){
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if(mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_R|PTE_U|xperm) != 0){
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)
    return oldsz;

  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if(pte & PTE_V){
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// Writable user pages are not copied immediately: parent and
// child share them read-only with PTE_COW set, and the first
// write fault makes a private copy (copy-on-write).
// Read-only pages (text, guard pages) are shared directly.
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;
  uint64 flags;

  for(i = 0; i < sz; i += PGSIZE){
    if((pte = walk(old, i, 0)) == 0)
      continue;   // page table entry hasn't been allocated
    if((*pte & PTE_V) == 0)
      continue;   // physical page hasn't been allocated
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if((flags & PTE_W) && (flags & PTE_U)){
      // 可写用户页：清除 W 位并标记 COW，父子共享同一物理页。
      flags = (flags & ~PTE_W) | PTE_COW;
      *pte = PA2PTE(pa) | flags;
    }
    if(mappages(new, i, PGSIZE, pa, flags) != 0)
      goto err;
    kaddref((void*)pa);
  }
  sfence_vma();
  return 0;

 err:
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;
}

// 处理一次对 COW 页的写访问：为当前页表项分配新的物理页，
// 拷贝原页内容并恢复写权限；旧页的引用计数减一。
// 返回新物理页的地址，失败返回 0。
uint64
cowalloc(pte_t *pte)
{
  uint64 pa, flags;
  char *mem;

  if(pte == 0 || (*pte & PTE_V) == 0 || (*pte & PTE_COW) == 0)
    return 0;

  pa = PTE2PA(*pte);
  if((mem = kalloc()) == 0)
    return 0;
  memmove(mem, (char*)pa, PGSIZE);
  flags = PTE_FLAGS(*pte);
  *pte = PA2PTE(mem) | ((flags | PTE_W) & ~PTE_COW);
  kfree((void*)pa);
  sfence_vma();
  return (uint64)mem;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while(len > 0){
    va0 = PGROUNDDOWN(dstva);
    if(va0 >= MAXVA)
      return -1;
  
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 0)) == 0) {
        return -1;
      }
      pte = walk(pagetable, va0, 0);
    } else {
      pte = walk(pagetable, va0, 0);
      if(pte != 0 && (*pte & PTE_V) && (*pte & PTE_COW)){
        // 写时复制页：先复制出私有页，再写入。
        if((pa0 = cowalloc(pte)) == 0)
          return -1;
      }
    }

    // forbid copyout over read-only user text pages.
    if((*pte & PTE_W) == 0)
      return -1;
      
    n = PGSIZE - (dstva - va0);
    if(n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  while(len > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 1)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while(got_null == 0 && max > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0){
      if((pa0 = vmfault(pagetable, va0, 1)) == 0)
        return -1;
    }
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    char *p = (char *) (pa0 + (srcva - va0));
    while(n > 0){
      if(*p == '\0'){
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if(got_null){
    return 0;
  } else {
    return -1;
  }
}

// Handle a page fault at virtual address va in page table pagetable.
// read != 0 means a load fault, read == 0 means a store fault.
// Returns the physical address of the resolved page, or 0 if the
// fault cannot be handled (bad address, permission, or out of memory).
uint64
vmfault(pagetable_t pagetable, uint64 va, int read)
{
  struct proc *p = myproc();
  uint64 pageva;
  pte_t *pte;
  uint64 mem;

  if(va >= MAXVA)
    return 0;
  pageva = PGROUNDDOWN(va);

  // 已经映射的页仍发生 fault：只可能是写时复制页上的写访问。
  pte = walk(pagetable, pageva, 0);
  if(pte != 0 && (*pte & PTE_V)){
    if(!read && (*pte & PTE_COW) != 0)
      return cowalloc(pte);
    return 0;
  }

  // mmap 区域：检查 VMA 权限并按需装入文件页。
  // va 不在任何 VMA 内时 mmap_fault 返回 0，继续走堆的路径。
  mem = mmap_fault(pagetable, pageva, read);
  if(mem != 0)
    return mem;

  // lazy sbrk 分配的堆页（va < p->sz）。
  if(pageva >= p->sz)
    return 0;
  if(ismapped(pagetable, pageva))
    return 0;

  mem = (uint64)kalloc();
  if(mem == 0)
    return 0;
  memset((void*)mem, 0, PGSIZE);
  if(mappages(pagetable, pageva, PGSIZE, mem, PTE_R|PTE_W|PTE_U) != 0){
    kfree((void*)mem);
    return 0;
  }
  return mem;
}

int
ismapped(pagetable_t pagetable, uint64 va)
{
  pte_t *pte = walk(pagetable, va, 0);
  if(pte == 0)
    return 0;
  return (*pte & PTE_V) != 0;
}

// ---- 任务一：内核超级页 (2MiB)、PTE 查询与页表打印 ----

static int
pte_is_leaf(pte_t pte)
{
  return (pte & (PTE_R | PTE_W | PTE_X)) != 0;
}

// 返回映射 va 的 level-1 PTE 指针（alloc!=0 时按需分配 level-1 页表页）。
// 遇到 level-2 叶子（1GiB 页，本内核不使用）返回 0。
static pte_t *
superwalk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)
    panic("superwalk");

  pte_t *l2pte = &pagetable[PX(2, va)];
  if(*l2pte & PTE_V){
    if(pte_is_leaf(*l2pte))
      return 0;
    pagetable = (pagetable_t)PTE2PA(*l2pte);
  } else {
    if(!alloc)
      return 0;
    pagetable = (pagetable_t)kalloc();
    if(pagetable == 0)
      return 0;
    memset(pagetable, 0, PGSIZE);
    *l2pte = PA2PTE(pagetable) | PTE_V;
  }
  return &pagetable[PX(1, va)];
}

// 在 level-1 建立叶子 PTE：一个 PTE 覆盖 2MiB 物理区域。
static int
kvm_supermappage(pagetable_t kpgtbl, uint64 va, uint64 pa, int perm)
{
  if((va % SUPERPGSIZE) != 0 || (pa % SUPERPGSIZE) != 0)
    return -1;

  pte_t *pte = superwalk(kpgtbl, va, 1);
  if(pte == 0)
    return -1;
  if(*pte & PTE_V)
    panic("kvm_supermappage: remap");

  *pte = PA2PTE(pa) | perm | PTE_V;
  return 0;
}

// 内核页表专用映射：va 与 pa 均 2MiB 对齐且剩余空间不小于 2MiB 时
// 用 2MiB 超级页；不满足的对齐首尾部分回退到 4KiB 页逐页映射。
// 用户页表仍由 mappages() 逐页映射，不受影响。
static void
kvm_mappages(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  while(sz > 0){
    if((va % SUPERPGSIZE) == 0 && (pa % SUPERPGSIZE) == 0 &&
       sz >= SUPERPGSIZE){
      if(kvm_supermappage(kpgtbl, va, pa, perm) != 0)
        panic("kvmmap");
      va += SUPERPGSIZE;
      pa += SUPERPGSIZE;
      sz -= SUPERPGSIZE;
    } else {
      if(mappages(kpgtbl, va, PGSIZE, pa, perm) != 0)
        panic("kvmmap");
      va += PGSIZE;
      pa += PGSIZE;
      sz -= PGSIZE;
    }
  }
}

// 返回用户页表中 va 对应的 PTE 指针；未映射返回 0。
pte_t *
pgpte(pagetable_t pagetable, uint64 va)
{
  if(va >= MAXVA)
    return 0;
  pte_t *pte = walk(pagetable, va, 0);
  if(pte == 0 || (*pte & PTE_V) == 0)
    return 0;
  return pte;
}

static void
vmprintwalk(pagetable_t pagetable, int level, uint64 va_prefix)
{
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) == 0)
      continue;

    uint64 va = va_prefix | ((uint64)i << PXSHIFT(level));
    uint64 pa = PTE2PA(pte);

    for(int depth = 0; depth < 3 - level; depth++)
      printf(" ..");
    printf("%p: pte %p pa %p\n",
           (void *)va, (void *)pte, (void *)pa);

    if(level > 0 && !pte_is_leaf(pte))
      vmprintwalk((pagetable_t)pa, level - 1, va);
  }
}

// 打印页表的三级树形结构：每深一级多一个 " .." 缩进。
void
vmprint(pagetable_t pagetable)
{
  printf("page table %p\n", (void *)pagetable);
  vmprintwalk(pagetable, 2, 0);
}

// 统计内核页表中 2MiB 超级页（level-1 叶子 PTE）的数量。
int
ksupercount(void)
{
  int count = 0;

  if(kernel_pagetable == 0)
    return 0;
  for(int i = 0; i < 512; i++){
    pte_t pte = kernel_pagetable[i];
    if((pte & PTE_V) && !pte_is_leaf(pte)){
      pagetable_t l1 = (pagetable_t)PTE2PA(pte);
      for(int j = 0; j < 512; j++){
        pte_t p1 = l1[j];
        if((p1 & PTE_V) && pte_is_leaf(p1))
          count++;
      }
    }
  }
  return count;
}
