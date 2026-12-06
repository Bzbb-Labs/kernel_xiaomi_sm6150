/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __EROFS_COMPAT_H
#define __EROFS_COMPAT_H

#include <linux/highmem.h>
#include <linux/overflow.h>
#include <linux/sched/mm.h>

/* EROFS only uses order-0 pages on this 4.14 backport.  kmap(), unlike
 * kmap_atomic(), permits the metadata readers to sleep while mapped.
 */
#define kmap_local_page(page) kmap(page)
#define kunmap_local(addr) kunmap(kmap_to_page(addr))

static inline void memcpy_to_page(struct page *page, size_t offset,
				 const void *src, size_t len)
{
	void *dst = kmap_atomic(page);

	memcpy(dst + offset, src, len);
	kunmap_atomic(dst);
	flush_dcache_page(page);
}

static inline unsigned char fs_ftype_to_dtype(unsigned int type)
{
	static const unsigned char types[] = {
		DT_UNKNOWN, DT_REG, DT_DIR, DT_CHR, DT_BLK,
		DT_FIFO, DT_SOCK, DT_LNK,
	};

	return type < ARRAY_SIZE(types) ? types[type] : DT_UNKNOWN;
}

static inline bool in_range32(u32 value, u32 start, u32 length)
{
	return value - start < length;
}

#define lru_to_page(head) list_entry((head)->prev, struct page, lru)

#endif
