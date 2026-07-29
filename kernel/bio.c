// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

#define NBUCKET 13

struct bucket {
  struct spinlock lock;
  struct buf head;
};

struct {
  struct spinlock lock;          // 串行化跨桶窃取
  struct buf buf[NBUF];
  struct bucket bucket[NBUCKET];
} bcache;

static inline int
bhash(uint blockno)
{
  return blockno % NBUCKET;
}

static void
bremove(struct buf *b)
{
  b->next->prev = b->prev;
  b->prev->next = b->next;
}

static void
badd_head(struct bucket *buk, struct buf *b)
{
  b->next = buk->head.next;
  b->prev = &buk->head;
  buk->head.next->prev = b;
  buk->head.next = b;
}

void
binit(void)
{
  struct buf *b;
  int i;

  initlock(&bcache.lock, "bcache");
  for (i = 0; i < NBUCKET; i++) {
    initlock(&bcache.bucket[i].lock, "bcache.bucket");
    bcache.bucket[i].head.prev = &bcache.bucket[i].head;
    bcache.bucket[i].head.next = &bcache.bucket[i].head;
  }

  // 全部挂到 bucket 0，保证初始 blockno==0 时也满足「块只在 hash(blockno) 桶」
  for (b = bcache.buf; b < bcache.buf + NBUF; b++) {
    b->dev = 0;
    b->blockno = 0;
    b->valid = 0;
    b->refcnt = 0;
    b->timestamp = 0;
    initsleeplock(&b->lock, "buffer");
    badd_head(&bcache.bucket[0], b);
  }
}

// 调用方必须已持有 buk 锁
static struct buf *
bget_lookup(struct bucket *buk, uint dev, uint blockno)
{
  struct buf *b;
  for (b = buk->head.next; b != &buk->head; b = b->next) {
    if (b->dev == dev && b->blockno == blockno)
      return b;
  }
  return 0;
}

// 在已持有的桶中找 LRU 空闲 buffer
static struct buf *
bget_lru_in_bucket(struct bucket *buk)
{
  struct buf *b, *victim = 0;
  for (b = buk->head.next; b != &buk->head; b = b->next) {
    if (b->refcnt == 0 && (victim == 0 || b->timestamp < victim->timestamp))
      victim = b;
  }
  return victim;
}

// 在持有桶锁的情况下，把 victim 改成 (dev,blockno)
static void
bget_reuse(struct buf *victim, uint dev, uint blockno)
{
  victim->dev = dev;
  victim->blockno = blockno;
  victim->valid = 0;
  victim->refcnt = 1;
  victim->timestamp = ticks;
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
//
// 关键不变量：每个磁盘块最多一个缓存副本，且只挂在 hash(blockno) 桶中。
// 因此「查找未命中 + 在本桶分配」必须在同一把桶锁下原子完成。
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b, *victim;
  int idx = bhash(blockno);
  struct bucket *buk = &bcache.bucket[idx];

  // —— 快路径 / 本桶分配：只拿本桶锁 ——
  acquire(&buk->lock);

  b = bget_lookup(buk, dev, blockno);
  if (b) {
    b->refcnt++;
    release(&buk->lock);
    acquiresleep(&b->lock);
    return b;
  }

  // 未命中：优先在本桶回收（与查找同属临界区，保证不双缓存）
  victim = bget_lru_in_bucket(buk);
  if (victim) {
    bget_reuse(victim, dev, blockno);
    release(&buk->lock);
    acquiresleep(&victim->lock);
    return victim;
  }

  release(&buk->lock);

  // —— 本桶没有空闲：在 bcache.lock 下跨桶窃取 ——
  acquire(&bcache.lock);
  acquire(&buk->lock);

  // 双检：等待全局锁期间可能已有人装入或本桶又有了空闲
  b = bget_lookup(buk, dev, blockno);
  if (b) {
    b->refcnt++;
    release(&buk->lock);
    release(&bcache.lock);
    acquiresleep(&b->lock);
    return b;
  }

  victim = bget_lru_in_bucket(buk);
  if (victim) {
    bget_reuse(victim, dev, blockno);
    release(&buk->lock);
    release(&bcache.lock);
    acquiresleep(&victim->lock);
    return victim;
  }

  // 仍持有 buk 锁 + bcache.lock；从其他桶按时间戳选 LRU
  // 锁顺序：已持有 idx，再获取其他桶锁时若 j < idx 会违反顺序。
  // 因此先放下 buk，按编号从小到大拿齐所需锁。
  release(&buk->lock);

  for (;;) {
    struct buf *best = 0;
    int best_bucket = -1;

    for (int j = 0; j < NBUCKET; j++) {
      if (j == idx)
        continue;
      struct bucket *bj = &bcache.bucket[j];
      acquire(&bj->lock);
      struct buf *c = bget_lru_in_bucket(bj);
      if (c && (best == 0 || c->timestamp < best->timestamp)) {
        best = c;
        best_bucket = j;
      }
      release(&bj->lock);
    }

    if (best == 0) {
      release(&bcache.lock);
      panic("bget: no buffers");
    }

    // 按桶编号顺序加锁，避免死锁
    int j = best_bucket;
    if (j < idx) {
      acquire(&bcache.bucket[j].lock);
      acquire(&buk->lock);
    } else {
      acquire(&buk->lock);
      acquire(&bcache.bucket[j].lock);
    }

    // 再次确认：目标块是否已出现；victim 是否仍空闲
    b = bget_lookup(buk, dev, blockno);
    if (b) {
      b->refcnt++;
      release(&bcache.bucket[j].lock);
      release(&buk->lock);
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }

    // best 可能已不再空闲，或不在 j 桶（只可能被其他持 bcache.lock 者移动，而我们正持有）
    if (best->refcnt != 0) {
      release(&bcache.bucket[j].lock);
      release(&buk->lock);
      continue;
    }

    // 本桶或许又有了空闲，优先用本桶，避免无谓迁移
    victim = bget_lru_in_bucket(buk);
    if (victim) {
      release(&bcache.bucket[j].lock);
      bget_reuse(victim, dev, blockno);
      release(&buk->lock);
      release(&bcache.lock);
      acquiresleep(&victim->lock);
      return victim;
    }

    // 从 j 桶摘除，挂入本桶，改身份（全程持两把桶锁）
    bremove(best);
    bget_reuse(best, dev, blockno);
    badd_head(buk, best);

    release(&bcache.bucket[j].lock);
    release(&buk->lock);
    release(&bcache.lock);
    acquiresleep(&best->lock);
    return best;
  }
}

struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  // refcnt 仍 >= 1，身份不会被换出；先放 sleeplock 再拿桶锁
  releasesleep(&b->lock);

  struct bucket *buk = &bcache.bucket[bhash(b->blockno)];
  acquire(&buk->lock);
  b->refcnt--;
  if (b->refcnt == 0)
    b->timestamp = ticks;
  release(&buk->lock);
}

void
bpin(struct buf *b)
{
  struct bucket *buk = &bcache.bucket[bhash(b->blockno)];
  acquire(&buk->lock);
  b->refcnt++;
  release(&buk->lock);
}

void
bunpin(struct buf *b)
{
  struct bucket *buk = &bcache.bucket[bhash(b->blockno)];
  acquire(&buk->lock);
  b->refcnt--;
  release(&buk->lock);
}
