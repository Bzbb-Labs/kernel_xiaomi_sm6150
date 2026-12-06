// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2017-2018 HUAWEI, Inc.
 *             https://www.huawei.com/
 * Copyright (C) 2021, Alibaba Cloud
 */
#include "internal.h"
#include <linux/prefetch.h>
#include <linux/sched/mm.h>
#include <linux/fiemap.h>
#include <trace/events/erofs.h>

void erofs_unmap_metabuf(struct erofs_buf *buf)
{
	if (buf->kmap_type == EROFS_KMAP)
		kunmap_local(buf->base);
	buf->base = NULL;
	buf->kmap_type = EROFS_NO_KMAP;
}

void erofs_put_metabuf(struct erofs_buf *buf)
{
	if (!buf->page)
		return;
	erofs_unmap_metabuf(buf);
	put_page(buf->page);
	buf->page = NULL;
}

/*
 * Derive the block size from inode->i_blkbits to make compatible with
 * anonymous inode in fscache mode.
 */
void *erofs_bread(struct erofs_buf *buf, erofs_blk_t blkaddr,
		  enum erofs_kmap_type type)
{
	struct inode *inode = buf->inode;
	erofs_off_t offset = (erofs_off_t)blkaddr << inode->i_blkbits;
	pgoff_t index = offset >> PAGE_SHIFT;
	struct page *page = buf->page;
	unsigned int nofs_flag;

	if (!page || page->index != index) {
		erofs_put_metabuf(buf);

		nofs_flag = memalloc_nofs_save();
		page = read_mapping_page(inode->i_mapping, index, NULL);
		memalloc_nofs_restore(nofs_flag);
		if (IS_ERR(page))
			return page;

		/* should already be PageUptodate, no need to lock page */
		buf->page = page;
	}
	if (buf->kmap_type == EROFS_NO_KMAP) {
		if (type == EROFS_KMAP)
			buf->base = kmap_local_page(page);
		buf->kmap_type = type;
	} else if (buf->kmap_type != type) {
		DBG_BUGON(1);
		return ERR_PTR(-EFAULT);
	}
	if (type == EROFS_NO_KMAP)
		return NULL;
	return buf->base + (offset & ~PAGE_MASK);
}

void erofs_init_metabuf(struct erofs_buf *buf, struct super_block *sb)
{
	if (erofs_is_fscache_mode(sb))
		buf->inode = EROFS_SB(sb)->s_fscache->inode;
	else
		buf->inode = sb->s_bdev->bd_inode;
}

void *erofs_read_metabuf(struct erofs_buf *buf, struct super_block *sb,
			 erofs_blk_t blkaddr, enum erofs_kmap_type type)
{
	erofs_init_metabuf(buf, sb);
	return erofs_bread(buf, blkaddr, type);
}

static int erofs_map_blocks_flatmode(struct inode *inode,
				     struct erofs_map_blocks *map)
{
	erofs_blk_t nblocks, lastblk;
	u64 offset = map->m_la;
	struct erofs_inode *vi = EROFS_I(inode);
	struct super_block *sb = inode->i_sb;
	bool tailendpacking = (vi->datalayout == EROFS_INODE_FLAT_INLINE);

	nblocks = erofs_iblks(inode);
	lastblk = nblocks - tailendpacking;

	/* there is no hole in flatmode */
	map->m_flags = EROFS_MAP_MAPPED;
	if (offset < erofs_pos(sb, lastblk)) {
		map->m_pa = erofs_pos(sb, vi->raw_blkaddr) + map->m_la;
		map->m_plen = erofs_pos(sb, lastblk) - offset;
	} else if (tailendpacking) {
		map->m_pa = erofs_iloc(inode) + vi->inode_isize +
			vi->xattr_isize + erofs_blkoff(sb, offset);
		map->m_plen = inode->i_size - offset;

		/* inline data should be located in the same meta block */
		if (erofs_blkoff(sb, map->m_pa) + map->m_plen > sb->s_blocksize) {
			erofs_err(sb, "inline data cross block boundary @ nid %llu",
				  vi->nid);
			DBG_BUGON(1);
			return -EFSCORRUPTED;
		}
		map->m_flags |= EROFS_MAP_META;
	} else {
		erofs_err(sb, "internal error @ nid: %llu (size %llu), m_la 0x%llx",
			  vi->nid, inode->i_size, map->m_la);
		DBG_BUGON(1);
		return -EIO;
	}
	return 0;
}

