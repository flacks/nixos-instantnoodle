/* Run the real daemon on a private bus with no access to audio hardware. */
#include <assert.h>
#include <stdint.h>
#define snd_pcm_open test_pcm_open
#define snd_pcm_set_params test_pcm_set_params
#define snd_pcm_prepare test_pcm_prepare
#define snd_pcm_close test_pcm_close
#define main daemon_main
#include "q6voiced.c"
#undef main

int test_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
	*pcm = (snd_pcm_t *)(uintptr_t)(stream + 1);
	puts("TEST OPEN");
	return 0;
}

int test_pcm_set_params(snd_pcm_t *pcm, snd_pcm_format_t format,
			snd_pcm_access_t access, unsigned channels, unsigned rate,
			int resample, unsigned latency)
{
	return 0;
}

int test_pcm_prepare(snd_pcm_t *pcm) { return 0; }
int test_pcm_close(snd_pcm_t *pcm) { assert(pcm); puts("TEST CLOSE"); return 0; }

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	return daemon_main(argc, argv);
}
