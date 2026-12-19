// SPDX-License-Identifier: GPL-2.0-only
/*
 * Based on Rockchip RGA driver
 * Copyright (C) Rockchip Electronics Co., Ltd.
 * Author: Jacob Chen <jacob-chen@iotwrt.com>
 *
 * Copyright (C) 2026 The Asahi Linux Contributors
 * Copyright (C) 2026 Sofus Forstreuter <sofus.c@icloud.com>
 *
 */

#include <linux/clk.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/reset.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/platform_device.h>

#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-v4l2.h>

#include "msr.h"

int debug;
module_param(debug, int, 0644);

/*
 * Bring-up switches. The defaults are the configuration that works on t8112
 * (M2): both power domains follow the device, none of the extra steps. The
 * other settings are what the platform driver does, for t600x bring-up; change
 * one per test run.
 */
int msr_ase_power = 1;
module_param_named(ase_power, msr_ase_power, int, 0444);
MODULE_PARM_DESC(ase_power, "ASE core power: 0 off, 1 follows the device (default), 2 on with the hold handshake");
bool msr_dma_tunables;
module_param_named(dma_tunables, msr_dma_tunables, bool, 0444);
MODULE_PARM_DESC(dma_tunables, "program DMA cache hints and tunables for every job (t6000/t8112)");
bool msr_macos_irq;
module_param_named(macos_irq, msr_macos_irq, bool, 0444);
MODULE_PARM_DESC(macos_irq, "enable only the known interrupt sources and acknowledge them");
static bool msr_t600x;
module_param_named(t600x, msr_t600x, bool, 0444);
MODULE_PARM_DESC(t600x, "bind t6000/t6001/t6002 nodes (tested on one M1 Max; needs the DART described as t8110)");
int msr_quality = 1;
module_param_named(quality, msr_quality, int, 0644);
MODULE_PARM_DESC(quality, "0 old filters and chroma path; 1 (default) Lanczos filters, native 4:2:0 chroma, cubic chroma upsampling, Cb/Cr offset fix");
int msr_dda_mode;
module_param_named(dda_mode, msr_dda_mode, int, 0644);
MODULE_PARM_DESC(dda_mode, "with quality=1: 0 centre-aligned DDA start (default), 1 zero");
static bool msr_id_latch;
module_param_named(id_latch, msr_id_latch, bool, 0444);
MODULE_PARM_DESC(id_latch, "write 1 then 0 to the version register before reading it");

static const struct msr_soc_data msr_t6000_data = {
	.dst_dma_tunable = 0x04000720,
};

static const struct msr_soc_data msr_t8112_data = {
	.dst_dma_tunable = 0x04000620,
};

#define MSR_CTRL_HOLD		0x8
#define MSR_CTRL_HOLD_ASE	BIT(8)

/*
 * The platform driver powers the ASE core only for jobs that use it, and
 * holds the block's side of the ASE interface (MSR_CTRL_HOLD_ASE) around
 * every change of the island's power.
 */
static int msr_ase_set_power(struct msr_dev *msr, bool on)
{
	struct device *ase;
	int ret = 0;

	if (msr_ase_power != 2 || !msr->pd_list || msr->pd_list->num_pds < 2 ||
	    msr->ase_powered == on)
		return 0;

	ase = msr->pd_list->pd_devs[1];
	writel(MSR_CTRL_HOLD_ASE, msr->base + MSR_CTRL_HOLD);
	if (on)
		ret = pm_runtime_resume_and_get(ase);
	else
		pm_runtime_put_sync(ase);
	writel(0, msr->base + MSR_CTRL_HOLD);
	if (!ret)
		msr->ase_powered = on;
	return ret;
}

static void device_run(void *prv)
{
	struct msr_ctx *ctx = prv;
	struct msr_dev *msr = ctx->msr;
	struct vb2_v4l2_buffer *src, *dst;
	int id;

	src = v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx);
	src->sequence = ctx->osequence++;

	dst = v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx);

	/* m2m runs one job at a time, so job_seq needs no lock */
	id = ++msr->job_seq;
	if (!id)
		id = ++msr->job_seq;
	WRITE_ONCE(msr->job_deadline, jiffies + msecs_to_jiffies(MSR_WATCHDOG_MS));
	/* pairs with the acquire in msr_watchdog(): the deadline is this job's */
	atomic_set_release(&msr->job_active, id);
	mod_delayed_work(system_wq, &msr->watchdog, msecs_to_jiffies(MSR_WATCHDOG_MS));
	msr->hw->start(ctx, vb_to_msr(src), vb_to_msr(dst));
}

static void end_job(struct msr_ctx *ctx, enum vb2_buffer_state state)
{
	struct vb2_v4l2_buffer *src, *dst;

	src = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);

	WARN_ON(!src);
	WARN_ON(!dst);

	v4l2_m2m_buf_copy_metadata(src, dst);

	dst->sequence = ctx->csequence++;

	v4l2_m2m_buf_done(src, state);
	v4l2_m2m_buf_done(dst, state);
	v4l2_m2m_job_finish(ctx->msr->m2m_dev, ctx->fh.m2m_ctx);
}

