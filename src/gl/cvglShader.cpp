
#include "cvglShader.hpp"

using namespace std;


cvglShader::cvglShader(const std::string& vertex_file_path, const std::string& fragment_file_path, const std::string& geometry_file_path)
{
    loadShaderFiles(vertex_file_path, fragment_file_path, geometry_file_path);
}

int cvglShader::loadShaderFiles(const std::string& vertex_file_path, const std::string& fragment_file_path, const std::string& geometry_file_path)
{
    string vertex_src = getFileString(vertex_file_path.c_str());
    string fragment_src = getFileString(fragment_file_path.c_str());

    if( vertex_src.empty() || fragment_src.empty() )
        return 0; // getFileString will have already printed an error

    // Only read geometry file if the path is not empty
    string geometry_src;
    if (!geometry_file_path.empty()) {
        geometry_src = getFileString(geometry_file_path.c_str());
        // It's okay if geometry_src is empty here, it means the file didn't exist, which is valid.
    }

    // Pass nullptr if the geometry source is empty. This is key.
    if( loadShaders( vertex_src.c_str(), fragment_src.c_str(), geometry_src.empty() ? nullptr : geometry_src.c_str() ) )
    {
        use();
        return 1;
    }

    return 0;
}

// The other overloads now delegate to the primary one.
int cvglShader::loadShaderFiles(const char * vertex_file_path, const char * fragment_file_path)
{
    // Delegate to the std::string version with an empty geometry path
    return loadShaderFiles(std::string(vertex_file_path), std::string(fragment_file_path), std::string(""));
}

int cvglShader::loadShaderFiles(const string& vertex_file_path, const string& fragment_file_path)
{
    // Delegate to the 3-file version with an empty geometry path
    return loadShaderFiles(vertex_file_path, fragment_file_path, std::string(""));
}

GLuint cvglShader::compileShader(GLenum type, const char* source, const char* type_str)
{
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    int success;
    char infoLog[1024]; // Increased buffer for more detailed errors
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success)
    {
        glGetShaderInfoLog(shader, 1024, NULL, infoLog);
        std::cout << "ERROR::SHADER::" << type_str << "::COMPILATION_FAILED\n" << infoLog << std::endl;
        std::cout << "--- Shader Source ---" << std::endl << source << std::endl << "---------------------" << std::endl;
        glDeleteShader(shader); // Clean up the failed shader object
        return 0;
    }
    return shader;
}



string getGLUniformTypeName(GLenum type)
{
    switch (type) {
        case GL_FLOAT:
            return "GL_FLOAT";
        case GL_FLOAT_VEC2:
            return "GL_FLOAT_VEC2";
        case GL_FLOAT_VEC3:
            return "GL_FLOAT_VEC3";
        case GL_FLOAT_VEC4:
            return "GL_FLOAT_VEC4";
        case GL_INT:
            return "GL_INT";
        case GL_INT_VEC2:
            return "GL_INT_VEC2";
        case GL_INT_VEC3:
            return "GL_INT_VEC3";
        case GL_INT_VEC4:
            return "GL_INT_VEC4";
        case GL_BOOL:
            return "GL_BOOL";
        case GL_BOOL_VEC2:
            return "GL_BOOL_VEC2";
        case GL_BOOL_VEC3:
            return "GL_BOOL_VEC3";
        case GL_BOOL_VEC4:
            return "GL_BOOL_VEC4";
        case GL_FLOAT_MAT2:
            return "GL_FLOAT_MAT2";
        case GL_FLOAT_MAT3:
            return "GL_FLOAT_MAT3";
        case GL_FLOAT_MAT4:
            return "GL_FLOAT_MAT4";
        case GL_SAMPLER_2D:
            return "GL_SAMPLER_2D";
        case GL_SAMPLER_CUBE:
            return "GL_SAMPLER_CUBE";
        default:
            return std::to_string(type);
    }
}

int cvglShader::loadShaders(const char * vertex_src, const char * fragment_src)
{
    return loadShaders(vertex_src, fragment_src, nullptr);
}

int cvglShader::loadShaders(const char * vertex_src, const char * fragment_src, const char* geometry_src)
{
    GLuint vertexShader = compileShader(GL_VERTEX_SHADER, vertex_src, "VERTEX");
    if (vertexShader == 0) return 0;

    GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragment_src, "FRAGMENT");
    if (fragmentShader == 0) {
        glDeleteShader(vertexShader);
        return 0;
    }

    GLuint geometryShader = 0;
    if (geometry_src != nullptr) {
        geometryShader = compileShader(GL_GEOMETRY_SHADER, geometry_src, "GEOMETRY");
        if (geometryShader == 0) {
            glDeleteShader(vertexShader);
            glDeleteShader(fragmentShader);
            return 0;
        }
    }

    // Link the shaders into a shader program
    m_shaderProgram = glCreateProgram();
    glAttachShader(m_shaderProgram, vertexShader);
    glAttachShader(m_shaderProgram, fragmentShader);
    if (geometryShader != 0) {
        glAttachShader(m_shaderProgram, geometryShader);
    }
    glLinkProgram(m_shaderProgram);

    // Check for linking errors
    int success;
    char infoLog[1024];
    glGetProgramiv(m_shaderProgram, GL_LINK_STATUS, &success);
    if (!success) {
        glGetProgramInfoLog(m_shaderProgram, 1024, NULL, infoLog);
        std::cout << "ERROR::SHADER::PROGRAM::LINKING_FAILED\n" << infoLog << std::endl;
        // It's good practice to clean up even on failure
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        if (geometryShader != 0) glDeleteShader(geometryShader);
        return 0;
    }

    // Once linked, the individual shader objects are no longer needed
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);
    if (geometryShader != 0) {
        glDeleteShader(geometryShader);
    }

    // --- Uniform Introspection (unchanged) ---
    glUseProgram(m_shaderProgram);
    GLint i;
    GLint count = 0;
    GLint size;
    GLenum type;
    const GLsizei bufSize = 28;
    GLchar name[bufSize];
    GLsizei length;

    glGetProgramiv(m_shaderProgram, GL_ACTIVE_UNIFORMS, &count);
    for( i = 0; i < count; i++ )
    {
        glGetActiveUniform(m_shaderProgram, (GLuint)i, bufSize, &length, &size, &type, name);
        std::cout << m_shaderProgram << " uniform " << i << " location " << glGetUniformLocation(m_shaderProgram, name) << " type " << getGLUniformTypeName(type) << " name " << name << std::endl;
        uniforms[name] = glGetUniformLocation(m_shaderProgram, name); // Store location, not index
    }
    std::cout << "uniforms size " << uniforms.size() << endl;

    return 1;
}
