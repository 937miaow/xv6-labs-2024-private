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
#ifdef LAB_PGTBL
void sfreerange(void *pa_start, void *pa_end);
#endif

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

// --- ADD START ---
#ifdef LAB_PGTBL
struct
{
  struct spinlock lock;
  struct run *freelist;
} skmem;
#endif
// --- ADD END --


void
kinit()
{
  initlock(&kmem.lock, "kmem");
#ifdef LAB_PGTBL
  initlock(&skmem.lock, "skmem");
  char *super_start = (char *)SUPERPGROUNDUP((uint64)end);
  char *super_end = super_start + (8 * SUPERPGSIZE); // 16MB pool

  freerange(end, (void *)super_start);
  freerange(super_end, (void *)PHYSTOP);
  sfreerange(super_start, super_end);
#endif
#ifndef LAB_PGTBL
  freerange(end, (void*)PHYSTOP);
#endif
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// --- ADD START ---
#ifdef LAB_PGTBL
void sfreerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char *)SUPERPGROUNDUP((uint64)pa_start);
  for (; p + SUPERPGSIZE <= (char *)pa_end; p += SUPERPGSIZE)
    superfree(p);
}
#endif
// --- ADD END --

// Free the page of physical memory pointed at by pa,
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

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// --- ADD START ---
#ifdef LAB_PGTBL
void superfree(void *pa){
  struct run *r;

  if (((uint64)pa % SUPERPGSIZE) != 0 || (char *)pa < end || (uint64)pa >= PHYSTOP)
    panic("superfree");

  memset(pa, 1, SUPERPGSIZE);

  r = (struct run *)pa;
  acquire(&skmem.lock);
  r->next = skmem.freelist;
  skmem.freelist = r;
  release(&skmem.lock);
}
#endif
// --- ADD END --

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

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}

// --- ADD START ---
#ifdef LAB_PGTBL
void *superalloc(void){
  struct run *r;

  acquire(&skmem.lock);
  r = skmem.freelist;
  if (r)
    skmem.freelist = r->next;
  release(&skmem.lock);

  if (r)
    memset((char *)r, 5, SUPERPGSIZE);
  return (void *)r;
}
#endif
// --- ADD END ---