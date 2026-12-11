/* host-tests image only: macOS <OpenGL/gl.h> (GL 2.1 entry points declared)
 * mapped to the Mesa headers. The renderer host tests use GL types,
 * constants and prototypes, never a context. */
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>
#include <GL/glext.h>
