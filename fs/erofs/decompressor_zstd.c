// SPDX-License-Identifier: GPL-2.0-or-later
/* Based on the Linux 6.10 EROFS Zstandard decoder, using the 4.14 API. */
#include <linux/module.h>
#include <linux/zstd.h>
#include "compress.h"

struct z_erofs_zstd {
	struct z_erofs_zstd *next;
	void *workspace;
	size_t workspace_size;
	u8 bounce[PAGE_SIZE];
};

static DEFINE_SPINLOCK(z_erofs_zstd_lock);
static DECLARE_WAIT_QUEUE_HEAD(z_erofs_zstd_wq);
static struct z_erofs_zstd *z_erofs_zstd_head;
static unsigned int z_erofs_zstd_nstrms;
static unsigned int z_erofs_zstd_max_dictsize;
module_param_named(zstd_streams, z_erofs_zstd_nstrms, uint, 0444);

static struct z_erofs_zstd *z_erofs_zstd_get_stream(void)
{
	struct z_erofs_zstd *strm;

	for (;;) {
		spin_lock(&z_erofs_zstd_lock);
		strm = z_erofs_zstd_head;
		if (strm)
			z_erofs_zstd_head = strm->next;
		spin_unlock(&z_erofs_zstd_lock);
		if (strm)
			return strm;
		wait_event(z_erofs_zstd_wq, READ_ONCE(z_erofs_zstd_head));
	}
}

static void z_erofs_zstd_put_stream(struct z_erofs_zstd *strm)
{
	spin_lock(&z_erofs_zstd_lock);
	strm->next = z_erofs_zstd_head;
	z_erofs_zstd_head = strm;
	spin_unlock(&z_erofs_zstd_lock);
	wake_up(&z_erofs_zstd_wq);
}

void z_erofs_zstd_exit(void)
{
	struct z_erofs_zstd *strm = z_erofs_zstd_head;

	while (strm) {
		struct z_erofs_zstd *next = strm->next;

		kvfree(strm->workspace);
		kfree(strm);
		strm = next;
	}
	z_erofs_zstd_head = NULL;
}

int __init z_erofs_zstd_init(void)
{
	unsigned int i;

	if (!z_erofs_zstd_nstrms)
		z_erofs_zstd_nstrms = min_t(unsigned int, num_possible_cpus(), 8);
	for (i = 0; i < z_erofs_zstd_nstrms; ++i) {
		struct z_erofs_zstd *strm = kzalloc(sizeof(*strm), GFP_KERNEL);

		if (!strm) {
			z_erofs_zstd_exit();
			return -ENOMEM;
		}
		strm->next = z_erofs_zstd_head;
		z_erofs_zstd_head = strm;
	}
	return 0;
}

int z_erofs_load_zstd_config(struct super_block *sb,
			struct erofs_super_block *dsb, void *data, int size)
{
	static DEFINE_MUTEX(zstd_resize_mutex);
	struct z_erofs_zstd_cfgs *cfg = data;
	struct z_erofs_zstd *strm, *head = NULL;
	unsigned int dict_size, i;
	size_t workspace_size;
	int err = 0;

	if (!cfg || size < sizeof(*cfg) || cfg->format ||
	    cfg->windowlog > ilog2(Z_EROFS_ZSTD_MAX_DICT_SIZE) - 10) {
		erofs_err(sb, "unsupported zstd configuration, size=%d", size);
		return -EINVAL;
	}
	dict_size = 1U << (cfg->windowlog + 10);
	mutex_lock(&zstd_resize_mutex);
	if (z_erofs_zstd_max_dictsize >= dict_size)
		goto out_unlock;

	/* Hold every context while resizing so readers keep valid workspaces. */
	for (i = 0; i < z_erofs_zstd_nstrms; ++i) {
		strm = z_erofs_zstd_get_stream();
		strm->next = head;
		head = strm;
	}
	workspace_size = ZSTD_DStreamWorkspaceBound(dict_size);
	for (strm = head; strm; strm = strm->next) {
		void *workspace;

		if (strm->workspace_size >= workspace_size)
			continue;
		workspace = kvmalloc(workspace_size, GFP_KERNEL);
		if (!workspace) {
			err = -ENOMEM;
			break;
		}
		kvfree(strm->workspace);
		strm->workspace = workspace;
		strm->workspace_size = workspace_size;
	}
	if (!err)
		z_erofs_zstd_max_dictsize = dict_size;
	while (head) {
		strm = head;
		head = strm->next;
		z_erofs_zstd_put_stream(strm);
	}
out_unlock:
	mutex_unlock(&zstd_resize_mutex);
	return err;
}

