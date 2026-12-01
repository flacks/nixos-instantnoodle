"""Compile the actual SM8250 callbacks and check clock ownership.

Jean Lucas <jean@4ray.co>. No hardware access; CC must target this machine.
"""
from pathlib import Path
import os
import re
import resource
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^static (?:int|void) " + name + r"\([^;]+?\n\{", source, re.M)
    assert match, name
    start = source.index("{", match.start())
    depth, end = 1, start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start():end]


resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
source = Path(sys.argv[1]).read_text()
ops = re.search(r"static const struct snd_soc_ops sm8250_be_ops = \{(.*?)\n\};", source, re.S)
shutdown = re.search(r"\.shutdown\s*=\s*(\w+)", ops[1])[1]
callbacks = function(source, "sm8250_snd_startup")
if shutdown != "qcom_snd_sdw_shutdown":
    callbacks += "\n" + function(source, shutdown)

prefix = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#define SND_SOC_DAIFMT_BP_FP 1
#define SND_SOC_DAIFMT_BC_FC 2
#define SND_SOC_DAIFMT_NB_NF 4
#define SND_SOC_DAIFMT_I2S 8
#define SNDRV_PCM_STREAM_PLAYBACK 0
#define SNDRV_PCM_STREAM_CAPTURE 1
#define MI2S_BCLK_RATE 1536000
enum { PRIMARY_MI2S_RX, SECONDARY_MI2S_RX, TERTIARY_MI2S_RX,
       QUINARY_MI2S_RX, LPI_MI2S_RX_0, LPI_MI2S_TX_3, TX_CODEC_DMA_TX_3, RX_CODEC_DMA_RX_0 };
enum { Q6AFE_LPASS_CLK_ID_PRI_MI2S_IBIT = 100,
       Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT,
       Q6AFE_LPASS_CLK_ID_TER_MI2S_IBIT,
       Q6AFE_LPASS_CLK_ID_QUI_MI2S_IBIT, Q6AFE_LPASS_CLK_ID_INT0_MI2S_IBIT, Q6AFE_LPASS_CLK_ID_INT3_MI2S_IBIT };
struct snd_soc_dai { int id; };
struct snd_soc_pcm_runtime { struct snd_soc_dai *cpu, *codec; void *dev; };
struct snd_pcm_substream { struct snd_soc_pcm_runtime *rtd; };
#define snd_soc_substream_to_rtd(s) ((s)->rtd)
#define snd_soc_rtd_to_cpu(r, i) ((void)(i), (r)->cpu)
#define snd_soc_rtd_to_codec(r, i) ((void)(i), (r)->codec)
static int requests, last_clock, last_dir, sdw_starts, sdw_stops, errors;
static int disable_result;
static unsigned last_rate;
#define dev_err(dev, fmt, ...) ((void)(dev), (void)(fmt), (void)++errors)
static int snd_soc_dai_set_sysclk(struct snd_soc_dai *dai, int clock,
                                 unsigned rate, int direction)
{
    (void)dai;
    requests++; last_clock = clock; last_rate = rate; last_dir = direction;
    return rate ? 0 : disable_result;
}
static int snd_soc_dai_set_fmt(struct snd_soc_dai *dai, unsigned fmt)
{ (void)dai; (void)fmt; return 0; }
static int qcom_snd_sdw_startup(struct snd_pcm_substream *s)
{ (void)s; sdw_starts++; return 0; }
static void qcom_snd_sdw_shutdown(struct snd_pcm_substream *s)
{ (void)s; sdw_stops++; }
'''

tests = r'''
int main(void)
{
    struct snd_soc_dai cpu = {0}, codec = {0};
    struct snd_soc_pcm_runtime rtd = { &cpu, &codec, NULL };
    struct snd_pcm_substream stream = { &rtd };
    const int ids[] = { PRIMARY_MI2S_RX, SECONDARY_MI2S_RX,
                        TERTIARY_MI2S_RX, QUINARY_MI2S_RX, LPI_MI2S_RX_0, LPI_MI2S_TX_3 };
    const int clocks[] = { Q6AFE_LPASS_CLK_ID_PRI_MI2S_IBIT,
                          Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT,
                          Q6AFE_LPASS_CLK_ID_TER_MI2S_IBIT,
                          Q6AFE_LPASS_CLK_ID_QUI_MI2S_IBIT, Q6AFE_LPASS_CLK_ID_INT0_MI2S_IBIT, Q6AFE_LPASS_CLK_ID_INT3_MI2S_IBIT };
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        cpu.id = ids[i];
        for (int repeat = 0; repeat < 100; repeat++) {
            requests = sdw_starts = sdw_stops = errors = 0;
            disable_result = 0;
            assert(sm8250_snd_startup(&stream) == 0);
            assert(requests == 1 && last_clock == clocks[i]);
            assert(last_rate == MI2S_BCLK_RATE && last_dir == (ids[i] == LPI_MI2S_TX_3));
            SHUTDOWN(&stream);
            assert(requests == 2 && last_clock == clocks[i]);
            assert(last_rate == 0 && last_dir == (ids[i] == LPI_MI2S_TX_3));
            assert(sdw_starts == 1 && sdw_stops == 1 && errors == 0);
        }
    }
    const int unaffected[] = { TX_CODEC_DMA_TX_3, RX_CODEC_DMA_RX_0, 999 };
    for (unsigned i = 0; i < sizeof(unaffected) / sizeof(unaffected[0]); i++) {
        cpu.id = unaffected[i]; requests = sdw_starts = sdw_stops = 0;
        assert(sm8250_snd_startup(&stream) == 0);
        SHUTDOWN(&stream);
        assert(requests == 0 && sdw_starts == 1 && sdw_stops == 1);
    }
    cpu.id = TERTIARY_MI2S_RX;
    requests = sdw_starts = sdw_stops = errors = 0;
    assert(sm8250_snd_startup(&stream) == 0);
    disable_result = -ETIMEDOUT;
    SHUTDOWN(&stream);
    assert(requests == 2 && last_rate == 0 && sdw_stops == 1 && errors == 1);
    puts("SM8250 clock shutdown: 600 paired cycles, unrelated paths and failed-disable cleanup passed");
    return 0;
}
'''.replace("SHUTDOWN", shutdown)

with tempfile.TemporaryDirectory(prefix="sm8250-mi2s-fixture-") as temporary:
    directory = Path(temporary)
    fixture, executable = directory / "fixture.c", directory / "fixture"
    fixture.write_text(prefix + callbacks + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                    "-Werror", str(fixture), "-o", str(executable)], check=True, timeout=60)
    subprocess.run([str(executable)], check=True, timeout=5)
