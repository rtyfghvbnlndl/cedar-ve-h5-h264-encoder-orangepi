// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal /dev/ion shim backed by CMA, for Allwinner CedarX userspace blobs.
 *
 * Supports both ioctl ABIs seen in the wild:
 *   32-bit legacy : alloc 20 bytes, free 4, map/share 8,  custom 8
 *   64-bit aw_ion : alloc 32 bytes, free 8, map/share 16, custom 16
 *
 * Dispatch is by _IOC_SIZE(cmd), so one driver serves armhf and aarch64
 * userspace blobs.
 */
#include <linux/module.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/dma-mapping.h>
#include <linux/dma-buf.h>
#include <linux/uaccess.h>
#include <linux/platform_device.h>
#include <linux/ioctl.h>
#include <linux/types.h>

#define ION_IOC_MAGIC 'I'

/* ---- 32-bit legacy layout ---- */
struct ion_alloc_data32 {
	__u32 len;
	__u32 align;
	__u32 heap_id_mask;
	__u32 flags;
	__u32 handle;
};

struct ion_handle_data32 {
	__u32 handle;
};

struct ion_fd_data32 {
	__u32 handle;
	__u32 fd;
};

struct ion_custom_data32 {
	__u32 cmd;
	__u32 arg;
};

/* ---- 64-bit aw_ion layout ---- */
struct aw_ion_alloc_info64 {
	__u64 len;
	__u64 align;
	__u32 heap_id_mask;
	__u32 flags;
	__u64 handle;
};

struct aw_ion_handle_data64 {
	__u64 handle;
};

struct aw_ion_fd_data64 {
	__u64 handle;
	__s32 fd;
	__u32 pad;
};

struct aw_ion_custom_info64 {
	__u32 cmd;
	__u32 pad;
	__u64 arg;
};

/* custom commands */
#define AW_ION_CUSTOM_FLUSH_RANGE	5
#define AW_ION_CUSTOM_POOL_INFO		10
#define AW_ION_CUSTOM_PHYS_ADDR		7
#define AW_ION_CUSTOM_TEE_ADDR		17

/* ioctl numbers are identical for both ABIs apart from the encoded size */
#define ION_IOC_ALLOC_(sz)  _IOWR(ION_IOC_MAGIC, 0, char[sz])
#define ION_IOC_FREE_(sz)   _IOWR(ION_IOC_MAGIC, 1, char[sz])
#define ION_IOC_MAP_(sz)    _IOWR(ION_IOC_MAGIC, 2, char[sz])
#define ION_IOC_SHARE_(sz)  _IOWR(ION_IOC_MAGIC, 4, char[sz])
#define ION_IOC_IMPORT_(sz) _IOWR(ION_IOC_MAGIC, 5, char[sz])
#define ION_IOC_CUSTOM_(sz) _IOWR(ION_IOC_MAGIC, 6, char[sz])
#define ION_IOC_SYNC_(sz)   _IOWR(ION_IOC_MAGIC, 7, char[sz])

struct shim_buf {
	struct list_head node;
	__u32 id;
	void *vaddr;
	dma_addr_t paddr;
	size_t size;
	struct dma_buf *dbuf;
};

static LIST_HEAD(shim_list);
static DEFINE_MUTEX(shim_lock);
static __u32 shim_next_id = 1;
static struct device *shim_dev;

static struct shim_buf *shim_find(__u32 id)
{
	struct shim_buf *b;
	list_for_each_entry(b, &shim_list, node)
		if (b->id == id)
			return b;
	return NULL;
}

static int shim_dmabuf_mmap(struct dma_buf *dmabuf, struct vm_area_struct *vma)
{
	struct shim_buf *b = dmabuf->priv;
	unsigned long off = vma->vm_pgoff << PAGE_SHIFT;
	unsigned long len = vma->vm_end - vma->vm_start;

	if (off + len > b->size)
		return -EINVAL;
	return dma_mmap_attrs(shim_dev, vma, (char *)b->vaddr + off,
			      b->paddr + off, len, DMA_ATTR_FORCE_CONTIGUOUS);
}

static struct sg_table *shim_dmabuf_map(struct dma_buf_attachment *attach,
					enum dma_data_direction dir)
{
	struct shim_buf *b = attach->dmabuf->priv;
	struct sg_table *sgt;
	int ret;

