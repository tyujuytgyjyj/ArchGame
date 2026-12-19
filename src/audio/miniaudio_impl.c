// Single-TU compilation unit for miniaudio (v0.11.26)
#define STB_VORBIS_HEADER_ONLY
#include "miniaudio/stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#include "miniaudio/miniaudio.h"