static irqreturn_t msr_irq_handler(int irq, void *prv)
{
	struct msr_dev *msr = prv;
	enum vb2_buffer_state state;
	struct msr_ctx *ctx;

	/*
	 * The line is requested IRQF_SHARED and the block is idle between
	 * jobs: with no job running there is nothing to finish (and no
	 * context to dereference). job_active also settles a race with the
	 * watchdog: whoever clears it finishes the job. Claim the job first
	 * and only then look up its context, so the context is that of the
	 * job claimed, not of one the watchdog finished meanwhile.
	 */
	if (!atomic_read(&msr->job_active) || !atomic_xchg(&msr->job_active, 0))
		return IRQ_NONE;
	cancel_delayed_work(&msr->watchdog);
	ctx = v4l2_m2m_get_curr_priv(msr->m2m_dev);
	if (WARN_ON_ONCE(!ctx))
		return IRQ_HANDLED;

	if (msr->hw->handle_irq(msr))
		state = VB2_BUF_STATE_DONE;
	else
		state = VB2_BUF_STATE_ERROR;
	end_job(ctx, state);

	return IRQ_HANDLED;
}

/*
 * A job whose completion interrupt never comes would otherwise hold the
 * m2m device forever, and STREAMOFF/close would wait for it uninterruptibly.
 * Fail the job, reset the block and let the next one run.
 */
static void msr_watchdog(struct work_struct *work)
{
	struct msr_dev *msr = container_of(to_delayed_work(work),
					   struct msr_dev, watchdog);
	int id = atomic_read_acquire(&msr->job_active);
	unsigned long deadline;
	struct msr_ctx *ctx;

	if (!id)
		return;
	deadline = READ_ONCE(msr->job_deadline);
	/* a later job than the one this run was queued for: wait for its time */
	if (time_before(jiffies, deadline)) {
		mod_delayed_work(system_wq, &msr->watchdog, deadline - jiffies);
		return;
	}
	/*
	 * Only this job: if the IRQ finished it meanwhile and the next one
	 * started, job_active holds another number and this fails.
	 */
	if (atomic_cmpxchg(&msr->job_active, id, 0) != id)
		return;
	/* the job is ours to finish, so it is still the current one */
	ctx = v4l2_m2m_get_curr_priv(msr->m2m_dev);
	dev_err(msr->dev, "job timed out (status %#x, debug %#x), resetting\n",
		readl(msr->base + 0x1c), readl(msr->base + 0x9c));
	writel(0, msr->base + 0x18);
	writel(1, msr->base + 0x4);
	writel(0, msr->base + 0x4);
	if (ctx)
		end_job(ctx, VB2_BUF_STATE_ERROR);
}

static const struct v4l2_m2m_ops msr_m2m_ops = {
	.device_run = device_run,
};

static struct msr_frame *msr_get_frame(struct msr_ctx *ctx, enum v4l2_buf_type type)
{
	if (V4L2_TYPE_IS_OUTPUT(type))
		return &ctx->src;
	if (V4L2_TYPE_IS_CAPTURE(type))
		return &ctx->dst;
	return ERR_PTR(-EINVAL);
}

static int
msr_queue_setup(struct vb2_queue *vq,
		unsigned int *nbuffers, unsigned int *nplanes,
		unsigned int sizes[], struct device *alloc_devs[])
{
	struct msr_ctx *ctx = vb2_get_drv_priv(vq);
	struct msr_frame *f = msr_get_frame(ctx, vq->type);
	const struct v4l2_pix_format_mplane *pix_fmt;
	int i;

	if (IS_ERR(f))
		return PTR_ERR(f);

	pix_fmt = &f->pix;

	if (*nplanes) {
		if (*nplanes != pix_fmt->num_planes)
			return -EINVAL;

		for (i = 0; i < pix_fmt->num_planes; i++)
			if (sizes[i] < pix_fmt->plane_fmt[i].sizeimage)
				return -EINVAL;

		return 0;
	}

	*nplanes = pix_fmt->num_planes;

	for (i = 0; i < pix_fmt->num_planes; i++)
		sizes[i] = pix_fmt->plane_fmt[i].sizeimage;

	return 0;
}


static inline unsigned int v4l2_format_block_width(const struct v4l2_format_info *info, int plane)
{
	if (!info->block_w[plane])
		return 1;
	return info->block_w[plane];
}

static inline unsigned int v4l2_format_plane_stride(const struct v4l2_format_info *info, int plane,
						    unsigned int width, unsigned int byte_alignment)
{
	unsigned int hdiv = plane ? info->hdiv : 1;
	unsigned int aligned_width =
		ALIGN(width, v4l2_format_block_width(info, plane));

	/*
	 * Formats with a single memory plane derive the stride of the
	 * other planes from the y stride. To avoid hardware or software
	 * deriving a different stride for the composite plane,
	 * multiply the alignment accordingly.
	 *
	 * It assumes the following format properties:
	 * - bpp_div[0] == bpp_div[1]
	 * - The multiplication factor doesn't differ between the non y planes
	 * - The multiplication factor is a power of 2
	 */
	if (info->mem_planes == 1 && info->comp_planes > 1) {
		if (plane == 0)
			byte_alignment *= DIV_ROUND_UP(info->hdiv * info->bpp[0], info->bpp[1]);
		else
			byte_alignment *= DIV_ROUND_UP(info->bpp[1], info->hdiv * info->bpp[0]);
	}

	return ALIGN(DIV_ROUND_UP(aligned_width, hdiv) * info->bpp[plane] /
			     info->bpp_div[plane],
		     byte_alignment);
}

/*
 * Stride of component plane @plane of a format whose components share one
 * memory plane (NV12 and friends), from the first plane's bytesperline, as
 * v4l2_fill_pixfmt_mp_aligned() lays them out.
 */
