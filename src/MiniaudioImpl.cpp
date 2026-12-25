// miniaudio and stb_vorbis implementations (external library code, so built with warnings off: CMakeLists.txt)
#define MINIAUDIO_IMPLEMENTATION
#include "MiniaudioConfig.h"

extern "C" void mkaudioNodeMarkRead(ma_node_base* node) { // Tap.h
    for (ma_uint32 i = 0; i < node->outputBusCount; ++i) ma_node_output_bus_set_has_read(&node->pOutputBuses[i], MA_TRUE);
}

#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
