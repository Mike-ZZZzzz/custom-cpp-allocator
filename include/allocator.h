#pragma once

#include <cstddef>

// Keep comments in English.

namespace alloc {

// Initialize internal heap structures (prologue/epilogue, free list, etc.).
// Return true on success, false on failure.
bool mm_init();

// Allocate at least `size` bytes, aligned to 16 bytes.
void* mm_malloc(std::size_t size);

// Free a block previously returned by mm_malloc/mm_realloc.
void mm_free(void* ptr);

// Reallocate to at least `size` bytes (may move).
void* mm_realloc(void* ptr, std::size_t size);

// Optional: heap consistency checker for debugging.
bool mm_checkheap();

}  // namespace alloc
