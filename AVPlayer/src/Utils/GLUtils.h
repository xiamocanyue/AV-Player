#pragma once 

#include <string>

#ifdef _WIN32
#include <glad/glad.h>
#else
#include <QOpenGLFunctions>
#endif

#include "GLContext.h"

namespace AV {

struct GLUtils {
    static unsigned int CompileAndLinkProgram(const char* vertexShaderSource, const char* fragmentShaderSource);
    static bool CheckGLError(const char* tag = "");
    static GLuint GenerateTexture(int width, int height, GLenum internalFormat, GLenum format);
    static GLuint LoadImageFileToTexture(const std::string& imagePath, int& width, int& height);
};

} ;