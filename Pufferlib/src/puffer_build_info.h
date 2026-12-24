#pragma once

#ifdef __cplusplus
extern "C" {
#endif

const char* puf_build_git_commit(void);
const char* puf_build_inputs_hash(void);
const char* puf_build_cuda_arch(void);
const char* puf_build_nvcc_version(void);
const char* puf_build_layout_hash(void);

#ifdef __cplusplus
}
#endif
