# Custom C++ Memory Allocator (Explicit Free List)

An educational heap allocator implemented in C++ to demonstrate systems fundamentals: **on-heap block metadata**, **explicit free-list management**, **block splitting**, **coalescing**, and **`realloc` semantics**, verified via **heap invariant checking**, **randomized stress testing**, and **Valgrind**.

This project is intended for learning and portfolio demonstration. It is **not** a production allocator and does not aim to outperform system allocators.

---

## Features

- On-heap **headers and footers** (boundary tags) storing packed metadata
- **16-byte alignment**
- Packed metadata: *(block size + allocation bit)* stored in one `size_t`
- **Explicit doubly-linked free list** stored inside **free block payload**
- **First-fit** placement policy
- **Block splitting** on allocation to reduce internal fragmentation
- **Coalescing** on free to reduce external fragmentation
- `mm_realloc` supports:
  - `realloc(nullptr, n)` → `malloc(n)`
  - `realloc(p, 0)` → `free(p)` and returns `nullptr`
  - shrink in place (optional split)
  - expand in place by consuming the next free block (when possible)
  - fallback allocate-copy-free
- `mm_checkheap()` validates structural invariants after operations
- Randomized stress test validates data preservation across `realloc`
- Verified with **Valgrind: 0 errors**

---