static u32 msr_derived_stride(const struct v4l2_format_info *info, int plane,
			      u32 bpl0)
{
	u32 num = bpl0 * info->bpp[plane] * info->bpp_div[0];
	u32 den = info->bpp[0] * info->bpp_div[plane] * info->hdiv;

	return DIV_ROUND_UP(num, den);
}

static int get_plane_offset(struct msr_frame *f,
			    const struct v4l2_format_info *info,
			    int plane)
{
	u32 stride = f->pix.plane_fmt[0].bytesperline;

	if (plane == 0)
		return 0;
	if (plane == 1)
		return stride * f->pix.height;
	if (plane == 2)
		return stride * f->pix.height +
		       (stride * f->pix.height / info->hdiv / info->vdiv);

	return -EINVAL;
}

static int msr_buf_prepare(struct vb2_buffer *vb)
{
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	struct msr_vb_buffer *rbuf = vb_to_msr(vbuf);
	struct msr_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	struct msr_frame *f = msr_get_frame(ctx, vb->vb2_queue->type);
	int i;
	const struct v4l2_format_info *info;
	dma_addr_t dma_addrs[VIDEO_MAX_PLANES] = {};

	if (IS_ERR(f))
		return PTR_ERR(f);

	if (V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type)) {
		if (vbuf->field == V4L2_FIELD_ANY)
			vbuf->field = V4L2_FIELD_NONE;
		if (vbuf->field != V4L2_FIELD_NONE)
			return -EINVAL;
	}

	for (i = 0; i < vb->num_planes; i++) {
		u32 offset = 0;

		/*
		 * An imported buffer may start its picture at data_offset
		 * (a decoder's buffer shared with another plane, say).
		 */
		if (V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type)) {
			offset = vb->planes[i].data_offset;
			/* in 64 bits: a large offset must not wrap past the check */
			if ((u64)offset + f->pix.plane_fmt[i].sizeimage >
			    vb2_plane_size(vb, i))
				return -EINVAL;
		} else {
			vb2_set_plane_payload(vb, i, f->pix.plane_fmt[i].sizeimage);
		}
		dma_addrs[i] = vb2_dma_contig_plane_dma_addr(vb, i) + offset;
	}

	/* Fill the remaining planes */
	info = v4l2_format_info(f->pix.pixelformat);
	for (i = info->mem_planes; i < info->comp_planes; i++)
		dma_addrs[i] = dma_addrs[0] + get_plane_offset(f, info, i);

	for (i = 0; i < ARRAY_SIZE(rbuf->dma_addrs); i++)
		rbuf->dma_addrs[i] = dma_addrs[i];

	/*
	 * The hardware must walk the buffer with the stride user space was
	 * told (bytesperline, aligned to stride_alignment), not one
	 * recomputed with another alignment: for a width that is not a
	 * multiple of the alignment the two differ and every line after the
	 * first came out shifted.
	 */
	for (i = 0; i < ARRAY_SIZE(rbuf->stride); i++) {
		if (i >= info->comp_planes)
			rbuf->stride[i] = 0;
		else if (i < info->mem_planes)
			rbuf->stride[i] = f->pix.plane_fmt[i].bytesperline;
		else
			rbuf->stride[i] = msr_derived_stride(info, i,
					f->pix.plane_fmt[0].bytesperline);
	}

	for (i = 0; i < ARRAY_SIZE(rbuf->dma_meta_addrs); i++)
		rbuf->dma_meta_addrs[i] = 0;

	return 0;
}

static void msr_buf_queue(struct vb2_buffer *vb)
{
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	struct msr_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, vbuf);
}

static void msr_buf_return_buffers(struct vb2_queue *q,
				   enum vb2_buffer_state state)
{
	struct msr_ctx *ctx = vb2_get_drv_priv(q);
	struct vb2_v4l2_buffer *vbuf;

	for (;;) {
		if (V4L2_TYPE_IS_OUTPUT(q->type))
			vbuf = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
		else
			vbuf = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!vbuf)
			break;
		v4l2_m2m_buf_done(vbuf, state);
	}
}

/*
 * The largest scaling ratio, down or up, between source and destination
 * in each direction is max_scaling_factor of the hardware description
 * (msr_hw in msr-hw.c: 16, as the Asahi driver declares it; the step and
 * inverse-step registers hold the ratio with 22 fraction bits in 32 bits,
 * so it is also well inside what they can express). The scaler pairs the
 * crop and compose rectangles as configure_scaling() does.
 */
static bool msr_ratio_ok(u32 src, u32 dst, u32 max)
{
	return src && dst && (u64)src <= (u64)dst * max && (u64)dst <= (u64)src * max;
}

/* Bring a destination dimension within the ratio limit of the source's */
static u32 msr_limit_ratio(u32 dst, u32 src, u32 max)
{
	if (!src)
		return dst;
	return clamp_t(u64, dst, DIV_ROUND_UP(src, max), (u64)src * max);
}

static int msr_buf_start_streaming(struct vb2_queue *q, unsigned int count)
{
	struct msr_ctx *ctx = vb2_get_drv_priv(q);
	struct msr_dev *msr = ctx->msr;
	u32 max = msr->hw->max_scaling_factor;
	int ret;

	/* a later S_FMT of the source can leave a destination out of range */
	if (!msr_ratio_ok(ctx->src.crop.width, ctx->dst.crop.width, max) ||
	    !msr_ratio_ok(ctx->src.crop.height, ctx->dst.crop.height, max)) {
		msr_dbg(1, msr, "scaling %ux%u to %ux%u exceeds %u:1\n",
			ctx->src.crop.width, ctx->src.crop.height,
			ctx->dst.crop.width, ctx->dst.crop.height, max);
		msr_buf_return_buffers(q, VB2_BUF_STATE_QUEUED);
		return -EINVAL;
	}

	ret = pm_runtime_resume_and_get(msr->dev);
	if (ret < 0) {
		msr_buf_return_buffers(q, VB2_BUF_STATE_QUEUED);
		return ret;
	}

	if (V4L2_TYPE_IS_OUTPUT(q->type))
		ctx->osequence = 0;
	else
		ctx->csequence = 0;

	return 0;
}

