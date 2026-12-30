#pragma once
#include <cstddef>
#include <cstdint>
namespace nxrpg::horizon {
size_t processMemory();
uint64_t threadNanoseconds();
bool randomBytes(void*, size_t);
}
