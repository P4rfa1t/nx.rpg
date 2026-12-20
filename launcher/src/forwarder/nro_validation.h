#pragma once

#include <switch.h>

// elf2nro emits a contiguous, page-aligned text/rodata/data image starting at 0.
// Do all arithmetic in 64 bits before mapping or calculating the remaining heap.
static inline bool nxrpg_nro_layout(const NroStart *start, const NroHeader *header,
                                    u64 file_size, u64 capacity, u64 *mapped_size) {
    const u64 headers_size = sizeof *start + sizeof *header;
    if (header->magic != NROHEADER_MAGIC || header->size < headers_size ||
        header->size > file_size || header->segments[0].size < headers_size ||
        start->mod_offset < headers_size || (start->mod_offset & 3u) ||
        (u64)start->mod_offset + 0x1Cu > header->segments[0].size) {
        return false;
    }

    u64 offset = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const u64 size = header->segments[i].size;
        if (header->segments[i].file_off != offset || !size || (size & 0xFFFu)) return false;
        offset += size;
    }
    if (offset != header->size) return false;

    const u64 total = (offset + header->bss_size + 0xFFFu) & ~0xFFFULL;
    // Leave room for the newlib heap and libnx startup after the mapped image.
    if (total > capacity || capacity - total < 0x200000u) return false;
    *mapped_size = total;
    return true;
}
