/*
 * Stand-in for vitaGL's source/shared.h, so vitaGL's GLSL to Cg translator (glsl_utils.c and its
 * preprocessor) builds on the desktop. Only what the translator uses. See main.c.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char GLboolean;
typedef unsigned int GLenum;
typedef int GLint;
typedef unsigned int GLuint;
typedef int GLsizei;
typedef char GLchar;
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31

typedef enum {
  VGL_TYPE_NONE,
  VGL_TYPE_TEXCOORD,
  VGL_TYPE_TEXCOORD_CENTROID,
  VGL_TYPE_COLOR,
  VGL_TYPE_COLOR_CENTROID,
  VGL_TYPE_FOG,
  VGL_TYPE_FOG_CENTROID,
  VGL_TYPE_CLIP,
} vglSemanticType;

typedef enum { VGL_MODE_SHADER_PAIR, VGL_MODE_GLOBAL, VGL_MODE_POSTPONED } vglSemanticMode;

#define VERTEX_ATTRIBS_NUM 16
#define MAX_CG_TEXCOORD_ID 10
#define MAX_CG_COLOR_ID 2
typedef struct {
  char texcoord_names[MAX_CG_TEXCOORD_ID][64];
  char color_names[MAX_CG_COLOR_ID][64];
  GLboolean texcoord_used[MAX_CG_TEXCOORD_ID];
  GLboolean color_used[MAX_CG_COLOR_ID];
} binds_map;

#define SCE_GXM_MAX_TEXTURE_UNITS 16
typedef struct {
  char name[64];
} glsl_samplers_info;

typedef struct {
  GLenum type;
  GLboolean is_glsl;
  binds_map semantics;
  glsl_samplers_info sized_samplers[SCE_GXM_MAX_TEXTURE_UNITS];
  uint8_t sized_samplers_num;
  const void* prog;
  uint32_t size;
  char* source;
} shader;

#define min(a, b) ((a) < (b) ? (a) : (b))
#define vgl_memset memset
#define vgl_fast_memcpy memcpy
#define sceClibMemcpy memcpy
#define sceClibMemmove memmove
#define vglMalloc malloc
#define vgl_free free
#define vgl_realloc realloc
#define vgl_log(...) fprintf(stderr, __VA_ARGS__)

void vglAddSemanticBinding(const GLchar* varying, GLint index, GLenum type);
