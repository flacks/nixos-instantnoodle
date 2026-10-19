// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include "q6voice.h"
#include "q6voice-pcm.h"

#define VOICE_RATE	16000
#define VOICE_PERIOD	640
#define VOICE_BUFFER	(VOICE_PERIOD * 16)

struct voice_endpoint {
	struct platform_device *audio;
	struct snd_card *card;
	/* Serialize owner lifetime and stream close against fault handling. */
	struct mutex lock;
	/* Stream callbacks take the ALSA stream lock before this buffer lock. */
	spinlock_t buffer_lock;
	struct snd_pcm_substream *streams[2];
	unsigned int position[2];
	unsigned int queued;
	bool pending;
	bool running[2];
	bool available;
	bool connected;
	bool retained;
	struct q6voice_session *mvm;
	struct q6voice_session *cvp;
	struct q6voice_pcm *owner;
	struct delayed_work fault_work;
};

static struct voice_endpoint *endpoint;
static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Enable the experimental OnePlus 8 call PCM endpoint");

static const struct snd_pcm_hardware voice_hardware = {
	.info = SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_MMAP |
		SNDRV_PCM_INFO_MMAP_VALID | SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_16000,
	.rate_min = VOICE_RATE,
	.rate_max = VOICE_RATE,
	.channels_min = 1,
	.channels_max = 1,
	.buffer_bytes_max = VOICE_BUFFER,
	.period_bytes_min = VOICE_PERIOD,
	.period_bytes_max = VOICE_PERIOD,
	.periods_min = 2,
	.periods_max = 16,
};

static void voice_transfer(struct voice_endpoint *ep, void *frame, size_t bytes,
			   int direction)
{
	struct snd_pcm_substream *substream;
	struct snd_pcm_runtime *runtime;
	snd_pcm_sframes_t available;
	unsigned long flags, buffer_flags;
	unsigned int position, size, first, copy;
	bool elapsed = false, xrun = false;

	spin_lock_irqsave(&ep->buffer_lock, buffer_flags);
	substream = ep->streams[direction];
	spin_unlock_irqrestore(&ep->buffer_lock, buffer_flags);
	if (!substream)
		return;

	/* Close/hw_free drain the PCM owner before freeing this substream. */
	snd_pcm_stream_lock_irqsave(substream, flags);
	spin_lock_irqsave(&ep->buffer_lock, buffer_flags);
	if (!ep->available || !ep->running[direction] ||
	    ep->streams[direction] != substream || !snd_pcm_running(substream))
		goto unlock;
	runtime = substream->runtime;
	size = snd_pcm_lib_buffer_bytes(substream);
	if (bytes != VOICE_PERIOD || !runtime->dma_area || size < bytes) {
		xrun = true;
		goto unlock;
	}
	available = direction == SNDRV_PCM_STREAM_CAPTURE ?
		snd_pcm_capture_hw_avail(runtime) : snd_pcm_playback_hw_avail(runtime);
	if (available < 0) {
		xrun = true;
		goto unlock;
	}
	copy = bytes;
	if ((snd_pcm_uframes_t)available < bytes_to_frames(runtime, bytes)) {
		if (direction == SNDRV_PCM_STREAM_PLAYBACK &&
		    runtime->state == SNDRV_PCM_STATE_DRAINING) {
			/* Consume the final tail, leaving the rest of the frame silent. */
			copy = frames_to_bytes(runtime, available);
		} else {
			/* The owner's zero-filled frame stays silent on underrun. */
			xrun = true;
			goto unlock;
		}
	}
	position = direction == SNDRV_PCM_STREAM_CAPTURE ?
		ep->position[direction] : ep->queued;
	first = min_t(unsigned int, copy, size - position);
	if (direction == SNDRV_PCM_STREAM_CAPTURE) {
		memcpy(runtime->dma_area + position, frame, first);
		memcpy(runtime->dma_area, frame + first, copy - first);
		ep->position[direction] = (position + bytes) % size;
		elapsed = true;
	} else {
		memcpy(frame, runtime->dma_area + position, first);
		memcpy(frame + first, runtime->dma_area, copy - first);
		ep->queued = (position + bytes) % size;
		ep->pending = true;
	}
unlock:
	spin_unlock_irqrestore(&ep->buffer_lock, buffer_flags);
	if (xrun)
		snd_pcm_stop(substream, SNDRV_PCM_STATE_XRUN);
	else if (elapsed)
		snd_pcm_period_elapsed_under_stream_lock(substream);
	snd_pcm_stream_unlock_irqrestore(substream, flags);
}

