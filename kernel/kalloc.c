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
} kmem[NCPU];

void
kinit()
{
  for (int i = 0; i < NCPU; i++) {
    initlock(&kmem[i].lock, "kmem");
  }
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

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  push_off();
  int id = cpuid();
  acquire(&kmem[id].lock);
  r->next = kmem[id].freelist;
  kmem[id].freelist = r;
  release(&kmem[id].lock);
  pop_off();
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  push_off();
  int id = cpuid();
  acquire(&kmem[id].lock);
  r = kmem[id].freelist;
  if(r) {
    kmem[id].freelist = r->next;
    release(&kmem[id].lock);
    pop_off();
  } else {
    // 当前CPU空闲链表为空，从其他CPU窃取
    release(&kmem[id].lock);
    for (int i = 0; i < NCPU; i++) {
      int steal_id = (id + 1 + i) % NCPU;
      if (steal_id == id) continue;
      acquire(&kmem[steal_id].lock);
      struct run *steal = kmem[steal_id].freelist;
      if (steal) {
        // 窃取一半空闲页面：从 victim 取走前半部分
        int count = 0;
        struct run *p = steal;
        while (p) {
          count++;
          p = p->next;
        }
        int half = count / 2;
        if (half == 0) {
          // 只有一个页面，直接取走第一个
          kmem[steal_id].freelist = steal->next;
        } else {
          // 找到中点，分裂链表
          struct run *prev = 0;
          struct run *cur = steal;
          for (int j = 0; j < half; j++) {
            prev = cur;
            cur = cur->next;
          }
          prev->next = 0;
          kmem[steal_id].freelist = cur;
        }
        release(&kmem[steal_id].lock);
        // 将窃取的一半移到当前CPU
        acquire(&kmem[id].lock);
        kmem[id].freelist = steal;
        r = kmem[id].freelist;
        if (r) {
          kmem[id].freelist = r->next;
        }
        release(&kmem[id].lock);
        pop_off();
        if(r)
          memset((char*)r, 5, PGSIZE);
        return (void*)r;
      }
      release(&kmem[steal_id].lock);
    }
    pop_off();
  }

  if(r)
    memset((char*)r, 5, PGSIZE);
  return (void*)r;
}