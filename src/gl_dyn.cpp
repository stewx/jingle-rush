#ifdef XT_GL_DYNAMIC
#include "gl_dyn.h"

#define XT_GL_DEF(type, name) type xt_##name = nullptr;
XT_GL_FUNCS(XT_GL_DEF)
#undef XT_GL_DEF

const char* xtLoadGL(void* (*getProc)(const char*)) {
  const char* missing = nullptr;
#define XT_GL_LOAD(type, name)                                     \
  xt_##name = (type)getProc(#name);                  \
  if (!xt_##name && !missing) missing = #name;
  XT_GL_FUNCS(XT_GL_LOAD)
#undef XT_GL_LOAD
  return missing;
}
#endif