static void voice_capture(void *cookie, const void *frame, size_t bytes)
{
	voice_transfer(cookie, (void *)frame, bytes, SNDRV_PCM_STREAM_CAPTURE);
}

static void voice_playback(void *cookie, void *frame, size_t bytes)
{
	voice_transfer(cookie, frame, bytes, SNDRV_PCM_STREAM_PLAYBACK);
}

static void voice_playback_done(void *cookie, size_t bytes)
{
	struct voice_endpoint *ep = cookie;
	struct snd_pcm_substream *substream;
	unsigned long flags, buffer_flags;
	bool elapsed = false;

	spin_lock_irqsave(&ep->buffer_lock, buffer_flags);
	substream = ep->streams[SNDRV_PCM_STREAM_PLAYBACK];
	spin_unlock_irqrestore(&ep->buffer_lock, buffer_flags);
	if (!substream)
		return;

	snd_pcm_stream_lock_irqsave(substream, flags);
	spin_lock_irqsave(&ep->buffer_lock, buffer_flags);
	if (ep->pending && bytes == VOICE_PERIOD && ep->available &&
	    ep->streams[SNDRV_PCM_STREAM_PLAYBACK] == substream) {
		ep->pending = false;
		ep->position[SNDRV_PCM_STREAM_PLAYBACK] = ep->queued;
		elapsed = ep->running[SNDRV_PCM_STREAM_PLAYBACK] &&
			snd_pcm_running(substream);
	}
	spin_unlock_irqrestore(&ep->buffer_lock, buffer_flags);
	if (elapsed)
		snd_pcm_period_elapsed_under_stream_lock(substream);
	snd_pcm_stream_unlock_irqrestore(substream, flags);
}

static const struct q6voice_pcm_ops voice_buffer_ops = {
	.owner = THIS_MODULE,
	.capture = voice_capture,
	.playback = voice_playback,
	.playback_done = voice_playback_done,
};

/* Caller holds ep->lock, never an ALSA stream or buffer lock. */
static int voice_quiesce(struct voice_endpoint *ep)
{
	unsigned long flags;
	int direction, ret;

	/* The watcher takes ep->lock; a synchronous cancel here would deadlock. */
	cancel_delayed_work(&ep->fault_work);
	spin_lock_irqsave(&ep->buffer_lock, flags);
	ep->available = false;
	ep->running[0] = false;
	ep->running[1] = false;
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	for (direction = 0; direction < 2; direction++) {
		if (ep->streams[direction])
			snd_pcm_stop_xrun(ep->streams[direction]);
	}
	if (!ep->owner)
		return ep->retained ? -EIO : 0;
	ret = q6voice_pcm_destroy(ep->owner);
	if (ret) {
		ep->retained = true;
		return ret;
	}
	ep->owner = NULL;
	ep->retained = false;
	return 0;
}

static void voice_check_fault(struct work_struct *work)
{
	struct voice_endpoint *ep = container_of(to_delayed_work(work),
						struct voice_endpoint, fault_work);

	mutex_lock(&ep->lock);
	if (ep->owner && ep->available) {
		if (q6voice_pcm_error(ep->owner))
			/* Wake mmap/poll and blocked I/O before attempting DSP teardown. */
			voice_quiesce(ep);
		else
			schedule_delayed_work(&ep->fault_work, msecs_to_jiffies(20));
	}
	mutex_unlock(&ep->lock);
}

