// The miniaudio implementation, in its own translation unit so editing lve_audio.cpp doesn't
// recompile the whole library (~15 s).
#ifdef _WIN32
#define NOMINMAX // miniaudio includes windows.h
#endif
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#include "miniaudio/miniaudio.h"
