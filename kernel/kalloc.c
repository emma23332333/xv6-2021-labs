// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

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

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

// 每个物理页的引用计数（通过 pa/PGSIZE 索引）
#define REFCNT_SIZE (PHYSTOP / PGSIZE)
int refcount[REFCNT_SIZE];
struct spinlock refcnt_lock;

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  initlock(&refcnt_lock, "refcnt");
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

// Free the page of physical memory pointed at by v,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // 减少引用计数；只有当减到0时才真正释放
  // 如果引用计数已经是 0，说明是初始化阶段（freerange）直接释放
  acquire(&refcnt_lock);
  int idx = (uint64)pa / PGSIZE;
  int should_free;
  if(refcount[idx] == 0){
    // 初始化阶段，直接释放
    should_free = 1;
  } else {
    refcount[idx]--;
    should_free = (refcount[idx] == 0);
  }
  release(&refcnt_lock);

  if(!should_free)
    return;

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if(r) {
    memset((char*)r, 5, PGSIZE); // fill with junk
    // 设置引用计数为 1
    acquire(&refcnt_lock);
    refcount[(uint64)r / PGSIZE] = 1;
    release(&refcnt_lock);
  }
  return (void*)r;
}

// 增加物理页的引用计数
void
krefinc(void *pa)
{
  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("krefinc");

  acquire(&refcnt_lock);
  refcount[(uint64)pa / PGSIZE]++;
  release(&refcnt_lock);
}

// 获取物理页的引用计数
int
kgetref(void *pa)
{
  int n;
  acquire(&refcnt_lock);
  n = refcount[(uint64)pa / PGSIZE];
  release(&refcnt_lock);
  return n;
}