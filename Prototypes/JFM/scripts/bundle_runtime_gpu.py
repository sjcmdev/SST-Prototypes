"""Embed trusted headers for NVRTC; installed applications need no source tree."""
from pathlib import Path
import sys

def bundle(repo, output):
    solver=repo/'Prototypes/JFM/src/Analysis/Solver'
    libraries=repo.parent/'SST-Libraries'
    headers={}
    for base,names in ((solver,['gpu/gpu_types.hpp','solver/cpu_kernel.hpp','solver/lm_core.hpp','solver/lm_shared_math.hpp','solver/lm_policy425.hpp','gpu/runtime_kernel.cuh']),
                       (libraries/'SST-Math/include',['sst/math/detail/jfm_scalar_math.hpp','sst/math/detail/implicit_kernel.hpp','sst/math/model_status.hpp']),
                       (libraries/'SST-Physics/include',['sst/physics/constants.hpp','sst/physics/jfm_builtin.hpp','sst/physics/detail/jfm_diode_kernel.hpp','sst/physics/detail/jfm_runtime_kernel.hpp','sst/physics/detail/coupled_kernel.hpp'])):
        for name in names:headers[name]=(base/name).read_text(encoding='utf-8')
    for name in ('solver/lm_core.hpp','solver/lm_shared_math.hpp','solver/cpu_kernel.hpp'):
        headers[Path(name).name]=headers[name]
    # NVRTC supplies device math builtins, but no host standard-library headers.
    headers['cmath']='#pragma once\n#define NAN nan("")\nnamespace std {using ::isfinite;using ::isnan;}\n'
    headers['cstdint']='#pragma once\nusing uint64_t=unsigned long long;\n'
    headers['cstddef']='#pragma once\nnamespace std {using size_t=decltype(sizeof(0));}\n'
    headers['limits']='''#pragma once
namespace std {template<class T> struct numeric_limits;
template<> struct numeric_limits<double> {
__host__ __device__ static constexpr double infinity(){return __builtin_bit_cast(double,0x7ff0000000000000ULL);}
__host__ __device__ static double quiet_NaN(){return nan("");}
};}
'''
    text='// Generated from trusted build inputs.\nstatic const char* runtimeHeaderNames[]={\n'+','.join('"'+n+'"' for n in headers)+'};\nstatic const char* runtimeHeaders[]={\n'
    for source in headers.values():
        assert ')SSTGPU"' not in source
        text+='R"SSTGPU('+source+')SSTGPU",\n'
    text+='};\n'
    output.parent.mkdir(parents=True,exist_ok=True)
    if not output.exists() or output.read_text(encoding='utf-8')!=text:output.write_text(text,encoding='utf-8')

if __name__=='__main__':bundle(Path(__file__).resolve().parents[3],Path(sys.argv[1]))