static void msr_buf_stop_streaming(struct vb2_queue *q)
{
	struct msr_ctx *ctx = vb2_get_drv_priv(q);
	struct msr_dev *msr = ctx->msr;

	msr_buf_return_buffers(q, VB2_BUF_STATE_ERROR);
	pm_runtime_put(msr->dev);
}

static const struct vb2_ops msr_qops = {
	.queue_setup = msr_queue_setup,
	.buf_prepare = msr_buf_prepare,
	.buf_queue = msr_buf_queue,
	.start_streaming = msr_buf_start_streaming,
	.stop_streaming = msr_buf_stop_streaming,
};

static int
queue_init(void *priv, struct vb2_queue *src_vq, struct vb2_queue *dst_vq)
{
	struct msr_ctx *ctx = priv;
	int ret;

	src_vq->type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	src_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	src_vq->drv_priv = ctx;
	src_vq->ops = &msr_qops;
	src_vq->mem_ops = &vb2_dma_contig_memops;
	src_vq->buf_struct_size = sizeof(struct msr_vb_buffer);
	src_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	src_vq->lock = &ctx->msr->mutex;
	src_vq->dev = ctx->msr->v4l2_dev.dev;

	ret = vb2_queue_init(src_vq);
	if (ret)
		return ret;

	dst_vq->type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	dst_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	dst_vq->drv_priv = ctx;
	dst_vq->ops = &msr_qops;
	dst_vq->mem_ops = &vb2_dma_contig_memops;
	dst_vq->buf_struct_size = sizeof(struct msr_vb_buffer);
	dst_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	dst_vq->lock = &ctx->msr->mutex;
	dst_vq->dev = ctx->msr->v4l2_dev.dev;

	return vb2_queue_init(dst_vq);
}

static int msr_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct msr_ctx *ctx = container_of(ctrl->handler, struct msr_ctx,
					   ctrl_handler);
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&ctx->msr->ctrl_lock, flags);
	switch (ctrl->id) {
	case V4L2_CID_HFLIP:
		ctx->hflip = ctrl->val;
		break;
	case V4L2_CID_VFLIP:
		ctx->vflip = ctrl->val;
		break;
	case V4L2_CID_ROTATE:
		ctx->rotate = ctrl->val;
		break;
	case V4L2_CID_BG_COLOR:
		ctx->fill_color = ctrl->val;
		break;
	}
	spin_unlock_irqrestore(&ctx->msr->ctrl_lock, flags);
	return ret;
}

static const struct v4l2_ctrl_ops msr_ctrl_ops = {
	.s_ctrl = msr_s_ctrl,
};

static int msr_setup_ctrls(struct msr_ctx *ctx)
{
	struct msr_dev *msr = ctx->msr;

	v4l2_ctrl_handler_init(&ctx->ctrl_handler, 4);

	v4l2_ctrl_new_std(&ctx->ctrl_handler, &msr_ctrl_ops,
			  V4L2_CID_HFLIP, 0, 1, 1, 0);

	v4l2_ctrl_new_std(&ctx->ctrl_handler, &msr_ctrl_ops,
			  V4L2_CID_VFLIP, 0, 1, 1, 0);

	v4l2_ctrl_new_std(&ctx->ctrl_handler, &msr_ctrl_ops,
			  V4L2_CID_ROTATE, 0, 270, 90, 0);

	v4l2_ctrl_new_std(&ctx->ctrl_handler, &msr_ctrl_ops,
			  V4L2_CID_BG_COLOR, 0, 0xffffffff, 1, 0);

	if (ctx->ctrl_handler.error) {
		int err = ctx->ctrl_handler.error;

		v4l2_err(&msr->v4l2_dev, "%s failed\n", __func__);
		v4l2_ctrl_handler_free(&ctx->ctrl_handler);
		return err;
	}

	return 0;
}

static void msr_fill_frame(struct msr_frame *f)
{
	f->info = v4l2_format_info(f->pix.pixelformat);
	f->yuv = v4l2_is_format_yuv(f->info);
	/* a new format starts with the whole frame; an older rectangle may not fit it */
	f->crop = (struct v4l2_rect) { .width = f->pix.width, .height = f->pix.height };
}