int erofs_map_blocks(struct inode *inode, struct erofs_map_blocks *map)
{
	struct super_block *sb = inode->i_sb;
	struct erofs_inode *vi = EROFS_I(inode);
	struct erofs_inode_chunk_index *idx;
	struct erofs_buf buf = __EROFS_BUF_INITIALIZER;
	u64 chunknr;
	unsigned int unit;
	erofs_off_t pos;
	void *kaddr;
	int err = 0;

	trace_erofs_map_blocks_enter(inode, map, 0);
	map->m_deviceid = 0;
	if (map->m_la >= inode->i_size) {
		/* leave out-of-bound access unmapped */
		map->m_flags = 0;
		map->m_plen = 0;
		goto out;
	}

	if (vi->datalayout != EROFS_INODE_CHUNK_BASED) {
		err = erofs_map_blocks_flatmode(inode, map);
		goto out;
	}

	if (vi->chunkformat & EROFS_CHUNK_FORMAT_INDEXES)
		unit = sizeof(*idx);			/* chunk index */
	else
		unit = EROFS_BLOCK_MAP_ENTRY_SIZE;	/* block map */

	chunknr = map->m_la >> vi->chunkbits;
	pos = ALIGN(erofs_iloc(inode) + vi->inode_isize +
		    vi->xattr_isize, unit) + unit * chunknr;

	kaddr = erofs_read_metabuf(&buf, sb, erofs_blknr(sb, pos), EROFS_KMAP);
	if (IS_ERR(kaddr)) {
		err = PTR_ERR(kaddr);
		goto out;
	}
	map->m_la = chunknr << vi->chunkbits;
	map->m_plen = min_t(erofs_off_t, 1UL << vi->chunkbits,
			round_up(inode->i_size - map->m_la, sb->s_blocksize));

	/* handle block map */
	if (!(vi->chunkformat & EROFS_CHUNK_FORMAT_INDEXES)) {
		__le32 *blkaddr = kaddr + erofs_blkoff(sb, pos);

		if (le32_to_cpu(*blkaddr) == EROFS_NULL_ADDR) {
			map->m_flags = 0;
		} else {
			map->m_pa = erofs_pos(sb, le32_to_cpu(*blkaddr));
			map->m_flags = EROFS_MAP_MAPPED;
		}
		goto out_unlock;
	}
	/* parse chunk indexes */
	idx = kaddr + erofs_blkoff(sb, pos);
	switch (le32_to_cpu(idx->blkaddr)) {
	case EROFS_NULL_ADDR:
		map->m_flags = 0;
		break;
	default:
		map->m_deviceid = le16_to_cpu(idx->device_id) &
			EROFS_SB(sb)->device_id_mask;
		map->m_pa = erofs_pos(sb, le32_to_cpu(idx->blkaddr));
		map->m_flags = EROFS_MAP_MAPPED;
		break;
	}
out_unlock:
	erofs_put_metabuf(&buf);
out:
	if (!err)
		map->m_llen = map->m_plen;
	trace_erofs_map_blocks_exit(inode, map, 0, err);
	return err;
}

int erofs_map_dev(struct super_block *sb, struct erofs_map_dev *map)
{
	struct erofs_dev_context *devs = EROFS_SB(sb)->devs;
	struct erofs_device_info *dif;
	int id;

	map->m_bdev = sb->s_bdev;
	map->m_daxdev = EROFS_SB(sb)->dax_dev;
	map->m_dax_part_off = EROFS_SB(sb)->dax_part_off;
	map->m_fscache = EROFS_SB(sb)->s_fscache;

	if (map->m_deviceid) {
		down_read(&devs->rwsem);
		dif = idr_find(&devs->tree, map->m_deviceid - 1);
		if (!dif) {
			up_read(&devs->rwsem);
			return -ENODEV;
		}
		if (devs->flatdev) {
			map->m_pa += erofs_pos(sb, dif->mapped_blkaddr);
			up_read(&devs->rwsem);
			return 0;
		}
		map->m_bdev = dif->bdev;
		map->m_daxdev = dif->dax_dev;
		map->m_dax_part_off = dif->dax_part_off;
		map->m_fscache = dif->fscache;
		up_read(&devs->rwsem);
	} else if (devs->extra_devices && !devs->flatdev) {
		down_read(&devs->rwsem);
		idr_for_each_entry(&devs->tree, dif, id) {
			erofs_off_t startoff, length;

			if (!dif->mapped_blkaddr)
				continue;
			startoff = erofs_pos(sb, dif->mapped_blkaddr);
			length = erofs_pos(sb, dif->blocks);

			if (map->m_pa >= startoff &&
			    map->m_pa < startoff + length) {
				map->m_pa -= startoff;
				map->m_bdev = dif->bdev;
				map->m_daxdev = dif->dax_dev;
				map->m_dax_part_off = dif->dax_part_off;
				map->m_fscache = dif->fscache;
				break;
			}
		}
		up_read(&devs->rwsem);
	}
	return 0;
}

