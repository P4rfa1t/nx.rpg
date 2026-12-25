/* Single-translation-unit miniaudio DSP core for nx.rpg jsc-mvz.
 * Device IO, threading, codecs, and waveform generators are disabled so miniaudio provides
 * a minimal, deterministic resampler/mixer driven by libnx audout on Switch and unit tests on host. */
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER

#include "miniaudio.h"
