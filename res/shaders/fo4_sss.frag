#version 410 core

// fo4_default.frag with the impostor bake's stacked-transmission channel (14) compiled in (lane IMPOSTORSSS2).
// The loader drops the included file's #version line. Renderer::setupProgram picks it by name only for channel 14.
#define WW_SSS_STACK 1
#include "fo4_default.frag"
