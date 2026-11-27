// Single translation unit for header-only third-party implementations (compiled without our warnings).
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
