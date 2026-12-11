// GLES 3.2 backend for gpu.h (shard s5_gles3_renderer). Built only when
// PC_GPU_GLES3 is defined (Android/Quest); empty on the PC build, which uses
// gpu_gl.cpp. Implement all 36 gpu_* functions plus the optional gpu_mv_* hooks.
#if defined(PC_GPU_GLES3)
#include "gpu.h"
#endif