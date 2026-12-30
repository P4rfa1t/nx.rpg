// devkitA64 ships no libatomic. GCC lowers legacy 128-bit CAS to an AArch64
// exclusive-pair loop. All accesses here require aligned, writable atomic storage.
// Use full barriers even for relaxed requests during interpreter bring-up.
#include <stdbool.h>
#include <string.h>

typedef unsigned __int128 Word;

static Word cas(volatile void* address, Word expected, Word desired) {
  __sync_synchronize();
  Word old = __sync_val_compare_and_swap((volatile Word*)address, expected, desired);
  __sync_synchronize();
  return old;
}

Word __atomic_load_16(const volatile void* address, int order) {
  (void)order;
  return cas((volatile void*)address, 0, 0);
}

Word __atomic_exchange_16(volatile void* address, Word desired, int order) {
  (void)order;
  Word expected = 0;
  for (;;) {
    Word old = cas(address, expected, desired);
    if (old == expected) return old;
    expected = old;
  }
}

void __atomic_store_16(volatile void* address, Word desired, int order) {
  (void)__atomic_exchange_16(address, desired, order);
}

bool __atomic_compare_exchange_16(volatile void* address, void* expected, Word desired,
                                  bool weak, int success, int failure) {
  (void)weak;
  (void)success;
  (void)failure;
  Word value;
  memcpy(&value, expected, sizeof(value));
  Word old = cas(address, value, desired);
  if (old == value) return true;
  memcpy(expected, &old, sizeof(old));
  return false;
}
