#include "puffer_build_info.h"

#ifndef PUFFER_GIT_COMMIT
#define PUFFER_GIT_COMMIT "unknown"
#endif
#ifndef PUFFER_BUILD_INPUTS_HASH
#define PUFFER_BUILD_INPUTS_HASH "unknown"
#endif
#ifndef PUFFER_CUDA_ARCH
#define PUFFER_CUDA_ARCH "unknown"
#endif
#ifndef PUFFER_NVCC_VERSION
#define PUFFER_NVCC_VERSION "unknown"
#endif
#ifndef PUFFER_LAYOUT_HASH
#define PUFFER_LAYOUT_HASH "none"
#endif

const char* puf_build_git_commit(void) { return PUFFER_GIT_COMMIT; }
const char* puf_build_inputs_hash(void) { return PUFFER_BUILD_INPUTS_HASH; }
const char* puf_build_cuda_arch(void) { return PUFFER_CUDA_ARCH; }
const char* puf_build_nvcc_version(void) { return PUFFER_NVCC_VERSION; }
const char* puf_build_layout_hash(void) { return PUFFER_LAYOUT_HASH; }