	(void)dir;
	sgt = kzalloc(sizeof(*sgt), GFP_KERNEL);
	if (!sgt)
		return ERR_PTR(-ENOMEM);
	ret = sg_alloc_table(sgt, 1, GFP_KERNEL);
	if (ret) {
		kfree(sgt);
		return ERR_PTR(ret);
	}
	sg_dma_address(sgt->sgl) = b->paddr;
	sg_dma_len(sgt->sgl) = b->size;
	sg_set_page(sgt->sgl, phys_to_page(b->paddr), b->size, 0);
	return sgt;
}

static void shim_dmabuf_unmap(struct dma_buf_attachment *attach,
			      struct sg_table *sgt,
			      enum dma_data_direction dir)
{
	(void)attach; (void)dir;
	if (sgt) {
		sg_free_table(sgt);
		kfree(sgt);
	}
}

static int shim_dmabuf_begin_cpu_access(struct dma_buf *dmabuf,
					enum dma_data_direction dir)
{
	(void)dmabuf; (void)dir;
	return 0;
}

static int shim_dmabuf_end_cpu_access(struct dma_buf *dmabuf,
				      enum dma_data_direction dir)
{
	(void)dmabuf; (void)dir;
	return 0;
}

static void shim_dmabuf_release(struct dma_buf *dmabuf)
{
	struct shim_buf *b = dmabuf->priv;
	b->dbuf = NULL;
}

static const struct dma_buf_ops shim_dmabuf_ops = {
	.map_dma_buf = shim_dmabuf_map,
	.unmap_dma_buf = shim_dmabuf_unmap,
	.mmap = shim_dmabuf_mmap,
	.begin_cpu_access = shim_dmabuf_begin_cpu_access,
	.end_cpu_access = shim_dmabuf_end_cpu_access,
	.release = shim_dmabuf_release,
};

static int shim_buf_export(struct shim_buf *b)
{
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	int ret;

	if (b->dbuf)
		return 0;

	exp_info.ops = &shim_dmabuf_ops;
	exp_info.size = b->size;
	exp_info.flags = O_RDWR;
	exp_info.priv = b;
	exp_info.exp_name = "ion-shim";

	b->dbuf = dma_buf_export(&exp_info);
	if (IS_ERR(b->dbuf)) {
		ret = PTR_ERR(b->dbuf);
		b->dbuf = NULL;
		return ret;
	}
	return 0;
}

static struct shim_buf *shim_alloc(size_t len)
{
	struct shim_buf *b;
	size_t size = PAGE_ALIGN(len);
	void *v;
	dma_addr_t pa;

	if (!size)
		return ERR_PTR(-EINVAL);
	v = dma_alloc_attrs(shim_dev, size, &pa, GFP_KERNEL,
			    DMA_ATTR_FORCE_CONTIGUOUS);
	if (!v)
		return ERR_PTR(-ENOMEM);
	memset(v, 0, size);
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b) {
		dma_free_attrs(shim_dev, size, v, pa, DMA_ATTR_FORCE_CONTIGUOUS);
		return ERR_PTR(-ENOMEM);
	}
	b->id = shim_next_id++;
	b->vaddr = v;
	b->paddr = pa;
	b->size = size;
	mutex_lock(&shim_lock);
	list_add_tail(&b->node, &shim_list);
	mutex_unlock(&shim_lock);
	return b;
}

static int shim_do_alloc(void __user *uarg, unsigned int sz)
{
	struct shim_buf *b;

	if (sz == sizeof(struct aw_ion_alloc_info64)) {
		struct aw_ion_alloc_info64 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		b = shim_alloc((size_t)d.len);
		if (IS_ERR(b))
			return PTR_ERR(b);
		d.handle = (__u64)(unsigned long)b->id;
		if (copy_to_user(uarg, &d, sizeof(d)))
			return -EFAULT;
		pr_info("ion-shim64: alloc id=%u size=%zu phys=%pad\n",
			b->id, b->size, &b->paddr);
		return 0;
	}
	if (sz == sizeof(struct ion_alloc_data32)) {
		struct ion_alloc_data32 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		b = shim_alloc(d.len);
		if (IS_ERR(b))
			return PTR_ERR(b);
		d.handle = b->id;
		if (copy_to_user(uarg, &d, sizeof(d)))
			return -EFAULT;
		pr_info("ion-shim32: alloc id=%u size=%zu phys=%pad\n",
			b->id, b->size, &b->paddr);
		return 0;
	}
	pr_warn("ion-shim: alloc with unexpected size %u\n", sz);
	return -ENOTTY;
}

