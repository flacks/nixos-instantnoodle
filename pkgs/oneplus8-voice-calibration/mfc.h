/* SPDX-License-Identifier: GPL-2.0-only */
/* Stock SM8250 mono-to-stereo receive setup; diagnostic use only. */
#ifndef ONEPLUS8_VOICE_MFC_H
#define ONEPLUS8_VOICE_MFC_H

struct voice_mfc_header {
	struct apr_hdr hdr;
	__le32 memory_handle;
	__le64 memory_address;
	__le32 memory_size;
	__le32 module_id;
	__le32 parameter_id;
	__le16 parameter_size;
	__le16 reserved;
} __packed;

struct voice_mfc_mixer {
	__le32 index;
	__le16 output_channels;
	__le16 input_channels;
	__le16 output_map[2];
	__le16 input_map;
	__le16 coefficients[2];
	__le16 reserved;
} __packed;

struct voice_mfc_format {
	__le32 sample_rate;
	__le16 bits_per_sample;
	__le16 channels;
	__le16 channel_map[32];
} __packed;

static void voice_mfc_header_init(struct voice_mfc_header *header,
				  u32 parameter, u16 size)
{
	header->hdr.pkt_size = sizeof(*header) + size;
	header->hdr.opcode = 0x0001133d; /* VSS_ICOMMON_CMD_SET_PARAM_V2 */
	header->memory_size = cpu_to_le32(12 + size);
	header->module_id = cpu_to_le32(0x00010912); /* AUDPROC_MODULE_ID_MFC */
	header->parameter_id = cpu_to_le32(parameter);
	header->parameter_size = cpu_to_le16(size);
}

static int voice_mfc_configure(struct q6voice_session *session,
			       const bool *invalidated,
			       int *mixer_result, int *format_result)
{
	struct {
		struct voice_mfc_header header;
		struct voice_mfc_mixer data;
	} __packed mixer = {};
	struct {
		struct voice_mfc_header header;
		struct voice_mfc_format data;
	} __packed format = {};

	*mixer_result = -EINPROGRESS;
	*format_result = -EINPROGRESS;
	if (READ_ONCE(*invalidated))
		return -ESHUTDOWN;

	/* One mono voice input at unity gain to each physical speaker. */
	voice_mfc_header_init(&mixer.header, 0x00010342, sizeof(mixer.data));
	mixer.data.output_channels = cpu_to_le16(2);
	mixer.data.input_channels = cpu_to_le16(1);
	mixer.data.output_map[0] = cpu_to_le16(1); /* Front left */
	mixer.data.output_map[1] = cpu_to_le16(2); /* Front right */
	mixer.data.input_map = cpu_to_le16(1);
	mixer.data.coefficients[0] = cpu_to_le16(1 << 14);
	mixer.data.coefficients[1] = cpu_to_le16(1 << 14);
	*mixer_result = q6voice_common_send(session, &mixer.header.hdr);
	if (*mixer_result || READ_ONCE(*invalidated))
		return *mixer_result ?: -ESHUTDOWN;

	voice_mfc_header_init(&format.header, 0x00010913, sizeof(format.data));
	format.data.sample_rate = cpu_to_le32(48000);
	format.data.bits_per_sample = cpu_to_le16(16);
	format.data.channels = cpu_to_le16(2);
	format.data.channel_map[0] = cpu_to_le16(1);
	format.data.channel_map[1] = cpu_to_le16(2);
	*format_result = q6voice_common_send(session, &format.header.hdr);
	return *format_result ?: (READ_ONCE(*invalidated) ? -ESHUTDOWN : 0);
}

#endif /* ONEPLUS8_VOICE_MFC_H */