static int msr_open(struct file *file)
{
	struct msr_dev *msr = video_drvdata(file);
	struct msr_ctx *ctx = NULL;
	int ret = 0;

	ctx = kzalloc_obj(*ctx);
	if (!ctx)
		return -ENOMEM;

	ctx->msr = msr;
	/* Set default formats */
	ctx->src = (struct msr_frame){ .type = MSR_SRC, };
	ctx->dst = (struct msr_frame){ .type = MSR_DST, };

	ctx->src.fmt = msr->hw->adjust_and_map_format(ctx, &ctx->src.pix, true);
	v4l2_fill_pixfmt_mp_aligned(&ctx->src.pix, ctx->src.pix.pixelformat,
				    128, 128, msr->hw->stride_alignment);
	ctx->dst.fmt =
		msr->hw->adjust_and_map_format(ctx, &ctx->dst.pix, false);
	v4l2_fill_pixfmt_mp_aligned(&ctx->dst.pix, ctx->dst.pix.pixelformat,
				    128, 128, msr->hw->stride_alignment);

	msr_fill_frame(&ctx->src);
	msr_fill_frame(&ctx->dst);

	if (mutex_lock_interruptible(&msr->mutex)) {
		ret = -ERESTARTSYS;
		goto rel_cmdbuf;
	}
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(msr->m2m_dev, ctx, &queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto unlock_mutex;
	}
	v4l2_fh_init(&ctx->fh, video_devdata(file));
	v4l2_fh_add(&ctx->fh, file);

	msr_setup_ctrls(ctx);

	/* Write the default values to the ctx struct */
	v4l2_ctrl_handler_setup(&ctx->ctrl_handler);

	ctx->fh.ctrl_handler = &ctx->ctrl_handler;
	mutex_unlock(&msr->mutex);

	return 0;

unlock_mutex:
	mutex_unlock(&msr->mutex);
rel_cmdbuf:
	kfree(ctx);
	return ret;
}

static int msr_release(struct file *file)
{
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	struct msr_dev *msr = ctx->msr;

	mutex_lock(&msr->mutex);

	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);

	v4l2_ctrl_handler_free(&ctx->ctrl_handler);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_fh_exit(&ctx->fh);

	kfree(ctx);

	mutex_unlock(&msr->mutex);

	return 0;
}

static const struct v4l2_file_operations msr_fops = {
	.owner = THIS_MODULE,
	.open = msr_open,
	.release = msr_release,
	.poll = v4l2_m2m_fop_poll,
	.unlocked_ioctl = video_ioctl2,
	.mmap = v4l2_m2m_fop_mmap,
};

static int
vidioc_querycap(struct file *file, void *priv, struct v4l2_capability *cap)
{
	strscpy(cap->driver, "apple-msr", sizeof(cap->driver));
	strscpy(cap->card, "apple-msr", sizeof(cap->card));
	strscpy(cap->bus_info, "platform:msr", sizeof(cap->bus_info));

	return 0;
}

static int vidioc_enum_fmt(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	struct msr_dev *msr = video_drvdata(file);
	int ret;

	ret = msr->hw->enum_format(f);
	if (ret != 0)
		return ret;

	if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE &&
	    f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE)
		return 0;

	/* allow changing the quantization and ycbcr_enc for YUV formats */
	if (v4l2_is_format_yuv(v4l2_format_info(f->pixelformat)))
		f->flags |= V4L2_FMT_FLAG_CSC_QUANTIZATION |
			    V4L2_FMT_FLAG_CSC_YCBCR_ENC;

	f->flags |= V4L2_FMT_FLAG_CSC_XFER_FUNC | V4L2_FMT_FLAG_CSC_COLORSPACE;

	return 0;
}

static int vidioc_g_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct v4l2_pix_format_mplane *pix_fmt = &f->fmt.pix_mp;
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	struct msr_frame *frm;

	frm = msr_get_frame(ctx, f->type);
	if (IS_ERR(frm))
		return PTR_ERR(frm);

	*pix_fmt = frm->pix;
	pix_fmt->field = V4L2_FIELD_NONE;

	return 0;
}

static int vidioc_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct v4l2_pix_format_mplane *pix_fmt = &f->fmt.pix_mp;
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	const struct msr_hw *hw = ctx->msr->hw;
	struct v4l2_frmsize_stepwise frmsize = {
		.min_width = hw->min_width,
		.max_width = hw->max_width,
		.min_height = hw->min_height,
		.max_height = hw->max_height,
		.step_width = 1,
		.step_height = 1,
	};

	if (v4l2_is_format_yuv(v4l2_format_info(pix_fmt->pixelformat))) {
		frmsize.step_width = 2;
		frmsize.step_height = 2;
	}

	if (V4L2_TYPE_IS_CAPTURE(f->type)) {
		const struct msr_frame *frm;

		frm = msr_get_frame(ctx, f->type);
		if (IS_ERR(frm))
			return PTR_ERR(frm);

		if (!(pix_fmt->flags & V4L2_PIX_FMT_FLAG_SET_CSC)) {
			pix_fmt->quantization = frm->pix.quantization;
			pix_fmt->ycbcr_enc = frm->pix.ycbcr_enc;

			pix_fmt->colorspace = frm->pix.colorspace;
			pix_fmt->xfer_func = frm->pix.xfer_func;
		}
	}

	hw->adjust_and_map_format(ctx, pix_fmt, V4L2_TYPE_IS_OUTPUT(f->type));

	/*
	 * The destination follows the source (set first, as m2m clients do):
	 * keep it within the scaling ratio limit (msr_ratio_ok()). A source
	 * set afterwards is not adjusted; streaming then refuses a pair out
	 * of range.
	 */
	if (V4L2_TYPE_IS_CAPTURE(f->type)) {
		pix_fmt->width = msr_limit_ratio(pix_fmt->width, ctx->src.crop.width,
						 hw->max_scaling_factor);
		pix_fmt->height = msr_limit_ratio(pix_fmt->height, ctx->src.crop.height,
						  hw->max_scaling_factor);
	}

	v4l2_apply_frmsize_constraints(&pix_fmt->width, &pix_fmt->height, &frmsize);
	v4l2_fill_pixfmt_mp_aligned(pix_fmt, pix_fmt->pixelformat,
				    pix_fmt->width, pix_fmt->height, hw->stride_alignment);
	pix_fmt->field = V4L2_FIELD_NONE;

	return 0;
}