static int shim_do_free(void __user *uarg, unsigned int sz)
{
	struct shim_buf *b = NULL;
	__u32 id;

	if (sz == sizeof(struct aw_ion_handle_data64)) {
		struct aw_ion_handle_data64 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		id = (__u32)(unsigned long)d.handle;
	} else if (sz == sizeof(struct ion_handle_data32)) {
		struct ion_handle_data32 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		id = d.handle;
	} else {
		return -ENOTTY;
	}

	mutex_lock(&shim_lock);
	b = shim_find(id);
	if (b)
		list_del(&b->node);
	mutex_unlock(&shim_lock);
	if (!b)
		return -EINVAL;
	dma_free_attrs(shim_dev, b->size, b->vaddr, b->paddr,
		       DMA_ATTR_FORCE_CONTIGUOUS);
	kfree(b);
	return 0;
}

static int shim_do_fd(void __user *uarg, unsigned int sz)
{
	struct shim_buf *b;
	__u64 id;
	int fd, ret = 0;

	if (sz == sizeof(struct aw_ion_fd_data64)) {
		struct aw_ion_fd_data64 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		id = d.handle;
		mutex_lock(&shim_lock);
		b = shim_find((__u32)id);
		if (!b) {
			mutex_unlock(&shim_lock);
			return -EINVAL;
		}
		ret = shim_buf_export(b);
		if (!ret) {
			fd = dma_buf_fd(b->dbuf, O_RDWR);
			if (fd < 0) {
				ret = fd;
			} else {
				d.fd = fd;
				ret = copy_to_user(uarg, &d, sizeof(d)) ? -EFAULT : 0;
			}
		}
		mutex_unlock(&shim_lock);
		return ret;
	}
	if (sz == sizeof(struct ion_fd_data32)) {
		struct ion_fd_data32 d;
		if (copy_from_user(&d, uarg, sizeof(d)))
			return -EFAULT;
		mutex_lock(&shim_lock);
		b = shim_find(d.handle);
		if (!b) {
			mutex_unlock(&shim_lock);
			return -EINVAL;
		}
		ret = shim_buf_export(b);
		if (!ret) {
			fd = dma_buf_fd(b->dbuf, O_RDWR);
			if (fd < 0) {
				ret = fd;
			} else {
				d.fd = fd;
				ret = copy_to_user(uarg, &d, sizeof(d)) ? -EFAULT : 0;
			}
		}
		mutex_unlock(&shim_lock);
		return ret;
	}
	return -ENOTTY;
}

static int shim_do_custom(void __user *uarg, unsigned int sz)
{
	__u32 cmd;
	__u64 argp;

	if (sz == sizeof(struct aw_ion_custom_info64)) {
		struct aw_ion_custom_info64 c;
		if (copy_from_user(&c, uarg, sizeof(c)))
			return -EFAULT;
		cmd = c.cmd;
		argp = c.arg;
	} else if (sz == sizeof(struct ion_custom_data32)) {
		struct ion_custom_data32 c;
		if (copy_from_user(&c, uarg, sizeof(c)))
			return -EFAULT;
		cmd = c.cmd;
		argp = c.arg;
	} else {
		return -ENOTTY;
	}

	switch (cmd) {
	case AW_ION_CUSTOM_FLUSH_RANGE:
	case 6: /* FLUSH_ALL */
		return 0;
	case AW_ION_CUSTOM_POOL_INFO: {
		__u32 info[4] = { 0, 0, 0, 0 };
		return copy_to_user((void __user *)(unsigned long)argp, info,
				    sizeof(info)) ? -EFAULT : 0;
	}
	case AW_ION_CUSTOM_PHYS_ADDR: {
		/*
		 * 32-bit: { u32 handle; u32 phys; u32 size; }
		 * 64-bit: { u64 handle; u32 phys; u32 size; }
		 */
		__u32 pa;
		__u64 handle;
		struct shim_buf *b;
		unsigned int hlen = (sz == sizeof(struct aw_ion_custom_info64)) ? 8 : 4;
		unsigned int poff = hlen;

		if (copy_from_user(&handle, (void __user *)(unsigned long)argp,
				   hlen))
			return -EFAULT;
		handle &= (hlen == 8) ? ~0ULL : 0xffffffffULL;
		mutex_lock(&shim_lock);
		b = shim_find((__u32)handle);
		mutex_unlock(&shim_lock);
		if (!b)
			return -EINVAL;
		pa = (__u32)b->paddr;
		if (copy_to_user((void __user *)(unsigned long)argp + poff, &pa,
				 sizeof(pa)))
			return -EFAULT;
		return 0;
	}
	default:
		pr_warn("ion-shim: unknown custom cmd %u\n", cmd);
		return -ENOTTY;
	}
}

