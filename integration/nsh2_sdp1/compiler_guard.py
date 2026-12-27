"""Compile the actual selected_cuda body in both modes against a counting test backend."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
code = (ROOT / "src/engine/llama/LlamaDevicePolicy.h").read_text()
first = code.index("ggml_backend_dev_t selected_cuda()")
body = code[first : code.index("\n}", first) + 2]
if "if (!NANSHE_WITH_CUDA" in body or "#if NANSHE_WITH_CUDA" not in body:
    raise RuntimeError("C4127 guard requires compile-time separation of runtime device lookup")
stub = r"""
#include <cstring>
using ggml_backend_dev_t=int*;
int calls, registry_enabled, count, type;
constexpr int GGML_BACKEND_DEVICE_TYPE_GPU=1;
bool enabled;
bool llama_supports_gpu_offload(){++calls;return enabled;}
int *ggml_backend_reg_by_name(const char *s){return registry_enabled && !std::strcmp(s,"CUDA") ? &registry_enabled : nullptr;}
int ggml_backend_reg_dev_count(int*){return count;}
int *ggml_backend_reg_dev_get(int*,int i){return i==0? &type:nullptr;}
int ggml_backend_dev_type(int* d){return *d;}
"""
main = r"""
int main(){
    if(selected_cuda())return 1;
    enabled=true;
    if(selected_cuda())return 2;
    registry_enabled=1;
    if(selected_cuda())return 3;
    count=1;
    if(selected_cuda())return 4;
    type=1;
#if NANSHE_WITH_CUDA
    return selected_cuda()==&type && calls==5 ? 0 : 5;
#else
    return !selected_cuda() && !calls ? 0 : 6;
#endif
}
"""
compiler = sys.argv[1]
msvc = Path(compiler).name.lower() in {"cl", "cl.exe"}
with tempfile.TemporaryDirectory(prefix="cuda selection ") as d:
    p = Path(d)
    source = p / "probe.cpp"
    binary = p / "probe.exe"
    for flag in (0, 1):
        source.write_text(f"#define NANSHE_WITH_CUDA {flag}\n" + stub + body + main)
        args = (
            ["/nologo", "/std:c++17", "/W4", "/WX", "/Fe:" + str(binary)]
            if msvc
            else ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic", "-o", binary]
        )
        subprocess.run([compiler, *args, source], cwd=d, check=True, timeout=45)
        subprocess.run([binary], cwd=d, check=True, timeout=5)
        print("PASS selector", flag, "counting backend, no GPU claims")
