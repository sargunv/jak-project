/* Stand-in for vitaGL.h for vitaGL's GLSL preprocessor on the desktop (see main.cpp). */
#pragma once
#include <stdio.h>
#define vgl_log(...) fprintf(stderr, __VA_ARGS__)