static long shim_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	unsigned int nr = _IOC_NR(cmd), sz = _IOC_SIZE(cmd);
	void __user *uarg = (void __user *)arg;

	if (cmd == _IO('I', 0x5a)) {
		struct shim_buf *bb;
		pr_info("ion-shim: SCAN begin\n");
		list_for_each_entry(bb, &shim_list, node) {
			unsigned char *p = bb->vaddr;
			unsigned long i, nz = 0, sc = 0;
			for (i = 0; i < bb->size; i++) {
				if (p[i])
					nz++;
				if (i + 3 < bb->size && p[i] == 0 &&
				    p[i + 1] == 0 && p[i + 2] == 0 && p[i + 3] == 1)
					sc++;
			}
			pr_info("ion-shim: SCAN id=%u phys=%pad size=%zu nonzero=%lu startcodes=%lu\n",
				bb->id, &bb->paddr, bb->size, nz, sc);
		}
		pr_info("ion-shim: SCAN end\n");
		return 0;
	}

	switch (nr) {
	case 0:
		return shim_do_alloc(uarg, sz);
	case 1:
		return shim_do_free(uarg, sz);
	case 2:
	case 4:
		return shim_do_fd(uarg, sz);
	case 5: /* import: not needed */
		return -ENOTTY;
	case 6:
		return shim_do_custom(uarg, sz);
	case 7: /* sync: coherent memory */
		return 0;
	default:
		pr_warn("ion-shim: unknown ioctl cmd=0x%x nr=%u size=%u\n",
			cmd, nr, sz);
		return -ENOTTY;
	}
}

static int shim_open(struct inode *inode, struct file *filp) { return 0; }

static int shim_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations shim_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = shim_ioctl,
	.compat_ioctl = shim_ioctl,
	.open = shim_open,
	.release = shim_release,
	.llseek = no_llseek,
};

static struct miscdevice shim_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ion",
	.fops = &shim_fops,
	.mode = 0666,
};

static int __init ion_shim_init(void)
{
	struct platform_device *pdev;
	int ret;

	pdev = platform_device_register_simple("ion-shim", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	shim_dev = &pdev->dev;
	ret = dma_set_coherent_mask(shim_dev, DMA_BIT_MASK(32));
	if (ret)
		dev_warn(shim_dev, "coherent mask: %d\n", ret);

	ret = misc_register(&shim_misc);
	if (ret) {
		platform_device_unregister(pdev);
		return ret;
	}
	pr_info("ion-shim: /dev/ion ready (CMA backed, 32/64-bit ABI)\n");
	return 0;
}

static void __exit ion_shim_exit(void)
{
	struct shim_buf *b, *tmp;

	misc_deregister(&shim_misc);
	list_for_each_entry_safe(b, tmp, &shim_list, node) {
		list_del(&b->node);
		dma_free_attrs(shim_dev, b->size, b->vaddr, b->paddr,
			       DMA_ATTR_FORCE_CONTIGUOUS);
		kfree(b);
	}
	platform_device_unregister(to_platform_device(shim_dev));
}

module_init(ion_shim_init);
module_exit(ion_shim_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("CMA-backed /dev/ion shim for Allwinner CedarX blobs (32/64-bit ABI)");