static int vidioc_s_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct v4l2_pix_format_mplane *pix_fmt = &f->fmt.pix_mp;
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	struct msr_dev *msr = ctx->msr;
	struct vb2_queue *vq;
	struct msr_frame *frm;
	int ret = 0;
	int i;

	/* Adjust all values accordingly to the hardware capabilities
	 * and chosen format.
	 */
	ret = vidioc_try_fmt(file, priv, f);
	if (ret)
		return ret;
	vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type);
	if (vb2_is_busy(vq)) {
		v4l2_err(&msr->v4l2_dev, "queue (%d) bust\n", f->type);
		return -EBUSY;
	}
	frm = msr_get_frame(ctx, f->type);
	if (IS_ERR(frm))
		return PTR_ERR(frm);
	frm->fmt = msr->hw->adjust_and_map_format(ctx, pix_fmt,
						  V4L2_TYPE_IS_OUTPUT(f->type));

	/*
	 * Copy colorimetry from output to capture as required by the
	 * v4l2-compliance tests
	 */
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		ctx->dst.pix.colorspace = pix_fmt->colorspace;
		ctx->dst.pix.ycbcr_enc = pix_fmt->ycbcr_enc;
		ctx->dst.pix.quantization = pix_fmt->quantization;
		ctx->dst.pix.xfer_func = pix_fmt->xfer_func;
	}

	frm->pix = *pix_fmt;
	msr_fill_frame(frm);

	msr_dbg(1, msr, "%s: fmt - %p4cc %dx%d (stride %d)\n",
		FRM_STR(frm), &pix_fmt->pixelformat, pix_fmt->width,
		pix_fmt->height, pix_fmt->plane_fmt[0].bytesperline);

	for (i = 0; i < pix_fmt->num_planes; i++) {
		msr_dbg(2, msr, "plane[%d]: size %d, bytesperline %d\n",
			i, pix_fmt->plane_fmt[i].sizeimage,
			pix_fmt->plane_fmt[i].bytesperline);
	}

	return 0;
}

static int vidioc_g_selection(struct file *file, void *priv,
			      struct v4l2_selection *s)
{
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	struct msr_frame *f;
	bool use_frame = false;

	f = msr_get_frame(ctx, s->type);
	if (IS_ERR(f))
		return PTR_ERR(f);

	switch (s->target) {
	case V4L2_SEL_TGT_COMPOSE_DEFAULT:
	case V4L2_SEL_TGT_COMPOSE_BOUNDS:
		if (!V4L2_TYPE_IS_CAPTURE(s->type))
			return -EINVAL;
		break;
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		if (!V4L2_TYPE_IS_OUTPUT(s->type))
			return -EINVAL;
		break;
	case V4L2_SEL_TGT_COMPOSE:
		if (!V4L2_TYPE_IS_CAPTURE(s->type))
			return -EINVAL;
		use_frame = true;
		break;
	case V4L2_SEL_TGT_CROP:
		if (!V4L2_TYPE_IS_OUTPUT(s->type))
			return -EINVAL;
		use_frame = true;
		break;
	default:
		return -EINVAL;
	}

	if (use_frame) {
		s->r = f->crop;
	} else {
		s->r.left = 0;
		s->r.top = 0;
		s->r.width = f->pix.width;
		s->r.height = f->pix.height;
	}

	return 0;
}

static int vidioc_s_selection(struct file *file, void *priv,
			      struct v4l2_selection *s)
{
	struct msr_ctx *ctx = file_to_msr_ctx(file);
	struct msr_dev *msr = ctx->msr;
	struct msr_frame *f;

	f = msr_get_frame(ctx, s->type);
	if (IS_ERR(f))
		return PTR_ERR(f);

	switch (s->target) {
	case V4L2_SEL_TGT_COMPOSE:
		/*
		 * COMPOSE target is only valid for capture buffer type, return
		 * error for output buffer type
		 */
		if (!V4L2_TYPE_IS_CAPTURE(s->type))
			return -EINVAL;
		break;
	case V4L2_SEL_TGT_CROP:
		/*
		 * CROP target is only valid for output buffer type, return
		 * error for capture buffer type
		 */
		if (!V4L2_TYPE_IS_OUTPUT(s->type))
			return -EINVAL;
		break;
	/*
	 * bound and default crop/compose targets are invalid targets to
	 * try/set
	 */
	default:
		return -EINVAL;
	}

	/* the rectangle is read for every job, its ratio checked once */
	if (vb2_is_streaming(v4l2_m2m_get_vq(ctx->fh.m2m_ctx, s->type)))
		return -EBUSY;

	if (s->r.top < 0 || s->r.left < 0) {
		msr_dbg(1, msr, "doesn't support negative values for top & left.\n");
		return -EINVAL;
	}

	/* whole chroma samples */
	s->r.left = round_down(s->r.left, f->info->hdiv);
	s->r.top = round_down(s->r.top, f->info->vdiv);
	s->r.width = round_down(s->r.width, f->info->hdiv);
	s->r.height = round_down(s->r.height, f->info->vdiv);

	/* sizes first, so that the positions are compared without wrapping */
	if (s->r.width > f->pix.width || s->r.height > f->pix.height ||
	    s->r.left > f->pix.width - s->r.width ||
	    s->r.top > f->pix.height - s->r.height ||
	    s->r.width < msr->hw->min_width || s->r.height < msr->hw->min_height) {
		msr_dbg(1, msr, "unsupported crop value.\n");
		return -EINVAL;
	}

