#include "allocator.h"
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <sys/mman.h>


namespace alloc {

namespace {

// ---------- Constants ----------
constexpr std::size_t ALIGNMENT = 16;

constexpr std::size_t WSIZE = sizeof(std::size_t);  // 8 on 64-bit
constexpr std::size_t DSIZE = 2 * WSIZE;            // 16 on 64-bit

constexpr std::size_t HEAP_SIZE = 64 * 1024 * 1024; // 64 MiB

// Minimum free block must hold: header + footer + prev + next.
constexpr std::size_t MIN_FREE_BLOCK_SIZE = DSIZE + 2 * sizeof(void*);

// ---------- Global heap state ----------
std::uint8_t* g_heap_lo = nullptr;
std::uint8_t* g_heap_hi = nullptr;

// Points to the prologue "payload" (in this layout it's the prologue footer).
std::uint8_t* g_heap_listp = nullptr;

// Explicit free list head: points to payload of a free block.
std::uint8_t* g_free_list_head = nullptr;

// ---------- Small utilities ----------
inline std::size_t align_up(std::size_t x) {
  return (x + (ALIGNMENT - 1)) & ~(ALIGNMENT - 1);
}

inline std::size_t pack(std::size_t size, bool alloc) {
  return size | (alloc ? 1ULL : 0ULL);
}

inline std::size_t get(const void* p) {
  return *reinterpret_cast<const std::size_t*>(p);
}

inline void put(void* p, std::size_t val) {
  *reinterpret_cast<std::size_t*>(p) = val;
}

inline std::size_t get_size(const void* p) {
  return get(p) & ~(ALIGNMENT - 1); // clear low 4 bits
}

inline bool get_alloc(const void* p) {
  return (get(p) & 0x1) != 0;
}

// ---------- Pointer arithmetic for heap layout ----------
// Given a block payload pointer bp, compute header/footer pointers.
inline std::uint8_t* hdrp(std::uint8_t* bp) {
  return bp - WSIZE;
}

inline std::uint8_t* ftrp(std::uint8_t* bp) {
  return bp + get_size(hdrp(bp)) - DSIZE;
}

inline std::uint8_t* next_blkp(std::uint8_t* bp) {
  return bp + get_size(hdrp(bp));
}

inline std::uint8_t* prev_blkp(std::uint8_t* bp) {
  std::uint8_t* prev_footer = bp - DSIZE;
  std::size_t prev_size = get_size(prev_footer);
  return bp - prev_size;
}

// ---------- Explicit free list helpers ----------
// Free block payload layout: [prev_free][next_free]...
inline std::uint8_t** prev_free_ptr(std::uint8_t* free_bp) {
  return reinterpret_cast<std::uint8_t**>(free_bp);
}

inline std::uint8_t** next_free_ptr(std::uint8_t* free_bp) {
  return reinterpret_cast<std::uint8_t**>(free_bp + sizeof(void*));
}

inline std::uint8_t* get_prev_free(std::uint8_t* free_bp) {
  return *prev_free_ptr(free_bp);
}

inline std::uint8_t* get_next_free(std::uint8_t* free_bp) {
  return *next_free_ptr(free_bp);
}

inline void set_prev_free(std::uint8_t* free_bp, std::uint8_t* prev) {
  *prev_free_ptr(free_bp) = prev;
}

inline void set_next_free(std::uint8_t* free_bp, std::uint8_t* next) {
  *next_free_ptr(free_bp) = next;
}

inline bool in_heap(const std::uint8_t* p) {
  return p >= g_heap_lo && p < g_heap_hi;
}

void free_list_insert(std::uint8_t* free_bp) {
  set_prev_free(free_bp, nullptr);
  set_next_free(free_bp, g_free_list_head);
  if (g_free_list_head != nullptr) {
    set_prev_free(g_free_list_head, free_bp);
  }
  g_free_list_head = free_bp;
}

void free_list_remove(std::uint8_t* free_bp) {
  std::uint8_t* prev = get_prev_free(free_bp);
  std::uint8_t* next = get_next_free(free_bp);

  if (prev != nullptr) {
    set_next_free(prev, next);
  } else {
    g_free_list_head = next;
  }

  if (next != nullptr) {
    set_prev_free(next, prev);
  }

  set_prev_free(free_bp, nullptr);
  set_next_free(free_bp, nullptr);
}

// ---------- Part 3: find-fit + place + splitting ----------

// First-fit search on explicit free list.
std::uint8_t* find_fit(std::size_t asize) {
  for (std::uint8_t* cur = g_free_list_head; cur != nullptr; cur = get_next_free(cur)) {
    std::size_t csize = get_size(hdrp(cur));
    if (csize >= asize) {
      return cur; // payload pointer of a free block
    }
  }
  return nullptr;
}

// Place an allocated block of size asize into the free block bp.
// Split if the remainder can form a valid free block.
void place(std::uint8_t* bp, std::size_t asize) {
  std::size_t csize = get_size(hdrp(bp));

  // bp is currently a free block in the free list
  free_list_remove(bp);

  std::size_t remainder = csize - asize;

  if (remainder >= MIN_FREE_BLOCK_SIZE) {
    // 1) Write allocated block header/footer (front part)
    put(hdrp(bp), pack(asize, true));
    put(ftrp(bp), pack(asize, true));

    // 2) Create a new free block from the remainder
    std::uint8_t* nbp = next_blkp(bp); // payload pointer of next block
    put(hdrp(nbp), pack(remainder, false));
    put(ftrp(nbp), pack(remainder, false));

    // Init free list pointers in the new free block payload
    set_prev_free(nbp, nullptr);
    set_next_free(nbp, nullptr);

    // Insert remainder block into free list
    free_list_insert(nbp);
  } else {
    // Allocate the entire free block (no split)
    put(hdrp(bp), pack(csize, true));
    put(ftrp(bp), pack(csize, true));
  }
}

// Coalesce free block bp with adjacent free blocks if possible.
// Returns the payload pointer of the coalesced block.
std::uint8_t* coalesce(std::uint8_t* bp) {
  bool prev_alloc = get_alloc(hdrp(prev_blkp(bp)));
  bool next_alloc = get_alloc(hdrp(next_blkp(bp)));
  std::size_t size = get_size(hdrp(bp));

  if (prev_alloc && next_alloc) {
    // Case 1: no neighbors free
  } else if (prev_alloc && !next_alloc) {
    // Case 2: merge with next
    std::uint8_t* nbp = next_blkp(bp);
    free_list_remove(nbp);
    size += get_size(hdrp(nbp));

    put(hdrp(bp), pack(size, false));
    put(ftrp(bp), pack(size, false));
  } else if (!prev_alloc && next_alloc) {
    // Case 3: merge with prev
    std::uint8_t* pbp = prev_blkp(bp);
    free_list_remove(pbp);
    size += get_size(hdrp(pbp));

    put(hdrp(pbp), pack(size, false));
    put(ftrp(pbp), pack(size, false));
    bp = pbp;
  } else {
    // Case 4: merge with both prev and next
    std::uint8_t* pbp = prev_blkp(bp);
    std::uint8_t* nbp = next_blkp(bp);
    free_list_remove(pbp);
    free_list_remove(nbp);

    size += get_size(hdrp(pbp)) + get_size(hdrp(nbp));

    put(hdrp(pbp), pack(size, false));
    put(ftrp(pbp), pack(size, false));
    bp = pbp;
  }

  // Insert the final coalesced block into free list.
  free_list_insert(bp);
  return bp;
}


}  // namespace

bool mm_init() {
  void* region = mmap(nullptr, HEAP_SIZE, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (region == MAP_FAILED) {
    return false;
  }

  g_heap_lo = reinterpret_cast<std::uint8_t*>(region);
  g_heap_hi = g_heap_lo + HEAP_SIZE;

  // [padding][prologue hdr][prologue ftr][initial free block][epilogue hdr]
  std::uint8_t* p = g_heap_lo;

  put(p, 0);
  p += WSIZE;

  put(p, pack(DSIZE, true)); // prologue header
  p += WSIZE;

  put(p, pack(DSIZE, true)); // prologue footer
  g_heap_listp = p;
  p += WSIZE;                // move to first real block header

  std::size_t remaining = static_cast<std::size_t>(g_heap_hi - p);
  if (remaining < MIN_FREE_BLOCK_SIZE + WSIZE) {
    return false;
  }

  std::size_t free_block_size = align_up(remaining - WSIZE);
  if (free_block_size < MIN_FREE_BLOCK_SIZE) {
    return false;
  }

  // initial big free block
  put(p, pack(free_block_size, false));
  std::uint8_t* free_bp = p + WSIZE;

  set_prev_free(free_bp, nullptr);
  set_next_free(free_bp, nullptr);

  put(p + free_block_size - WSIZE, pack(free_block_size, false));

  // epilogue
  put(p + free_block_size, pack(0, true));

  g_free_list_head = nullptr;
  free_list_insert(free_bp);

  return true;
}

void* mm_malloc(std::size_t size) {
  if (size == 0) return nullptr;

  // Lazy init (optional safety)
  if (g_heap_lo == nullptr) {
    if (!mm_init()) return nullptr;
  }

  // Adjust block size to include overhead and alignment.
  std::size_t asize = align_up(size + DSIZE);

  // Find a fit in the explicit free list.
  std::uint8_t* bp = find_fit(asize);
  if (bp == nullptr) {
    // No heap extension in this simplified version yet.
    return nullptr;
  }

  // Place the block (may split).
  place(bp, asize);

  // Return payload pointer to the caller.
  return bp;
}

void mm_free(void* ptr) {
  if (ptr == nullptr) return;

  std::uint8_t* bp = reinterpret_cast<std::uint8_t*>(ptr);
  std::size_t size = get_size(hdrp(bp));

  // Mark the block as free in header/footer.
  put(hdrp(bp), pack(size, false));
  put(ftrp(bp), pack(size, false));

  // Coalesce and insert into free list.
  coalesce(bp);
}


void* mm_realloc(void* ptr, std::size_t size) {
  // Case 1: realloc(nullptr, size) == malloc(size)
  if (ptr == nullptr) {
    return mm_malloc(size);
  }

  // Case 2: realloc(ptr, 0) == free(ptr) and return nullptr
  if (size == 0) {
    mm_free(ptr);
    return nullptr;
  }

  std::uint8_t* bp = reinterpret_cast<std::uint8_t*>(ptr);

  std::size_t old_bsize = get_size(hdrp(bp));      // total block size
  std::size_t old_psize = old_bsize - DSIZE;       // old payload capacity
  std::size_t new_asize = align_up(size + DSIZE);  // new total block size

  // Case 3: shrinking or same size (try in-place)
  if (new_asize <= old_bsize) {
    std::size_t remainder = old_bsize - new_asize;
    if (remainder >= MIN_FREE_BLOCK_SIZE) {
      // Split: allocated front, free remainder
      put(hdrp(bp), pack(new_asize, true));
      put(ftrp(bp), pack(new_asize, true));

      std::uint8_t* nbp = next_blkp(bp);
      put(hdrp(nbp), pack(remainder, false));
      put(ftrp(nbp), pack(remainder, false));

      set_prev_free(nbp, nullptr);
      set_next_free(nbp, nullptr);

      // Coalesce remainder with its neighbors and insert into free list
      coalesce(nbp);
    }
    return bp;
  }

  // Case 4: try to expand in place by consuming next free block
  std::uint8_t* nbp = next_blkp(bp);
  if (!get_alloc(hdrp(nbp))) {
    std::size_t next_size = get_size(hdrp(nbp));
    std::size_t combined = old_bsize + next_size;

    if (combined >= new_asize) {
      // Remove next block from free list before merging
      free_list_remove(nbp);

      std::size_t remainder = combined - new_asize;

      if (remainder >= MIN_FREE_BLOCK_SIZE) {
        // Allocate front part, leave remainder as a new free block
        put(hdrp(bp), pack(new_asize, true));
        put(ftrp(bp), pack(new_asize, true));

        std::uint8_t* rbp = next_blkp(bp);
        put(hdrp(rbp), pack(remainder, false));
        put(ftrp(rbp), pack(remainder, false));

        set_prev_free(rbp, nullptr);
        set_next_free(rbp, nullptr);

        coalesce(rbp);
      } else {
        // Allocate the entire combined block
        put(hdrp(bp), pack(combined, true));
        put(ftrp(bp), pack(combined, true));
      }
      return bp;
    }
  }

  // Case 5: cannot expand in place -> allocate-copy-free
  void* newp = mm_malloc(size);
  if (newp == nullptr) {
    return nullptr;
  }

  std::size_t copy_sz = std::min(old_psize, size);
  std::memcpy(newp, bp, copy_sz);

  mm_free(bp);
  return newp;
}


bool mm_checkheap() {
  if (g_heap_lo == nullptr || g_heap_hi == nullptr || g_heap_listp == nullptr) {
    return false;
  }

  // Check prologue
  std::uint8_t* pro_hdr = g_heap_listp - WSIZE;
  std::uint8_t* pro_ftr = g_heap_listp;
  if (get_size(pro_hdr) != DSIZE || !get_alloc(pro_hdr)) return false;
  if (get_size(pro_ftr) != DSIZE || !get_alloc(pro_ftr)) return false;

  // Walk blocks
  std::uint8_t* bp = next_blkp(g_heap_listp);
  int free_blocks_in_heap = 0;

  while (true) {
    std::uint8_t* h = hdrp(bp);
    std::size_t sz = get_size(h);
    bool alloc = get_alloc(h);

    if (!in_heap(h)) return false;

    if (sz == 0) {
      if (!alloc) return false;
      break;
    }

    // 16B alignment check
    if (reinterpret_cast<std::uintptr_t>(bp) % ALIGNMENT != 0) return false;

    // header/footer match
    std::uint8_t* f = ftrp(bp);
    if (!in_heap(f)) return false;
    if (get(h) != get(f)) return false;

    if (!alloc) free_blocks_in_heap++;

    // No two consecutive free blocks should exist after coalescing.
    if (!alloc) {
      std::uint8_t* nbp = next_blkp(bp);
      if (get_size(hdrp(nbp)) != 0 && !get_alloc(hdrp(nbp))) {
        return false;
      }
    }

    bp = next_blkp(bp);
  }




  // Check free list
  int free_blocks_in_list = 0;
  for (std::uint8_t* cur = g_free_list_head; cur != nullptr; cur = get_next_free(cur)) {
    if (!in_heap(cur)) return false;
    if (get_alloc(hdrp(cur))) return false;
    free_blocks_in_list++;
    if (free_blocks_in_list > free_blocks_in_heap + 2) return false;
  }

  return true;
}

}  // namespace alloc