static int voice_open(struct snd_pcm_substream *substream)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	unsigned long flags;
	int ret;

	substream->runtime->hw = voice_hardware;
	ret = snd_pcm_hw_constraint_integer(substream->runtime,
					    SNDRV_PCM_HW_PARAM_PERIODS);
	if (ret < 0)
		return ret;
	ret = 0;
	mutex_lock(&ep->lock);
	if (!ep->connected || ep->retained) {
		ret = -ENOTCONN;
	} else {
		spin_lock_irqsave(&ep->buffer_lock, flags);
		ep->streams[substream->stream] = substream;
		spin_unlock_irqrestore(&ep->buffer_lock, flags);
	}
	mutex_unlock(&ep->lock);
	return ret;
}

static int voice_sync_stop(struct snd_pcm_substream *substream)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	int ret;

	mutex_lock(&ep->lock);
	ret = voice_quiesce(ep);
	mutex_unlock(&ep->lock);
	return ret;
}

static int voice_close(struct snd_pcm_substream *substream)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	unsigned long flags;
	int ret;

	mutex_lock(&ep->lock);
	ret = voice_quiesce(ep);
	spin_lock_irqsave(&ep->buffer_lock, flags);
	ep->streams[substream->stream] = NULL;
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	mutex_unlock(&ep->lock);
	return ret;
}

static int voice_prepare(struct snd_pcm_substream *substream)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	unsigned long flags;
	int ret = 0;

	mutex_lock(&ep->lock);
	if (!ep->connected || ep->retained) {
		ret = -ENOTCONN;
		goto unlock;
	}
	if (ep->owner && q6voice_pcm_error(ep->owner)) {
		ret = voice_quiesce(ep);
		if (ret)
			goto unlock;
	}
	spin_lock_irqsave(&ep->buffer_lock, flags);
	ep->running[substream->stream] = false;
	ep->position[substream->stream] = 0;
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		ep->queued = 0;
		ep->pending = false;
	}
	memset(substream->runtime->dma_area, 0, snd_pcm_lib_buffer_bytes(substream));
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	if (!ep->owner) {
		ep->owner = q6voice_pcm_create(&ep->audio->dev, ep->mvm, ep->cvp,
					       BIT_ULL(32), VOICE_RATE,
					       &voice_buffer_ops, ep);
		if (IS_ERR(ep->owner)) {
			ret = PTR_ERR(ep->owner);
			ep->owner = NULL;
			goto unlock;
		}
		ret = q6voice_pcm_start(ep->owner);
		if (ret) {
			voice_quiesce(ep);
			goto unlock;
		}
	}
	spin_lock_irqsave(&ep->buffer_lock, flags);
	ep->available = true;
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	schedule_delayed_work(&ep->fault_work, msecs_to_jiffies(20));
unlock:
	mutex_unlock(&ep->lock);
	return ret;
}

static int voice_trigger(struct snd_pcm_substream *substream, int command)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&ep->buffer_lock, flags);
	switch (command) {
	case SNDRV_PCM_TRIGGER_START:
		if (!ep->available)
			ret = -ENOTCONN;
		else
			ep->running[substream->stream] = true;
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
		ep->running[substream->stream] = false;
		break;
	default:
		ret = -EINVAL;
	}
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	return ret;
}

static snd_pcm_uframes_t voice_pointer(struct snd_pcm_substream *substream)
{
	struct voice_endpoint *ep = snd_pcm_substream_chip(substream);
	unsigned long flags;
	snd_pcm_uframes_t frames;

	spin_lock_irqsave(&ep->buffer_lock, flags);
	frames = bytes_to_frames(substream->runtime, ep->position[substream->stream]);
	spin_unlock_irqrestore(&ep->buffer_lock, flags);
	return frames;
}

static const struct snd_pcm_ops voice_pcm_ops = {
	.open = voice_open,
	.close = voice_close,
	.hw_free = voice_sync_stop,
	.prepare = voice_prepare,
	.trigger = voice_trigger,
	.sync_stop = voice_sync_stop,
	.pointer = voice_pointer,
};

static int voice_connect(struct device *dev, struct q6voice_session *mvm,
			 struct q6voice_session *cvp, void **cookie)
{
	struct voice_endpoint *ep = endpoint;
	int ret = 0;