int erofs_fiemap(struct inode *inode, struct fiemap_extent_info *fieinfo,
		 u64 start, u64 len)
{
	struct erofs_map_blocks map = { };
	u64 pos = start, end = start + min_t(u64, len, U64_MAX - start);
	bool compressed = erofs_inode_is_data_compressed(EROFS_I(inode)->datalayout);
	int err = fiemap_check_flags(fieinfo, FIEMAP_FLAG_SYNC);

	if (err)
		return err;
	end = min_t(u64, end, i_size_read(inode));
	while (pos < end) {
		u32 flags = 0;
		u64 next, physical;

		map.m_la = pos;
		if (compressed) {
#ifdef CONFIG_EROFS_FS_ZIP
			err = z_erofs_map_blocks_iter(inode, &map, EROFS_GET_BLOCKS_FIEMAP);
			flags |= FIEMAP_EXTENT_ENCODED;
#else
			err = -EOPNOTSUPP;
#endif
		} else {
			err = erofs_map_blocks(inode, &map);
		}
		if (err)
			break;
		next = map.m_la + map.m_llen;
		if (next <= pos) {
			err = -EFSCORRUPTED;
			break;
		}
		if (map.m_flags & EROFS_MAP_MAPPED) {
			physical = map.m_pa;
			if (map.m_flags & EROFS_MAP_META)
				flags |= FIEMAP_EXTENT_DATA_INLINE | FIEMAP_EXTENT_NOT_ALIGNED;
			if ((map.m_flags & EROFS_MAP_FRAGMENT) || map.m_deviceid) {
				physical = 0;
				flags |= FIEMAP_EXTENT_UNKNOWN;
			}
			if (next >= i_size_read(inode))
				flags |= FIEMAP_EXTENT_LAST;
			err = fiemap_fill_next_extent(fieinfo, map.m_la, physical,
						      map.m_llen, flags);
			if (err) {
				if (err > 0)
					err = 0;
				break;
			}
		}
		pos = next;
	}
	erofs_put_metabuf(&map.buf);
	return err;
}

static void erofs_readendio(struct bio *bio)
{
	struct bio_vec *bvec;
	unsigned int i;

	bio_for_each_segment_all(bvec, bio, i) {
		if (bio->bi_status) {
			SetPageError(bvec->bv_page);
			ClearPageUptodate(bvec->bv_page);
		} else {
			struct page *page = bvec->bv_page;
			loff_t size = i_size_read(page->mapping->host);

			if (page->index == size >> PAGE_SHIFT && offset_in_page(size))
				zero_user_segment(page, offset_in_page(size), PAGE_SIZE);
			SetPageUptodate(bvec->bv_page);
		}
		unlock_page(bvec->bv_page);
	}
	bio_put(bio);
}

