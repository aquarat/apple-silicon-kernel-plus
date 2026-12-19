/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Based on Rockchip RGA driver
 * Copyright (C) Rockchip Electronics Co., Ltd.
 * Author: Jacob Chen <jacob-chen@iotwrt.com>
 *
 * Copyright (C) 2026 The Asahi Linux Contributors
 * Copyright (C) 2026 Sofus Forstreuter <sofus.c@icloud.com>
 *
 */
#ifndef __MSR_H__
#define __MSR_H__

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include <media/videobuf2-v4l2.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>

struct msr_fmt;

enum msr_frm_type {
	MSR_DST,
	MSR_SRC
};

struct msr_frame {
	enum msr_frm_type type;
	bool yuv;
	const struct msr_fmt *fmt;
	const struct v4l2_format_info *info;
	struct v4l2_pix_format_mplane pix;
	struct v4l2_rect crop;
	/* the part of the frame that a job reads or writes */
	struct {
		u32 w, h;
	} run;
};

#define IS_SRC(f)	((f)->type == MSR_SRC)
#define IS_DST(f)	((f)->type == MSR_DST)
/* logging helper */
#define FRM_STR(f)	(IS_SRC(f) ? "SRC" : "DST")

struct msr_ctx {
	struct v4l2_fh fh;
	struct msr_dev *msr;
	struct msr_frame src;
	struct msr_frame dst;
	struct v4l2_ctrl_handler ctrl_handler;

	int osequence;
	int csequence;

	/* Control values */
	u32 hflip;
	u32 vflip;
	u32 rotate;
	u32 fill_color;
};

static inline struct msr_ctx *file_to_msr_ctx(struct file *filp)
{
	return container_of(file_to_v4l2_fh(filp), struct msr_ctx, fh);
}

struct msr_hw;

/* Per-SoC constants (see msr_soc_* in msr.c). */
struct msr_soc_data {
	/* destination DMA tunable, written to all three destination planes */
	u32 dst_dma_tunable;
};

struct msr_dev {
	struct v4l2_device v4l2_dev;
	struct v4l2_m2m_dev *m2m_dev;
	struct video_device *vfd;
	struct device *dev;
	void __iomem *base;
	u32 version;
	/* vfd lock */
	struct mutex mutex;
	/* ctrl parm lock */
	spinlock_t ctrl_lock;
	const struct msr_hw *hw;
	/*
	 * The number of the job on the hardware, 0 when there is none; cleared
	 * by whoever finishes the job, the IRQ or the watchdog. A number rather
	 * than a flag, so a watchdog run that was late for one job cannot take
	 * the next.
	 */
	atomic_t job_active;
	int job_seq;			/* numbers the jobs (device_run only) */
	unsigned long job_deadline;	/* jiffies; set before job_active */
	struct delayed_work watchdog;
	/* NULL for compatibles without known constants: behave as before */
	const struct msr_soc_data *soc;
	/* power domains when the node has more than one: [0] block, [1] ASE core */
	struct dev_pm_domain_list *pd_list;
	bool ase_powered;
};

/* module parameters, see msr.c */
extern int msr_ase_power;
extern bool msr_dma_tunables;
extern bool msr_macos_irq;
extern int msr_quality;
extern int msr_dda_mode;

/* The block's own timeout is 500 ms (msr_hw_start); this is the backstop. */
#define MSR_WATCHDOG_MS	2000

struct msr_vb_buffer {
	struct vb2_v4l2_buffer vb_buf;
	struct list_head queue;

	/* Plane DMA addresses after the MMU mapping of the buffer */
	dma_addr_t dma_addrs[3];
	/* for compressed formats */
	dma_addr_t dma_meta_addrs[3];
	/* remove me */
	int stride[3];
};

static inline struct msr_vb_buffer *vb_to_msr(struct vb2_v4l2_buffer *vb)
{
	return container_of(vb, struct msr_vb_buffer, vb_buf);
}

struct msr_hw {
	u32 min_width, min_height;
	u32 max_width, max_height;
	u8 max_scaling_factor;
	u8 stride_alignment;
	void (*start)(struct msr_ctx *ctx,
		      struct msr_vb_buffer *src, struct msr_vb_buffer *dst);
	bool (*handle_irq)(struct msr_dev *msr);
	void (*get_version)(struct msr_dev *msr);
	void *(*adjust_and_map_format)(struct msr_ctx *ctx,
				       struct v4l2_pix_format_mplane *format,
				       bool is_output);
	int (*enum_format)(struct v4l2_fmtdesc *f);
};

extern int debug;

#define msr_dbg(level, msr, fmt, args...) \
	v4l2_dbg(level, debug, &(msr)->v4l2_dev, fmt, ##args)

extern const struct msr_hw msr_hw;

#endif
