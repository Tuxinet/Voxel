#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require

// Ray-traced variant: reflections and sun shadows from ray queries (set 3 = RtScene).
#define RT_REFLECTIONS
#define MIST_RT_SHADOWS
#include "chunk_translucent.glsl"
