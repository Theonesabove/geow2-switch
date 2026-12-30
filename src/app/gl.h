#pragma once

// OpenGL 4.3 core with ARB_clip_control. The entry points are looked up
// once the context exists (gl_load): the Switch's Mesa exports no desktop
// GL symbols, only eglGetProcAddress finds them; Linux goes the same way.
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>

// Every GL function the game calls.
#define GEOW2_GL_FUNCTIONS(X) \
  X(glActiveTexture) \
  X(glAttachShader) \
  X(glBindBuffer) \
  X(glBindBufferBase) \
  X(glBindBufferRange) \
  X(glBindFramebuffer) \
  X(glBindSampler) \
  X(glBindTexture) \
  X(glBindVertexArray) \
  X(glBindVertexBuffer) \
  X(glBlendEquation) \
  X(glBlendEquationSeparate) \
  X(glBlendFunc) \
  X(glBlendFuncSeparate) \
  X(glBlitFramebuffer) \
  X(glBufferData) \
  X(glBufferSubData) \
  X(glClearBufferfv) \
  X(glClientWaitSync) \
  X(glClipControl) \
  X(glCompileShader) \
  X(glCreateProgram) \
  X(glCreateShader) \
  X(glDeleteBuffers) \
  X(glDeleteFramebuffers) \
  X(glDeleteProgram) \
  X(glDeleteSamplers) \
  X(glDeleteShader) \
  X(glDeleteSync) \
  X(glDeleteTextures) \
  X(glDeleteVertexArrays) \
  X(glDisable) \
  X(glDrawArrays) \
  X(glDrawArraysInstanced) \
  X(glDrawBuffers) \
  X(glDrawElementsBaseVertex) \
  X(glEnable) \
  X(glEnableVertexAttribArray) \
  X(glFenceSync) \
  X(glFinish) \
  X(glFlush) \
  X(glFramebufferTexture2D) \
  X(glGenBuffers) \
  X(glGenFramebuffers) \
  X(glGenQueries) \
  X(glGenSamplers) \
  X(glGenTextures) \
  X(glGenVertexArrays) \
  X(glGetIntegerv) \
  X(glGetProgramInfoLog) \
  X(glGetProgramiv) \
  X(glGetQueryObjectiv) \
  X(glGetQueryObjectui64v) \
  X(glGetShaderInfoLog) \
  X(glGetShaderiv) \
  X(glGetString) \
  X(glLinkProgram) \
  X(glMapBufferRange) \
  X(glPixelStorei) \
  X(glQueryCounter) \
  X(glReadPixels) \
  X(glSamplerParameterfv) \
  X(glSamplerParameteri) \
  X(glShaderSource) \
  X(glTexStorage2D) \
  X(glTexSubImage2D) \
  X(glUnmapBuffer) \
  X(glUseProgram) \
  X(glVertexAttribBinding) \
  X(glVertexAttribFormat) \
  X(glVertexBindingDivisor) \
  X(glViewport)

#define GEOW2_GL_DECLARE(f) extern decltype(&::f) geow2_##f;
GEOW2_GL_FUNCTIONS(GEOW2_GL_DECLARE)
#undef GEOW2_GL_DECLARE

#define glActiveTexture geow2_glActiveTexture
#define glAttachShader geow2_glAttachShader
#define glBindBuffer geow2_glBindBuffer
#define glBindBufferBase geow2_glBindBufferBase
#define glBindBufferRange geow2_glBindBufferRange
#define glBindFramebuffer geow2_glBindFramebuffer
#define glBindSampler geow2_glBindSampler
#define glBindTexture geow2_glBindTexture
#define glBindVertexArray geow2_glBindVertexArray
#define glBindVertexBuffer geow2_glBindVertexBuffer
#define glBlendEquation geow2_glBlendEquation
#define glBlendEquationSeparate geow2_glBlendEquationSeparate
#define glBlendFunc geow2_glBlendFunc
#define glBlendFuncSeparate geow2_glBlendFuncSeparate
#define glBlitFramebuffer geow2_glBlitFramebuffer
#define glBufferData geow2_glBufferData
#define glBufferSubData geow2_glBufferSubData
#define glClearBufferfv geow2_glClearBufferfv
#define glClientWaitSync geow2_glClientWaitSync
#define glClipControl geow2_glClipControl
#define glCompileShader geow2_glCompileShader
#define glCreateProgram geow2_glCreateProgram
#define glCreateShader geow2_glCreateShader
#define glDeleteBuffers geow2_glDeleteBuffers
#define glDeleteFramebuffers geow2_glDeleteFramebuffers
#define glDeleteProgram geow2_glDeleteProgram
#define glDeleteSamplers geow2_glDeleteSamplers
#define glDeleteShader geow2_glDeleteShader
#define glDeleteSync geow2_glDeleteSync
#define glDeleteTextures geow2_glDeleteTextures
#define glDeleteVertexArrays geow2_glDeleteVertexArrays
#define glDisable geow2_glDisable
#define glDrawArrays geow2_glDrawArrays
#define glDrawArraysInstanced geow2_glDrawArraysInstanced
#define glDrawBuffers geow2_glDrawBuffers
#define glDrawElementsBaseVertex geow2_glDrawElementsBaseVertex
#define glEnable geow2_glEnable
#define glEnableVertexAttribArray geow2_glEnableVertexAttribArray
#define glFenceSync geow2_glFenceSync
#define glFinish geow2_glFinish
#define glFlush geow2_glFlush
#define glFramebufferTexture2D geow2_glFramebufferTexture2D
#define glGenBuffers geow2_glGenBuffers
#define glGenFramebuffers geow2_glGenFramebuffers
#define glGenQueries geow2_glGenQueries
#define glGenSamplers geow2_glGenSamplers
#define glGenTextures geow2_glGenTextures
#define glGenVertexArrays geow2_glGenVertexArrays
#define glGetIntegerv geow2_glGetIntegerv
#define glGetProgramInfoLog geow2_glGetProgramInfoLog
#define glGetProgramiv geow2_glGetProgramiv
#define glGetQueryObjectiv geow2_glGetQueryObjectiv
#define glGetQueryObjectui64v geow2_glGetQueryObjectui64v
#define glGetShaderInfoLog geow2_glGetShaderInfoLog
#define glGetShaderiv geow2_glGetShaderiv
#define glGetString geow2_glGetString
#define glLinkProgram geow2_glLinkProgram
#define glMapBufferRange geow2_glMapBufferRange
#define glPixelStorei geow2_glPixelStorei
#define glQueryCounter geow2_glQueryCounter
#define glReadPixels geow2_glReadPixels
#define glSamplerParameterfv geow2_glSamplerParameterfv
#define glSamplerParameteri geow2_glSamplerParameteri
#define glShaderSource geow2_glShaderSource
#define glTexStorage2D geow2_glTexStorage2D
#define glTexSubImage2D geow2_glTexSubImage2D
#define glUnmapBuffer geow2_glUnmapBuffer
#define glUseProgram geow2_glUseProgram
#define glVertexAttribBinding geow2_glVertexAttribBinding
#define glVertexAttribFormat geow2_glVertexAttribFormat
#define glVertexBindingDivisor geow2_glVertexBindingDivisor
#define glViewport geow2_glViewport

namespace geow2 {
// With the context current; false (and the missing name logged) when
// one is missing.
bool gl_load();
}  // namespace geow2