	*cookie = NULL;
	mutex_lock(&ep->lock);
	if (ep->connected || ep->retained) {
		ret = -EBUSY;
	} else {
		ep->mvm = mvm;
		ep->cvp = cvp;
		ep->connected = true;
		*cookie = ep;
	}
	mutex_unlock(&ep->lock);
	return ret;
}

static int voice_disconnect(void *cookie)
{
	struct voice_endpoint *ep = cookie;
	int ret;

	mutex_lock(&ep->lock);
	ep->connected = false;
	ret = voice_quiesce(ep);
	if (!ret) {
		ep->mvm = NULL;
		ep->cvp = NULL;
	}
	mutex_unlock(&ep->lock);
	return ret;
}

static const struct q6voice_client_ops voice_client_ops = {
	.owner = THIS_MODULE,
	.start = voice_connect,
	.stop = voice_disconnect,
};

static int __init voice_endpoint_init(void)
{
	struct of_phandle_args args;
	struct device_node *node;
	struct snd_pcm *pcm;
	int ret;

	if (!arm || !of_machine_is_compatible("oneplus,instantnoodle"))
		return -EINVAL;
	endpoint = kzalloc_obj(*endpoint, GFP_KERNEL);
	if (!endpoint)
		return -ENOMEM;
	mutex_init(&endpoint->lock);
	spin_lock_init(&endpoint->buffer_lock);
	INIT_DELAYED_WORK(&endpoint->fault_work, voice_check_fault);
	node = of_find_compatible_node(NULL, NULL, "qcom,q6asm-dais");
	if (!node) {
		ret = -ENODEV;
		goto free;
	}
	ret = of_parse_phandle_with_args(node, "iommus", "#iommu-cells", 0, &args);
	if (!ret) {
		of_node_put(args.np);
		if (args.args_count != 2 || args.args[0] != 0x1801 || args.args[1])
			ret = -EINVAL;
	}
	if (!ret)
		endpoint->audio = of_find_device_by_node(node);
	of_node_put(node);
	if (ret)
		goto free;
	if (!endpoint->audio) {
		ret = -ENODEV;
		goto free;
	}
	ret = snd_card_new(&endpoint->audio->dev, -1, "Q6Voice", THIS_MODULE, 0,
			   &endpoint->card);
	if (ret)
		goto put_audio;
	strscpy(endpoint->card->driver, "Q6VoicePCM", sizeof(endpoint->card->driver));
	strscpy(endpoint->card->shortname, "Modem Voice", sizeof(endpoint->card->shortname));
	strscpy(endpoint->card->longname, "QDSP6 modem host PCM", sizeof(endpoint->card->longname));
	ret = snd_pcm_new(endpoint->card, "Modem Voice", 0, 1, 1, &pcm);
	if (ret)
		goto free_card;
	pcm->private_data = endpoint;
	strscpy(pcm->name, "Modem Voice", sizeof(pcm->name));
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK, &voice_pcm_ops);
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE, &voice_pcm_ops);
	ret = snd_pcm_set_managed_buffer_all(pcm, SNDRV_DMA_TYPE_VMALLOC, NULL,
					     VOICE_BUFFER, VOICE_BUFFER);
	if (ret)
		goto free_card;
	ret = snd_card_register(endpoint->card);
	if (ret)
		goto free_card;
	ret = q6voice_client_register(Q6VOICE_PATH_VOICEMMODE1, &voice_client_ops);
	if (!ret)
		return 0;
free_card:
	snd_card_free(endpoint->card);
put_audio:
	put_device(&endpoint->audio->dev);
free:
	kfree(endpoint);
	return ret;
}

static void __exit voice_endpoint_exit(void)
{
	/* Open streams and connected or quarantined sessions pin this module. */
	WARN_ON(q6voice_client_unregister(Q6VOICE_PATH_VOICEMMODE1, &voice_client_ops));
	cancel_delayed_work_sync(&endpoint->fault_work);
	snd_card_free(endpoint->card);
	put_device(&endpoint->audio->dev);
	kfree(endpoint);
}

module_init(voice_endpoint_init);
module_exit(voice_endpoint_exit);
MODULE_DESCRIPTION("OnePlus 8 experimental modem host PCM ALSA endpoint");
MODULE_LICENSE("GPL");