	f->crop = s->r;

	return 0;
}

static const struct v4l2_ioctl_ops msr_ioctl_ops = {
	.vidioc_querycap = vidioc_querycap,

	.vidioc_enum_fmt_vid_cap = vidioc_enum_fmt,
	.vidioc_g_fmt_vid_cap_mplane = vidioc_g_fmt,
	.vidioc_try_fmt_vid_cap_mplane = vidioc_try_fmt,
	.vidioc_s_fmt_vid_cap_mplane = vidioc_s_fmt,

	.vidioc_enum_fmt_vid_out = vidioc_enum_fmt,
	.vidioc_g_fmt_vid_out_mplane = vidioc_g_fmt,
	.vidioc_try_fmt_vid_out_mplane = vidioc_try_fmt,
	.vidioc_s_fmt_vid_out_mplane = vidioc_s_fmt,

	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,

	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,

	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,

	.vidioc_g_selection = vidioc_g_selection,
	.vidioc_s_selection = vidioc_s_selection,
};

static const struct video_device msr_videodev = {
	.name = "apple-msr",
	.fops = &msr_fops,
	.ioctl_ops = &msr_ioctl_ops,
	.minor = -1,
	.release = video_device_release,
	.vfl_dir = VFL_DIR_M2M,
	.device_caps = V4L2_CAP_VIDEO_M2M_MPLANE | V4L2_CAP_STREAMING,
};

/*
 * The kernel is currently missing support for multi-core handling. Exposing
 * separate devices for each core to userspace is bad, since that does not
 * allow scheduling tasks properly (and creates ABI). With this workaround the
 * driver will only probe for the first core and early exit for the other
 * cores. Once the driver gains multi-core support, the same technique for
 * detecting the main core can be used to cluster all cores together.
 */
static int msr_disable_multicore(struct device *dev)
{
	struct device_node *node = NULL;
	const char *compatible;
	bool is_main_core;
	int ret;

	/* Intentionally ignores the fallback strings */
	ret = of_property_read_string(dev->of_node, "compatible", &compatible);
	if (ret)
		return ret;

	/* The first compatible and available node found is considered the main core */
	do {
		node = of_find_compatible_node(node, NULL, compatible);
		if (of_device_is_available(node))
			break;
	} while (node);

	if (!node)
		return -EINVAL;

	is_main_core = (dev->of_node == node);

	of_node_put(node);

	if (!is_main_core) {
		dev_info(dev, "missing multi-core support, ignoring this instance\n");
		return -ENODEV;
	}

	return 0;
}

static void msr_unlink_power_domains(void *data)
{
	struct msr_dev *msr = data;
	unsigned int i;

	if (msr->ase_powered && msr_ase_power == 2)
		pm_runtime_put_sync(msr->pd_list->pd_devs[1]);
	for (i = 0; i < msr->pd_list->num_pds; i++)
		device_link_remove(msr->dev, msr->pd_list->pd_devs[i]);
}

/*
 * The node lists the block's domain (or its PMP report entry) and the ASE
 * core. The driver core attaches nothing for a device with several domains.
 * Attach both without links, then link the block's domain to the device's
 * runtime PM state; the ASE core follows ase_power.
 */
static int msr_attach_power_domains(struct msr_dev *msr)
{
	struct dev_pm_domain_attach_data pd_data = {
		.pd_flags = PD_FLAG_NO_DEV_LINK,
	};
	struct device *dev = msr->dev;
	unsigned int i;
	int ret;

	if (of_count_phandle_with_args(dev->of_node, "power-domains",
				       "#power-domain-cells") < 2)
		return 0;

	ret = devm_pm_domain_attach_list(dev, &pd_data, &msr->pd_list);
	if (ret < 0)
		return dev_err_probe(dev, ret, "failed to attach power domains\n");
	if (!msr->pd_list)
		return 0;

	for (i = 0; i < msr->pd_list->num_pds; i++) {
		if (i == 1 && msr_ase_power != 1)
			continue;
		if (!device_link_add(dev, msr->pd_list->pd_devs[i],
				     DL_FLAG_STATELESS | DL_FLAG_PM_RUNTIME))
			return dev_err_probe(dev, -EINVAL,
					     "failed to link power domain %u\n", i);
	}
	msr->ase_powered = msr_ase_power == 1;

	return devm_add_action_or_reset(dev, msr_unlink_power_domains, msr);
}