int z_erofs_zstd_decompress(struct z_erofs_decompress_req *rq,
			   struct page **pagepool)
{
	unsigned int nr_in = PAGE_ALIGN(rq->inputsize) >> PAGE_SHIFT;
	unsigned int nr_out = PAGE_ALIGN(rq->pageofs_out + rq->outputsize) >> PAGE_SHIFT;
	unsigned int insz, outsz, pofs = rq->pageofs_out;
	struct z_erofs_zstd *strm;
	ZSTD_DStream *stream;
	ZSTD_inBuffer in = { };
	ZSTD_outBuffer out = { };
	u8 *kin, *kout = NULL;
	unsigned int ni = 0, j;
	int no = -1, err;
	bool bounced = false;

	kin = kmap(rq->in[0]);
	err = z_erofs_fixup_insize(rq, kin + rq->pageofs_in,
		min_t(unsigned int, rq->inputsize, PAGE_SIZE - rq->pageofs_in));
	if (err) {
		kunmap(rq->in[0]);
		return err;
	}
	strm = z_erofs_zstd_get_stream();
	stream = ZSTD_initDStream(z_erofs_zstd_max_dictsize,
				 strm->workspace, strm->workspace_size);
	if (!stream) {
		err = -EIO;
		goto out;
	}
	insz = rq->inputsize;
	outsz = rq->outputsize;
	in.src = kin + rq->pageofs_in;
	in.size = min_t(unsigned int, insz, PAGE_SIZE - rq->pageofs_in);
	insz -= in.size;
	do {
		size_t ret, old_in, old_out;

		if (out.pos == out.size) {
			if (kout) {
				kunmap(rq->out[no]);
				kout = NULL;
			}
			if (++no >= nr_out || !outsz) {
				err = -EFSCORRUPTED;
				break;
			}
			if (!rq->out[no]) {
				rq->out[no] = erofs_allocpage(pagepool, GFP_NOFS | __GFP_NOFAIL);
				set_page_private(rq->out[no], Z_EROFS_SHORTLIVED_PAGE);
			}
			kout = kmap(rq->out[no]);
			out.dst = kout + pofs;
			out.pos = 0;
			out.size = min_t(unsigned int, outsz, PAGE_SIZE - pofs);
			outsz -= out.size;
			pofs = 0;
		}
		if (in.pos == in.size && insz) {
			kunmap(rq->in[ni]);
			kin = NULL;
			if (++ni >= nr_in) {
				err = -EFSCORRUPTED;
				break;
			}
			kin = kmap(rq->in[ni]);
			in.src = kin;
			in.pos = 0;
			in.size = min_t(unsigned int, insz, PAGE_SIZE);
			insz -= in.size;
			bounced = false;
		}
		if (!bounced && rq->out[no] == rq->in[ni]) {
			memcpy(strm->bounce, in.src, in.size);
			in.src = strm->bounce;
			bounced = true;
		}
		for (j = ni + 1; j < nr_in; ++j) {
			struct page *page;

			if (rq->out[no] != rq->in[j])
				continue;
			page = erofs_allocpage(pagepool, GFP_NOFS | __GFP_NOFAIL);
			set_page_private(page, Z_EROFS_SHORTLIVED_PAGE);
			copy_highpage(page, rq->in[j]);
			rq->in[j] = page;
		}
		old_in = in.pos;
		old_out = out.pos;
		ret = ZSTD_decompressStream(stream, &out, &in);
		if (ZSTD_isError(ret) || (!ret && outsz) ||
		    (in.pos == old_in && out.pos == old_out && !insz)) {
			erofs_err(rq->sb, "invalid zstd data, in=%u out=%u",
				  rq->inputsize, rq->outputsize);
			err = -EFSCORRUPTED;
			break;
		}
	} while (outsz || out.pos < out.size);
out:
	if (kout)
		kunmap(rq->out[no]);
	if (kin)
		kunmap(rq->in[ni]);
	z_erofs_zstd_put_stream(strm);
	return err;
}
