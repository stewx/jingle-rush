// Native (cabinet) builds load every GLES2 entry point at runtime through SDL, so the
// binary has no link-time dependency on the vendor's libGLESv2 (whatever it is called
// on the device: libGLESv2.so.2, libGLESv2.so, libMali.so ...). Override the library with
// SDL_VIDEO_GL_DRIVER / SDL_VIDEO_EGL_DRIVER from exec.sh if needed.
#pragma once
#include <GLES2/gl2.h>

#define XT_GL_FUNCS(X)                                                                                               \
  X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLATTACHSHADERPROC, glAttachShader)                                \
  X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) X(PFNGLBINDBUFFERPROC, glBindBuffer)                          \
  X(PFNGLBINDTEXTUREPROC, glBindTexture) X(PFNGLBLENDFUNCPROC, glBlendFunc) X(PFNGLBUFFERDATAPROC, glBufferData)     \
  X(PFNGLCLEARPROC, glClear) X(PFNGLCLEARCOLORPROC, glClearColor) X(PFNGLCOMPILESHADERPROC, glCompileShader)         \
  X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLCREATESHADERPROC, glCreateShader)                                \
  X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) X(PFNGLDEPTHFUNCPROC, glDepthFunc) X(PFNGLDEPTHMASKPROC, glDepthMask)   \
  X(PFNGLDEPTHRANGEFPROC, glDepthRangef)                                                                             \
  X(PFNGLDISABLEPROC, glDisable) X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)                    \
  X(PFNGLDRAWARRAYSPROC, glDrawArrays) X(PFNGLDRAWELEMENTSPROC, glDrawElements) X(PFNGLENABLEPROC, glEnable)         \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) X(PFNGLGENBUFFERSPROC, glGenBuffers)                \
  X(PFNGLGENTEXTURESPROC, glGenTextures) X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                                \
  X(PFNGLGETINTEGERVPROC, glGetIntegerv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                          \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                          \
  X(PFNGLGETSHADERIVPROC, glGetShaderiv) X(PFNGLGETSTRINGPROC, glGetString)                                          \
  X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) X(PFNGLLINKPROGRAMPROC, glLinkProgram)                        \
  X(PFNGLPIXELSTOREIPROC, glPixelStorei) X(PFNGLSHADERSOURCEPROC, glShaderSource)                                    \
  X(PFNGLTEXIMAGE2DPROC, glTexImage2D) X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                                    \
  X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D) X(PFNGLUNIFORM1FPROC, glUniform1f) X(PFNGLUNIFORM1IPROC, glUniform1i)   \
  X(PFNGLUNIFORM2FPROC, glUniform2f) X(PFNGLUNIFORM3FPROC, glUniform3f) X(PFNGLUNIFORM4FPROC, glUniform4f)           \
  X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv) X(PFNGLUSEPROGRAMPROC, glUseProgram)                              \
  X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) X(PFNGLVIEWPORTPROC, glViewport) \
  X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) X(PFNGLREADPIXELSPROC, glReadPixels) X(PFNGLSCISSORPROC, glScissor) \
  X(PFNGLCOLORMASKPROC, glColorMask) X(PFNGLGETERRORPROC, glGetError) X(PFNGLFINISHPROC, glFinish) \
  X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer) \
  X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
  X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage) X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
  X(PFNGLFRONTFACEPROC, glFrontFace)

#define XT_GL_DECL(type, name) extern type xt_##name;
XT_GL_FUNCS(XT_GL_DECL)
#undef XT_GL_DECL

// route every gl* call in the engine through the loaded pointers
#define glActiveTexture xt_glActiveTexture
#define glAttachShader xt_glAttachShader
#define glBindAttribLocation xt_glBindAttribLocation
#define glBindBuffer xt_glBindBuffer
#define glBindTexture xt_glBindTexture
#define glBlendFunc xt_glBlendFunc
#define glBufferData xt_glBufferData
#define glClear xt_glClear
#define glClearColor xt_glClearColor
#define glCompileShader xt_glCompileShader
#define glCreateProgram xt_glCreateProgram
#define glCreateShader xt_glCreateShader
#define glDeleteBuffers xt_glDeleteBuffers
#define glDepthFunc xt_glDepthFunc
#define glDepthMask xt_glDepthMask
#define glDepthRangef xt_glDepthRangef
#define glDisable xt_glDisable
#define glDisableVertexAttribArray xt_glDisableVertexAttribArray
#define glDrawArrays xt_glDrawArrays
#define glDrawElements xt_glDrawElements
#define glEnable xt_glEnable
#define glEnableVertexAttribArray xt_glEnableVertexAttribArray
#define glGenBuffers xt_glGenBuffers
#define glGenTextures xt_glGenTextures
#define glGenerateMipmap xt_glGenerateMipmap
#define glGetIntegerv xt_glGetIntegerv
#define glGetProgramInfoLog xt_glGetProgramInfoLog
#define glGetProgramiv xt_glGetProgramiv
#define glGetShaderInfoLog xt_glGetShaderInfoLog
#define glGetShaderiv xt_glGetShaderiv
#define glGetString xt_glGetString
#define glGetUniformLocation xt_glGetUniformLocation
#define glLinkProgram xt_glLinkProgram
#define glPixelStorei xt_glPixelStorei
#define glShaderSource xt_glShaderSource
#define glTexImage2D xt_glTexImage2D
#define glTexParameteri xt_glTexParameteri
#define glTexSubImage2D xt_glTexSubImage2D
#define glUniform1f xt_glUniform1f
#define glUniform1i xt_glUniform1i
#define glUniform2f xt_glUniform2f
#define glUniform3f xt_glUniform3f
#define glUniform4f xt_glUniform4f
#define glUniformMatrix4fv xt_glUniformMatrix4fv
#define glUseProgram xt_glUseProgram
#define glVertexAttribPointer xt_glVertexAttribPointer
#define glViewport xt_glViewport
#define glBindFramebuffer xt_glBindFramebuffer
#define glReadPixels xt_glReadPixels
#define glScissor xt_glScissor
#define glColorMask xt_glColorMask
#define glGetError xt_glGetError
#define glFinish xt_glFinish
#define glGenFramebuffers xt_glGenFramebuffers
#define glFramebufferRenderbuffer xt_glFramebufferRenderbuffer
#define glGenRenderbuffers xt_glGenRenderbuffers
#define glBindRenderbuffer xt_glBindRenderbuffer
#define glRenderbufferStorage xt_glRenderbufferStorage
#define glCheckFramebufferStatus xt_glCheckFramebufferStatus
#define glFrontFace xt_glFrontFace

// Resolve all pointers (call after the GL context exists). Returns the name of the first
// missing function, or nullptr on success.
const char* xtLoadGL(void* (*getProc)(const char*));
