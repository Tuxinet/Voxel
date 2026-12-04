#version 460
#extension GL_GOOGLE_include_directive : require

// Ray-traced variant: reflections and sun shadows from ray queries (set 3 = RtScene).
#define RT_REFLECTIONS
#include "chunk_translucent.glsl"
