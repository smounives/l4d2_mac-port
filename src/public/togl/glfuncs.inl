#if defined(LINUX) || defined(_WIN32) || (defined(OSX) && (defined(__aarch64__) || defined(__arm64__) || defined(TOGL_METAL)))
#include "togl/linuxwin/glfuncs.h"
#elif defined(OSX)
#include "togl/osx/glfuncs.h"
#endif

