#include "allocator.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <vector>

// Keep comments in English.

struct LiveBlock {
  void* p;
  std::size_t sz;
  std::uint8_t pat;
};

static bool is_aligned_16(void* p) {
  return (reinterpret_cast<std::uintptr_t>(p) % 16) == 0;
}

static void fill_pattern(LiveBlock& b) {
  std::memset(b.p, b.pat, b.sz);
}

static bool check_pattern(const LiveBlock& b) {
  const std::uint8_t* x = reinterpret_cast<const std::uint8_t*>(b.p);
  for (std::size_t i = 0; i < b.sz; i++) {
    if (x[i] != b.pat) return false;
  }
  return true;
}

int main() {
  if (!alloc::mm_init()) {
    std::cerr << "mm_init failed\n";
    return 1;
  }
  if (!alloc::mm_checkheap()) {
    std::cerr << "mm_checkheap failed after init\n";
    return 1;
  }

  std::mt19937 rng(12345);
  std::uniform_int_distribution<int> action_dist(0, 2);       // 0=malloc,1=free,2=realloc
  std::uniform_int_distribution<int> size_dist(1, 512);
  std::uniform_int_distribution<int> pat_dist(1, 255);

  std::vector<LiveBlock> live;
  live.reserve(1000);

  const int ops = 3000;

  for (int t = 0; t < ops; t++) {
    int action = action_dist(rng);

    if (action == 0 || live.empty()) {
      // malloc
      std::size_t sz = static_cast<std::size_t>(size_dist(rng));
      void* p = alloc::mm_malloc(sz);
      if (!p) {
        std::cerr << "mm_malloc returned nullptr at op " << t << "\n";
        return 1;
      }
      if (!is_aligned_16(p)) {
        std::cerr << "malloc pointer not 16-byte aligned\n";
        return 1;
      }

      LiveBlock b{p, sz, static_cast<std::uint8_t>(pat_dist(rng))};
      fill_pattern(b);
      live.push_back(b);

    } else if (action == 1) {
      // free
      std::uniform_int_distribution<std::size_t> pick(0, live.size() - 1);
      std::size_t i = pick(rng);

      if (!check_pattern(live[i])) {
        std::cerr << "pattern corrupted before free at op " << t << "\n";
        return 1;
      }

      alloc::mm_free(live[i].p);
      live[i] = live.back();
      live.pop_back();

    } else {
      // realloc
      std::uniform_int_distribution<std::size_t> pick(0, live.size() - 1);
      std::size_t i = pick(rng);

      if (!check_pattern(live[i])) {
        std::cerr << "pattern corrupted before realloc at op " << t << "\n";
        return 1;
      }

      std::size_t new_sz = static_cast<std::size_t>(size_dist(rng));
      void* newp = alloc::mm_realloc(live[i].p, new_sz);
      if (!newp) {
        std::cerr << "mm_realloc returned nullptr at op " << t << "\n";
        return 1;
      }
      if (!is_aligned_16(newp)) {
        std::cerr << "realloc pointer not 16-byte aligned\n";
        return 1;
      }

      // Verify old data preserved up to min(old_sz, new_sz).
      std::size_t keep = (live[i].sz < new_sz) ? live[i].sz : new_sz;
      const std::uint8_t* x = reinterpret_cast<const std::uint8_t*>(newp);
      for (std::size_t k = 0; k < keep; k++) {
        if (x[k] != live[i].pat) {
          std::cerr << "realloc did not preserve data at op " << t << "\n";
          return 1;
        }
      }

      // Update record; fill any new bytes with the same pattern (user-side behavior).
      live[i].p = newp;
      live[i].sz = new_sz;
      std::memset(reinterpret_cast<std::uint8_t*>(live[i].p) + keep, live[i].pat, new_sz - keep);
    }

    if (!alloc::mm_checkheap()) {
      std::cerr << "mm_checkheap failed at op " << t << "\n";
      return 1;
    }
  }

  // Cleanup
  for (auto& b : live) {
    if (!check_pattern(b)) {
      std::cerr << "pattern corrupted before final cleanup\n";
      return 1;
    }
    alloc::mm_free(b.p);
  }

  if (!alloc::mm_checkheap()) {
    std::cerr << "mm_checkheap failed after cleanup\n";
    return 1;
  }

  std::cout << "OK: mm_realloc + randomized stress test passed\n";
  return 0;
}