static struct bio *erofs_read_raw_page(struct bio *bio, struct page *page,
				      unsigned int nr_pages, bool ra)
{
	struct inode *inode = page->mapping->host;
	struct super_block *sb = inode->i_sb;
	struct erofs_map_blocks map = { .m_la = page_offset(page) };
	struct erofs_map_dev mdev;
	u64 delta, length;
	int err = 0;

	if (PageUptodate(page))
		goto out_unlock;
	err = erofs_map_blocks(inode, &map);
	if (err)
		goto out_unlock;
	if (!(map.m_flags & EROFS_MAP_MAPPED)) {
		zero_user_segment(page, 0, PAGE_SIZE);
		SetPageUptodate(page);
		goto out_unlock;
	}
	delta = page_offset(page) - map.m_la;
	length = map.m_plen - delta;
	mdev = (struct erofs_map_dev) {
		.m_deviceid = map.m_deviceid,
		.m_pa = map.m_pa + delta,
	};
	err = erofs_map_dev(sb, &mdev);
	if (err)
		goto out_unlock;
	if (map.m_flags & EROFS_MAP_META) {
		struct erofs_buf buf = __EROFS_BUF_INITIALIZER;
		void *src, *dst;

		src = erofs_read_metabuf(&buf, sb, erofs_blknr(sb, mdev.m_pa), EROFS_KMAP);
		if (IS_ERR(src)) {
			err = PTR_ERR(src);
			goto out_unlock;
		}
		if (length > PAGE_SIZE || erofs_blkoff(sb, mdev.m_pa) + length > PAGE_SIZE) {
			err = -EFSCORRUPTED;
			erofs_put_metabuf(&buf);
			goto out_unlock;
		}
		dst = kmap(page);
		memcpy(dst, src + erofs_blkoff(sb, mdev.m_pa), length);
		memset(dst + length, 0, PAGE_SIZE - length);
		kunmap(page);
		erofs_put_metabuf(&buf);
		flush_dcache_page(page);
		SetPageUptodate(page);
		goto out_unlock;
	}
	if (!mdev.m_bdev || offset_in_page(mdev.m_pa)) {
		err = -EFSCORRUPTED;
		goto out_unlock;
	}
	if (bio && (bio->bi_disk != mdev.m_bdev->bd_disk ||
		    bio->bi_partno != mdev.m_bdev->bd_partno ||
		    bio_end_sector(bio) != (mdev.m_pa >> 9))) {
		submit_bio(bio);
		bio = NULL;
	}
retry:
	if (!bio) {
		nr_pages = min_t(unsigned int, nr_pages,
				DIV_ROUND_UP(length, PAGE_SIZE));
		bio = bio_alloc(GFP_NOIO, min_t(unsigned int, nr_pages, BIO_MAX_PAGES));
		bio_set_dev(bio, mdev.m_bdev);
		bio->bi_iter.bi_sector = mdev.m_pa >> 9;
		bio->bi_end_io = erofs_readendio;
		bio->bi_opf = REQ_OP_READ | (ra ? REQ_RAHEAD : 0);
	}
	if (bio_add_page(bio, page, PAGE_SIZE, 0) != PAGE_SIZE) {
		submit_bio(bio);
		bio = NULL;
		goto retry;
	}
	return bio;
out_unlock:
	if (err) {
		SetPageError(page);
		ClearPageUptodate(page);
	}
	unlock_page(page);
	if (bio)
		submit_bio(bio);
	return err ? ERR_PTR(err) : NULL;
}

static int erofs_readpage(struct file *file, struct page *page)
{
	struct bio *bio;

	trace_erofs_readpage(page, true);
	bio = erofs_read_raw_page(NULL, page, 1, false);
	if (IS_ERR(bio))
		return PTR_ERR(bio);
	if (bio)
		submit_bio(bio);
	return 0;
}

static int erofs_readpages(struct file *file, struct address_space *mapping,
			   struct list_head *pages, unsigned int nr_pages)
{
	struct bio *bio = NULL;
	gfp_t gfp = readahead_gfp_mask(mapping);

	if (!nr_pages)
		return 0;
	trace_erofs_readpages(mapping->host, lru_to_page(pages), nr_pages, true);
	for (; nr_pages; --nr_pages) {
		struct page *page = list_last_entry(pages, struct page, lru);

		list_del(&page->lru);
		if (!add_to_page_cache_lru(page, mapping, page->index, gfp)) {
			bio = erofs_read_raw_page(bio, page, nr_pages, true);
			if (IS_ERR(bio))
				bio = NULL;
		}
		put_page(page);
	}
	if (bio)
		submit_bio(bio);
	return 0;
}

/* for uncompressed (aligned) files and raw access for other files */
const struct address_space_operations erofs_raw_access_aops = {
	.readpage = erofs_readpage,
	.readpages = erofs_readpages,
};

const struct file_operations erofs_file_fops = {
	.llseek		= generic_file_llseek,
	.read_iter	= generic_file_read_iter,
	.mmap		= generic_file_readonly_mmap,
	.get_unmapped_area = thp_get_unmapped_area,
	.splice_read	= generic_file_splice_read,
};
