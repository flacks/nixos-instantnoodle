/* SPDX-License-Identifier: GPL-2.0 */
/* Stock CVD receive-volume command; calibration supplies the gain table. */
#ifndef ONEPLUS8_VOICE_VOLUME_H
#define ONEPLUS8_VOICE_VOLUME_H

#define VOICE_RX_VOLUME_MAX_STEP 8

struct voice_rx_volume_command {
	struct apr_hdr hdr;
	__le16 direction;
	__le32 step;
	__le16 ramp_ms;
} __packed;

struct voice_rx_mute_command {
	struct apr_hdr hdr;
	__le16 direction;
	__le16 mute;
	__le16 ramp_ms;
} __packed;

static int voice_rx_mute_set(struct q6voice_session *session, bool mute,
			     const bool *invalidated)
{
	struct voice_rx_mute_command cmd = {};
	int ret;

	static_assert(sizeof(cmd) == APR_HDR_SIZE + 6);
	if (!session || !invalidated)
		return -EINVAL;
	if (READ_ONCE(*invalidated))
		return -ESHUTDOWN;

	/* VSS_IVOLUME_CMD_MUTE_V2 on CVP, RX only; TX mute belongs to CVS. */
	cmd.hdr.pkt_size = sizeof(cmd);
	cmd.hdr.opcode = 0x0001138b;
	cmd.direction = cpu_to_le16(1);
	cmd.mute = cpu_to_le16(mute);
	cmd.ramp_ms = cpu_to_le16(20);
	ret = q6voice_common_send(session, &cmd.hdr);
	return ret ?: (READ_ONCE(*invalidated) ? -ESHUTDOWN : 0);
}

static int voice_rx_volume_set(struct q6voice_session *session,
			       unsigned int step, const bool *invalidated)
{
	struct voice_rx_volume_command cmd = {};
	int ret;

	static_assert(sizeof(cmd) == APR_HDR_SIZE + 8);
	if (!session || !invalidated || step > VOICE_RX_VOLUME_MAX_STEP)
		return -EINVAL;
	if (READ_ONCE(*invalidated))
		return -ESHUTDOWN;

	cmd.hdr.pkt_size = sizeof(cmd);
	cmd.hdr.opcode = 0x000112c2;
	cmd.direction = cpu_to_le16(1);
	cmd.step = cpu_to_le32(step);
	cmd.ramp_ms = cpu_to_le16(20);
	ret = q6voice_common_send(session, &cmd.hdr);
	return ret ?: (READ_ONCE(*invalidated) ? -ESHUTDOWN : 0);
}

#endif /* ONEPLUS8_VOICE_VOLUME_H */
