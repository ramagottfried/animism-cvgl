# GLAD - OpenGL Loader

Pre-generated OpenGL 4.1 Core loader files for this project.

## Files
- `src/glad.c` - Implementation
- `include/glad/glad.h` - OpenGL function declarations  
- `include/KHR/khrplatform.h` - Platform types

## Portability
These files are **fully portable** and work on any platform (macOS, Linux, Windows).
No regeneration is needed when moving to a new computer - just clone the repo and build.

## Regenerating (if needed)
If you need a different OpenGL version or extensions, regenerate using:

### Option 1: Web Generator
1. Go to https://glad.dav1d.de/
2. Select: GL 4.1, Core profile, C/C++ language
3. Download and extract to this folder

### Option 2: Python (requires jinja2)
```bash
pip install glad
python -m glad --api gl:core=4.1 --out-path extern/glad-files c
```

## Current Configuration
- **API**: OpenGL 4.1 Core
- **Generator**: glad v0.1.36
- **Generated**: 2024