static int msr_probe(struct platform_device *pdev)
{
	struct msr_dev *msr;
	struct video_device *vfd;
	int ret = 0;
	int irq;

	if (!pdev->dev.of_node)
		return -ENODEV;

	if (of_device_is_compatible(pdev->dev.of_node, "apple,t6000-msr") &&
	    !msr_t600x) {
		dev_info(&pdev->dev,
			 "t600x is tested on one M1 Max only; not binding (t600x=1 to use it)\n");
		return -ENODEV;
	}

	ret = msr_disable_multicore(&pdev->dev);
	if (ret)
		return ret;

	msr = devm_kzalloc(&pdev->dev, sizeof(*msr), GFP_KERNEL);
	if (!msr)
		return -ENOMEM;

	msr->hw = &msr_hw;
	msr->dev = &pdev->dev;
	spin_lock_init(&msr->ctrl_lock);
	mutex_init(&msr->mutex);
	atomic_set(&msr->job_active, 0);
	INIT_DELAYED_WORK(&msr->watchdog, msr_watchdog);

	msr->soc = device_get_match_data(&pdev->dev);
	msr->ase_powered = true;
	if (msr->soc) {
		ret = msr_attach_power_domains(msr);
		if (ret)
			return ret;
	}

	pm_runtime_enable(msr->dev);

	msr->base = devm_platform_ioremap_resource_byname(pdev, "base");
	if (IS_ERR(msr->base)) {
		ret = PTR_ERR(msr->base);
		goto err_put_clk;
	}

	irq = platform_get_irq_byname(pdev, "base");
	if (irq < 0) {
		ret = irq;
		goto err_put_clk;
	}

	ret = devm_request_irq(msr->dev, irq, msr_irq_handler, IRQF_SHARED,
			       dev_name(msr->dev), msr);
	if (ret < 0) {
		dev_err(msr->dev, "failed to request irq\n");
		goto err_put_clk;
	}

	ret = dma_set_mask_and_coherent(msr->dev, DMA_BIT_MASK(64));
	if (ret) {
		dev_err(msr->dev, "64-bit DMA not supported");
		goto err_put_clk;
	}

	ret = v4l2_device_register(&pdev->dev, &msr->v4l2_dev);
	if (ret)
		goto err_put_clk;
	vfd = video_device_alloc();
	if (!vfd) {
		v4l2_err(&msr->v4l2_dev, "Failed to allocate video device\n");
		ret = -ENOMEM;
		goto unreg_v4l2_dev;
	}
	*vfd = msr_videodev;
	vfd->lock = &msr->mutex;
	vfd->v4l2_dev = &msr->v4l2_dev;

	video_set_drvdata(vfd, msr);
	msr->vfd = vfd;

	platform_set_drvdata(pdev, msr);
	msr->m2m_dev = v4l2_m2m_init(&msr_m2m_ops);
	if (IS_ERR(msr->m2m_dev)) {
		v4l2_err(&msr->v4l2_dev, "Failed to init mem2mem device\n");
		ret = PTR_ERR(msr->m2m_dev);
		goto rel_vdev;
	}

	ret = pm_runtime_resume_and_get(msr->dev);
	if (ret < 0)
		goto rel_m2m;

	/* the platform driver writes 1 then 0 here before reading the version */
	if (msr->soc && msr_id_latch) {
		writel(1, msr->base);
		writel(0, msr->base);
	}
	msr->hw->get_version(msr);

	v4l2_info(&msr->v4l2_dev, "HW Version: %x\n", msr->version);

	pm_runtime_put(msr->dev);

	ret = video_register_device(vfd, VFL_TYPE_VIDEO, -1);
	if (ret) {
		v4l2_err(&msr->v4l2_dev, "Failed to register video device\n");
		goto rel_m2m;
	}

	v4l2_info(&msr->v4l2_dev, "Registered %s as /dev/%s\n",
		  vfd->name, video_device_node_name(vfd));
	msr_dbg(1, msr, "Debug: %#x\n", debug);

	return 0;

rel_m2m:
	v4l2_m2m_release(msr->m2m_dev);
rel_vdev:
	video_device_release(vfd);
unreg_v4l2_dev:
	v4l2_device_unregister(&msr->v4l2_dev);
err_put_clk:
	pm_runtime_disable(msr->dev);

	return ret;
}

static void msr_remove(struct platform_device *pdev)
{
	struct msr_dev *msr = platform_get_drvdata(pdev);

	v4l2_info(&msr->v4l2_dev, "Removing\n");

	cancel_delayed_work_sync(&msr->watchdog);
	v4l2_m2m_release(msr->m2m_dev);
	video_unregister_device(msr->vfd);
	v4l2_device_unregister(&msr->v4l2_dev);

	pm_runtime_disable(msr->dev);
}

static int __maybe_unused msr_runtime_suspend(struct device *dev)
{
	struct msr_dev *msr = dev_get_drvdata(dev);

	if (!msr || !msr->soc)
		return 0;
	msr_ase_set_power(msr, false);
	return 0;
}

static int __maybe_unused msr_runtime_resume(struct device *dev)
{
	struct msr_dev *msr = dev_get_drvdata(dev);
	if (!msr || !msr->soc)
		return 0;

	/* as after power-up on the platform: reset */
	writel(1, msr->base + 0x4);
	writel(0, msr->base + 0x4);
	return msr_ase_set_power(msr, true);
}

static const struct dev_pm_ops msr_pm = {
	SET_SYSTEM_SLEEP_PM_OPS(pm_runtime_force_suspend,
				pm_runtime_force_resume)
	SET_RUNTIME_PM_OPS(msr_runtime_suspend,
			   msr_runtime_resume, NULL)
};

static const struct of_device_id msr_dev_match[] = {
	// { .compatible = "apple,t8103-msr", },
	{ .compatible = "apple,t8112-msr", .data = &msr_t8112_data },
	{ .compatible = "apple,t8122-msr", },
	{ .compatible = "apple,t6000-msr", .data = &msr_t6000_data },
	{ .compatible = "apple,t6020-msr", },
	{ .compatible = "apple,t6030-msr", },
	{ .compatible = "apple,t6031-msr", },
	{},
};

MODULE_DEVICE_TABLE(of, msr_dev_match);

static struct platform_driver msr_pdrv = {
	.probe = msr_probe,
	.remove = msr_remove,
	.driver = {
		.name = "apple-msr",
		.pm = pm_ptr(&msr_pm),
		.of_match_table = msr_dev_match,
	},
};

module_platform_driver(msr_pdrv);

MODULE_DESCRIPTION("Apple MSR driver");
MODULE_LICENSE("GPL");
