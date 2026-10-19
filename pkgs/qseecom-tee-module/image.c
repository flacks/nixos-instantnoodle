// SPDX-License-Identifier: GPL-2.0-only
/* Contiguous QSEECOM image assembly, following qcom_mdt_read_image() in
 * wrobelda/linux 662435b853d865d360507f5daee6ff309838c5ca.
 * Copyright (C) 2026 Dawid Wróbel <me@dawidwrobel.com>
 * Local changes: bounded ELF32/ELF64 little-endian parsing, non-wrapping split detection,
 * exact segment sizes, and bounded segment filenames. No relocation.
 */
#include <linux/elf.h>
#include <linux/firmware.h>
#include <linux/overflow.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#define QSEE_MAX_IMAGE SZ_16M
#define QSEE_MAX_NAME 64

struct qsee_image_layout {
	size_t packed_size;
	size_t phoff;
	u16 phnum, phentsize;
	bool split, elf64;
};

/* Read only the two fields needed for contiguous assembly, without casting
 * untrusted offsets to possibly unaligned native structs. OnePlus gfp9608 is
 * ELF64; the original reference platform used ELF32. Neither is relocated.
 */
static u64 qsee_segment(const struct firmware *fw,
		       const struct qsee_image_layout *layout, unsigned int n,
		       bool length)
{
	const u8 *p = fw->data + layout->phoff + n * layout->phentsize;

	if (layout->elf64)
		return get_unaligned_le64(p + (length ? offsetof(struct elf64_phdr, p_filesz) :
					       offsetof(struct elf64_phdr, p_offset)));
	return get_unaligned_le32(p + (length ? offsetof(struct elf32_phdr, p_filesz) :
					       offsetof(struct elf32_phdr, p_offset)));
}

static int qsee_image_layout(const struct firmware *fw,
			     struct qsee_image_layout *layout)
{
	const u8 *h = fw->data;
	size_t total, header_size;
	unsigned int i;
	u64 off, len, phoff;

	memset(layout, 0, sizeof(*layout));
	if (fw->size < EI_NIDENT || fw->size > QSEE_MAX_IMAGE ||
	    memcmp(h, ELFMAG, SELFMAG) || h[EI_DATA] != ELFDATA2LSB ||
	    h[EI_VERSION] != EV_CURRENT)
		return -EINVAL;
	if (h[EI_CLASS] == ELFCLASS64) {
		if (fw->size < sizeof(struct elf64_hdr))
			return -EINVAL;
		layout->elf64 = true;
		header_size = sizeof(struct elf64_hdr);
		phoff = get_unaligned_le64(h + offsetof(struct elf64_hdr, e_phoff));
		layout->phnum = get_unaligned_le16(h + offsetof(struct elf64_hdr, e_phnum));
		layout->phentsize = get_unaligned_le16(h + offsetof(struct elf64_hdr, e_phentsize));
		if (layout->phentsize != sizeof(struct elf64_phdr))
			return -EINVAL;
	} else if (h[EI_CLASS] == ELFCLASS32) {
		if (fw->size < sizeof(struct elf32_hdr))
			return -EINVAL;
		header_size = sizeof(struct elf32_hdr);
		phoff = get_unaligned_le32(h + offsetof(struct elf32_hdr, e_phoff));
		layout->phnum = get_unaligned_le16(h + offsetof(struct elf32_hdr, e_phnum));
		layout->phentsize = get_unaligned_le16(h + offsetof(struct elf32_hdr, e_phentsize));
		if (layout->phentsize != sizeof(struct elf32_phdr))
			return -EINVAL;
	} else {
		return -EINVAL;
	}
	if (!layout->phnum || layout->phnum > 100 || phoff < header_size ||
	    phoff > fw->size ||
	    layout->phnum > (fw->size - phoff) / layout->phentsize)
		return -EINVAL;
	layout->phoff = phoff;
	total = fw->size;
	for (i = 0; i < layout->phnum; i++) {
		off = qsee_segment(fw, layout, i, false);
		len = qsee_segment(fw, layout, i, true);
		if (!len)
			continue;
		if (len > QSEE_MAX_IMAGE)
			return -EFBIG;
		if (off > fw->size || len > fw->size - off)
			layout->split = true;
		if (check_add_overflow(total, (size_t)len, &total))
			return -EOVERFLOW;
	}
	layout->packed_size = layout->split ? total : fw->size;
	return layout->packed_size > QSEE_MAX_IMAGE ? -EFBIG : 0;
}

static int qsee_image_read(struct device *dev, const struct firmware *fw,
			   const char *app, void *out, size_t size)
{
	struct qsee_image_layout layout;
	const struct firmware *segment;
	char name[QSEE_MAX_NAME + sizeof(".b00")];
	size_t off;
	unsigned int i;
	u32 len;
	int ret;

	ret = qsee_image_layout(fw, &layout);
	if (ret)
		return ret;
	if (size < layout.packed_size)
		return -ENOSPC;
	memcpy(out, fw->data, fw->size);
	if (!layout.split)
		return 0;
	off = fw->size;
	for (i = 0; i < layout.phnum; i++) {
		len = qsee_segment(fw, &layout, i, true);
		if (!len)
			continue;
		snprintf(name, sizeof(name), "%s.b%02u", app, i);
		ret = request_firmware(&segment, name, dev);
		if (ret)
			return ret;
		if (segment->size != len)
			ret = -EINVAL;
		else
			memcpy(out + off, segment->data, len);
		release_firmware(segment);
		if (ret)
			return ret;
		off += len;
	}
	return 0;
}
