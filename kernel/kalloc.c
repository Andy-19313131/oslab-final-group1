// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.
//
// 任务一：多核内存分配器 —— 每个 CPU 一条独立空闲链表 + 窃取；
// 同时保留任务四的物理页引用计数，用于 fork 时的写时复制(COW)。

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

// 每个 CPU 一个空闲链表。锁名都以 "kmem" 开头，
// 这样 statistics 设备里的锁竞争统计才会把它们计入 tot=。
struct {
  struct spinlock lock;
  struct run *freelist;
} kmem[NCPU];

// 每个物理页的引用计数，下标为 (pa - KERNBASE) / PGSIZE。
// 0 表示页在空闲链表中或尚未交给任何使用者。
// 多核下用原子指令修改（见 kaddref / kfree），不需要全局锁。
static int pageref[(PHYSTOP - KERNBASE) / PGSIZE];

static int
paindex(void *pa)
{
  return (int)(((uint64)pa - KERNBASE) / PGSIZE);
}

void
kinit(void)
{
  for(int i = 0; i < NCPU; i++)
    initlock(&kmem[i].lock, "kmem");
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Release the reference held on the physical page pa.
// The page returns to the current CPU's free list only when
// its last reference is dropped.
void
kfree(void *pa)
{
  struct run *r;
  int idx, old, c;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // 原子地减少引用计数：还有其它页表项引用该页（COW 或共享映射）时直接返回。
  idx = paindex(pa);
  old = __sync_fetch_and_sub(&pageref[idx], 1);
  if(old > 1)
    return;
  if(old < 1)
    pageref[idx] = 0;   // 理论上不应发生（重复释放），保持计数不为负

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);
  r = (struct run*)pa;

  // 释放到当前 CPU 的空闲链表，减少跨核竞争。
  push_off();
  c = cpuid();
  acquire(&kmem[c].lock);
  r->next = kmem[c].freelist;
  kmem[c].freelist = r;
  release(&kmem[c].lock);
  pop_off();
}

// Add one reference to an already allocated page
// (e.g. a page shared between parent and child after fork).
void
kaddref(void *pa)
{
  int idx;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kaddref");

  idx = paindex(pa);
  if(__sync_fetch_and_add(&pageref[idx], 1) < 1)
    panic("kaddref");
}

// Pop one page from CPU id's free list.
static struct run *
kalloc_local(int id)
{
  struct run *r;

  acquire(&kmem[id].lock);
  r = kmem[id].freelist;
  if(r)
    kmem[id].freelist = r->next;
  release(&kmem[id].lock);
  return r;
}

// 本地链表为空时，从其它 CPU 的空闲链表偷取一页。
// 此时不持有任何 kmem 锁，因此不会形成双锁环路。
static struct run *
steal_one_page(int id)
{
  struct run *r;

  for(int step = 1; step < NCPU; step++){
    int victim = (id + step) % NCPU;
    r = kalloc_local(victim);
    if(r)
      return r;
  }
  return 0;
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;
  int id;

  push_off();
  id = cpuid();
  r = kalloc_local(id);
  if(r == 0)
    r = steal_one_page(id);
  pop_off();

  if(r){
    pageref[paindex(r)] = 1;
    memset((char*)r, 5, PGSIZE); // fill with junk
  }
  return (void*)r;
}

// 统计所有 CPU 空闲链表中的空闲页总字节数（sysinfo 使用）。
uint64
freemem(void)
{
  uint64 n = 0;

  for(int c = 0; c < NCPU; c++){
    acquire(&kmem[c].lock);
    for(struct run *r = kmem[c].freelist; r; r = r->next)
      n++;
    release(&kmem[c].lock);
  }
  return n * PGSIZE;
}
