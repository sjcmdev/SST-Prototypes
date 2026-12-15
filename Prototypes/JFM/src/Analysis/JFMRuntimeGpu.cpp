#include "Analysis/JFMRuntimeGpu.hpp"
#include "Analysis/JFMModelFormula.hpp"
#include "Analysis/Solver/gpu/gpu_backend.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#if JFM_CUDA_AVAILABLE
#include <cuda.h>
#include <nvrtc.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "jfm_runtime_headers.hpp"
#endif

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
std::string literal(double v) {
    char buffer[64];auto result=std::to_chars(buffer,buffer+64,v,std::chars_format::scientific,17);
    return {buffer,result.ptr};
}
}
std::string JFMRuntimeGpuSource(const CompiledModel& model) {
    const auto code=model.instructions();std::vector<unsigned> free;
    if(code.empty())throw ModelError(ErrorCode::InvalidModel,{},"GPU requires a validated compiled model");
    for(unsigned i=0;i<model.parameters().size();++i)if(model.parameters()[i].free)free.push_back(i);
    // Bound per-thread state and NVRTC work; larger models retain the CPU VM.
    if(code.size()>256||free.size()>8)throw ModelError(ErrorCode::Limit,{},"GPU limit: 256 instructions / eight free parameters");
    std::string source="#define RUNTIME_PARAMETERS "+std::to_string(model.parameters().size())+"\n#define RUNTIME_FREE "+std::to_string(free.size())+"\n#define RUNTIME_INPUTS "+std::to_string(model.inputs().size())+"\n__device__ __constant__ int runtimeFree[8]={";
    for(auto i:free)source+=std::to_string(i)+",";
    source+="};\n#include \"gpu/runtime_kernel.cuh\"\n__device__ double runtimePoint(const double* x,const double* p,double* jac,RuntimeStatus& status){\n";
    for(unsigned j=0;j<model.parameters().size();++j){const auto& p=model.parameters()[j];
        source+="if(!isfinite(p["+std::to_string(j)+"])) {status.code=ErrorCode::Domain;return NAN;}\n";
        if(std::isfinite(p.lower))source+="if(p["+std::to_string(j)+"]<"+literal(p.lower)+"){status.code=ErrorCode::Domain;return NAN;}\n";
        if(std::isfinite(p.upper))source+="if(p["+std::to_string(j)+"]>"+literal(p.upper)+"){status.code=ErrorCode::Domain;return NAN;}\n";
        if(!p.free)source+="if(p["+std::to_string(j)+"]!="+literal(p.value)+"){status.code=ErrorCode::Domain;return NAN;}\n";
    }
    std::vector<unsigned> dependencies(code.size());
    for(unsigned r=0;r<code.size();++r) {
        const auto& c=code[r];const auto v="v"+std::to_string(r),d="d"+std::to_string(r);
        std::string a=c.operands.empty()?"0":"v"+std::to_string(c.operands[0]),b=c.operands.size()<2?"0":"v"+std::to_string(c.operands[1]);
        std::string expression;std::vector<std::string> partials;
        if(c.op==Op::Parameter)for(unsigned j=0;j<free.size();++j)if(c.binding==free[j])dependencies[r]|=1u<<j;
        for(auto op:c.operands)dependencies[r]|=dependencies[op];
        switch(c.op) {
        case Op::Constant:expression=literal(c.constant);break;
        case Op::Input:expression="x["+std::to_string(c.binding)+"]";break;
        case Op::Parameter:expression="p["+std::to_string(c.binding)+"]";break;
        case Op::Negate:expression="-"+a;partials={"-1"};break;
        case Op::Add:expression=a+"+"+b;partials={"1","1"};break;
        case Op::Subtract:expression=a+"-"+b;partials={"1","-1"};break;
        case Op::Multiply:expression=a+"*"+b;partials={b,a};break;
        case Op::Divide:expression=a+"/"+b;partials={"1/"+b,"-"+v+"/"+b};break;
        case Op::Exp:expression="exp("+a+")";partials={v};break;
        case Op::Expm1:expression="expm1("+a+")";partials={"exp("+a+")"};break;
        case Op::Log:expression="log("+a+")";partials={"1/"+a};break;
        case Op::Log1p:expression="log1p("+a+")";partials={"1/(1+"+a+")"};break;
        case Op::Sqrt:expression="sqrt("+a+")";partials={".5/"+v};break;
        case Op::Pow:expression="pow("+a+","+b+")";partials={"("+b+"==0?0:"+b+"*pow("+a+","+b+"-1))","("+a+"==0&&"+b+">0?0:"+v+"*log("+a+"))"};break;
        case Op::Primitive:break;
        }
        source+="double "+v+"=0;\n";
        if(c.op==Op::Primitive) {
            if(c.primitiveVersion!=1)throw ModelError(ErrorCode::UnknownPrimitive,c.authors.front(),"Unknown GPU primitive version");
            std::string args="a"+std::to_string(r),deriv="q"+std::to_string(r);unsigned mask=0;
            source+="double "+args+"[]={";
            for(unsigned k=0;k<c.operands.size();++k){source+="v"+std::to_string(c.operands[k])+",";if(dependencies[c.operands[k]])mask|=1u<<k;partials.push_back(deriv+"["+std::to_string(k)+"]");}
            source+="},"+deriv+"[16]={};\n";
            const auto id=std::uint32_t(c.primitive);
            if(id>=0x4a460000u&&id<0x4a46000au)
                source+="status.code=sst::physics::detail::primitiveKernel<sst::physics::JfmBuiltin("+std::to_string(id-0x4a460000u)+")>("+args+","+v+",jac&&"+std::to_string(mask)+"?"+deriv+":nullptr,jac?"+std::to_string(mask)+":0);\n";
            else if(id==0x43440001u)source+="status.code=sst::physics::detail::coupledKernel("+args+","+v+",jac&&"+std::to_string(mask)+"?"+deriv+":nullptr).status;\n";
            else throw ModelError(ErrorCode::UnknownPrimitive,c.authors.front(),"Primitive has no trusted GPU implementation");
            source+="if(status.code!=ErrorCode::Ok){status.node="+std::to_string(r)+";return NAN;}\n";
        }else source+=v+"="+expression+";\n";
        source+="if(!isfinite("+v+")){status.code=ErrorCode::Domain;status.node="+std::to_string(r)+";return NAN;}\n";
        source+="double "+d+"[RUNTIME_FREE?RUNTIME_FREE:1]={};if(jac){\n";
        for(unsigned j=0;j<free.size();++j) {
            const auto column=d+"["+std::to_string(j)+"]";
            if(c.op==Op::Parameter&&c.binding==free[j])source+=column+"=1;\n";
            for(unsigned k=0;k<c.operands.size();++k)if(dependencies[c.operands[k]]&(1u<<j)) {
                auto input="d"+std::to_string(c.operands[k])+"["+std::to_string(j)+"]";
                source+="if("+input+"!=0)"+column+"+=("+partials[k]+")*"+input+";else if(!isfinite(double("+partials[k]+"))){status.code=ErrorCode::Singular;status.node="+std::to_string(r)+";return NAN;}\n";
            }
            source+="if(!isfinite("+column+")){status.code=ErrorCode::Singular;status.node="+std::to_string(r)+";return NAN;}\n";
        }
        source+="}\n";
    }
    const auto last=std::to_string(code.size()-1);
    source+="if(jac)for(int c=0;c<RUNTIME_FREE;++c)jac[c]=d"+last+"[c];return v"+last+";\n}\n";
    return source;
}
std::string JFMRuntimeGpuLimit(const JFMRuntimeFitRequest& request) {
    const auto n=request.data->measured.size(),instructions=request.revision->compiled->instructions().size();
    if(n>512||request.iterations>1000||instructions*n*request.iterations>(1u<<20))
        return "GPU watchdog budget: 512 points, 1000 iterations, 2^20 instruction-points per fit; using CPU";
    return {};
}
std::string JFMRuntimeGpuPreferenceReason(const JFMRuntimeFitRequest& r,std::size_t workers) {
    if(r.forceGpu||!r.samples||r.samples>30000||workers<23||r.data->measured.size()>41)return {};
    const auto& model=*r.revision->compiled;
    if(std::count_if(model.parameters().begin(),model.parameters().end(),[](const auto& p){return p.free;})!=2)return {};
    for(const auto& p:model.parameters())if(p.free&&p.name!="I0"&&p.name!="A")return {};
    const auto code=model.instructions();
    if(code.back().op!=Op::Primitive)return {};
    const auto block=std::uint32_t(code.back().primitive);
    if(block!=0x4a460003u&&block!=0x4a460007u&&block!=0x4a460009u)return {};
    for(std::size_t i=0;i+1<code.size();++i)if(code[i].op!=Op::Input&&code[i].op!=Op::Parameter&&code[i].op!=Op::Constant)return {};
    const auto device=gpuQueryDevice();
    if(!device.available||device.name!="NVIDIA GeForce RTX 4060")return {};
    // modelrt3b: no GPU crossover at 20k/30k on this device with the Core pool23.
    return "CPU selected: RTX 4060 runtime MC is slower than Core pool23 for dark/light/nonlinear-shunt, N <= 30000, <= 41 points, 2 free parameters";
}
#if JFM_CUDA_AVAILABLE
namespace {
// Optional libraries are loaded by absolute path; no imported project can supply code.
struct Api {
    HMODULE driver=nullptr,compiler=nullptr;
#define DRIVER(name) decltype(&name) name=nullptr;
    DRIVER(cuInit) DRIVER(cuDeviceGet) DRIVER(cuDeviceGetAttribute) DRIVER(cuDeviceGetUuid)
    DRIVER(cuDevicePrimaryCtxRetain) DRIVER(cuDevicePrimaryCtxRelease) DRIVER(cuCtxPushCurrent) DRIVER(cuCtxPopCurrent)
    DRIVER(cuModuleLoadDataEx) DRIVER(cuModuleUnload) DRIVER(cuModuleGetFunction) DRIVER(cuFuncGetAttribute)
    DRIVER(cuMemAlloc) DRIVER(cuMemFree) DRIVER(cuMemcpyHtoDAsync) DRIVER(cuMemcpyDtoH)
    DRIVER(cuStreamCreate) DRIVER(cuStreamDestroy) DRIVER(cuStreamSynchronize) DRIVER(cuLaunchKernel) DRIVER(cuGetErrorString)
#undef DRIVER
#define NVRTC(name) decltype(&name) name=nullptr;
    NVRTC(nvrtcCreateProgram) NVRTC(nvrtcCompileProgram) NVRTC(nvrtcGetProgramLogSize) NVRTC(nvrtcGetProgramLog)
    NVRTC(nvrtcGetPTXSize) NVRTC(nvrtcGetPTX) NVRTC(nvrtcDestroyProgram) NVRTC(nvrtcGetErrorString)
#undef NVRTC
    Api() {
      try {
        wchar_t system[MAX_PATH];GetSystemDirectoryW(system,MAX_PATH);
        driver=LoadLibraryExW((std::wstring(system)+L"/nvcuda.dll").c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!driver)throw std::runtime_error("CUDA driver unavailable: Win32 error "+std::to_string(GetLastError()));
        wchar_t executable[32768];const auto length=GetModuleFileNameW(nullptr,executable,std::size(executable));
        if(!length||length==std::size(executable))throw std::runtime_error("Cannot locate application for NVRTC loading");
        const auto compilerPath=std::filesystem::path(executable).parent_path()/SST_JFM_NVRTC_DLL;
        compiler=LoadLibraryExW(compilerPath.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!compiler){const auto error=GetLastError();throw std::runtime_error("NVRTC unavailable: "+compilerPath.string()+"; Win32 error "+std::to_string(error));}
#define SST_GPU_STRING_IMPL(name) #name
#define SST_GPU_STRING(name) SST_GPU_STRING_IMPL(name)
#define DRIVER(name) name=reinterpret_cast<decltype(name)>(GetProcAddress(driver,SST_GPU_STRING(name)));if(!name)throw std::runtime_error("CUDA API unavailable: " #name);
        DRIVER(cuInit) DRIVER(cuDeviceGet) DRIVER(cuDeviceGetAttribute) DRIVER(cuDeviceGetUuid)
        DRIVER(cuDevicePrimaryCtxRetain) DRIVER(cuDevicePrimaryCtxRelease) DRIVER(cuCtxPushCurrent) DRIVER(cuCtxPopCurrent)
        DRIVER(cuModuleLoadDataEx) DRIVER(cuModuleUnload) DRIVER(cuModuleGetFunction) DRIVER(cuFuncGetAttribute)
        DRIVER(cuMemAlloc) DRIVER(cuMemFree) DRIVER(cuMemcpyHtoDAsync) DRIVER(cuMemcpyDtoH)
        DRIVER(cuStreamCreate) DRIVER(cuStreamDestroy) DRIVER(cuStreamSynchronize) DRIVER(cuLaunchKernel) DRIVER(cuGetErrorString)
#undef DRIVER
#undef SST_GPU_STRING
#undef SST_GPU_STRING_IMPL
#define NVRTC(name) name=reinterpret_cast<decltype(name)>(GetProcAddress(compiler,#name));if(!name)throw std::runtime_error("NVRTC API unavailable: " #name);
        NVRTC(nvrtcCreateProgram) NVRTC(nvrtcCompileProgram) NVRTC(nvrtcGetProgramLogSize) NVRTC(nvrtcGetProgramLog)
        NVRTC(nvrtcGetPTXSize) NVRTC(nvrtcGetPTX) NVRTC(nvrtcDestroyProgram) NVRTC(nvrtcGetErrorString)
#undef NVRTC
      }catch(...){if(compiler)FreeLibrary(compiler);if(driver)FreeLibrary(driver);throw;}
    }
    // Keep DLLs loaded through process teardown: workers may outlive the cache.
};
Api& api(){static Api a;return a;}
void checked(CUresult status) {if(status!=CUDA_SUCCESS){const char* reason=nullptr;api().cuGetErrorString(status,&reason);throw std::runtime_error(reason?reason:"CUDA failure");}}
struct Current {
    explicit Current(CUcontext context){checked(api().cuCtxPushCurrent(context));}
    ~Current(){CUcontext previous;api().cuCtxPopCurrent(&previous);}
};
struct Buffer {
    CUdeviceptr ptr=0;size_t bytes;
    explicit Buffer(size_t size):bytes(size){if(size)checked(api().cuMemAlloc(&ptr,size));}
    ~Buffer(){if(ptr)api().cuMemFree(ptr);}
    // Copy on the launch stream: a legacy-stream cuMemcpyHtoD from pageable memory may still be in DMA
    // when a non-blocking stream starts the kernel (flaky Domain from unread inputs, 12-09).
    void upload(const void* data,CUstream stream){if(bytes)checked(api().cuMemcpyHtoDAsync(ptr,data,bytes,stream));}
    void download(void* data){if(bytes)checked(api().cuMemcpyDtoH(data,ptr,bytes));}
};
struct Stream {
    CUstream stream=nullptr;
    Stream(){checked(api().cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING));}
    ~Stream(){if(stream)api().cuStreamDestroy(stream);}
    void launch(CUfunction kernel,int count,void** args){checked(api().cuLaunchKernel(kernel,(count+31)/32,1,1,32,1,1,0,stream,args,nullptr));checked(api().cuStreamSynchronize(stream));}
};
struct RuntimeStatus {ErrorCode code=ErrorCode::Ok;unsigned node=0;};
struct RuntimeObjective {
    CUdeviceptr inputs,parameters,measured,sigma,ideal;
    int count,sample,mode;
    unsigned long long seed;
    double shift;
    bool deterministic;
};
static_assert(sizeof(RuntimeObjective)==80);
}
struct JFMRuntimeGpu {
    CUdevice device=0;CUcontext context=nullptr;CUmodule module=nullptr;CUfunction fit=nullptr,evaluate=nullptr,noise=nullptr;
    std::uint64_t semantic=0;std::string source;
    int registers=-1,localBytes=-1;
    ~JFMRuntimeGpu(){if(context){if(api().cuCtxPushCurrent(context)==CUDA_SUCCESS){if(module)api().cuModuleUnload(module);CUcontext previous;api().cuCtxPopCurrent(&previous);}api().cuDevicePrimaryCtxRelease(device);}}
};
JFMRuntimeGpuCompilation PrepareJFMRuntimeGpu(const JFMRuntimeRevision& revision,std::stop_token stop) {
    JFMRuntimeGpuCompilation out;const auto start=std::chrono::steady_clock::now();
    try {
        if(stop.stop_requested())throw ModelError(ErrorCode::Cancelled,{},"GPU compilation cancelled");
        auto source=JFMRuntimeGpuSource(*revision.compiled);const auto hash=JFMModelSemanticHash(*revision.compiled);
        const auto selected=gpuQueryDevice();if(!selected.available)throw std::runtime_error(selected.message);
        auto& a=api();checked(a.cuInit(0));CUdevice device;checked(a.cuDeviceGet(&device,selected.device_id));
        int major,minor;CUuuid uuid;checked(a.cuDeviceGetUuid(&uuid,device));
        checked(a.cuDeviceGetAttribute(&major,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR,device));checked(a.cuDeviceGetAttribute(&minor,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR,device));
        // One compiler per process, eight resident kernels; run handles pin evicted modules.
        static std::mutex mutex;struct Entry {CUuuid uuid;unsigned mathVersion;std::shared_ptr<const JFMRuntimeGpu> kernel;};static std::vector<Entry> cache;
        std::scoped_lock lock(mutex);
        if(stop.stop_requested())throw ModelError(ErrorCode::Cancelled,{},"GPU compilation superseded");
        auto found=std::find_if(cache.begin(),cache.end(),[&](const auto& e){return e.mathVersion==revision.model.definition.mathVersion&&e.kernel->semantic==hash&&std::memcmp(&e.uuid,&uuid,sizeof uuid)==0&&e.kernel->source==source;});
        if(found!=cache.end()){out.kernel=found->kernel;out.cacheHit=true;}
        else {
            auto kernel=std::make_shared<JFMRuntimeGpu>();kernel->device=device;kernel->semantic=hash;kernel->source=std::move(source);
            checked(a.cuDevicePrimaryCtxRetain(&kernel->context,device));Current current(kernel->context);
            struct Program {nvrtcProgram value=nullptr;~Program(){if(value)api().nvrtcDestroyProgram(&value);}} program;
            auto status=a.nvrtcCreateProgram(&program.value,kernel->source.c_str(),"sst-runtime-v1.cu",int(std::size(runtimeHeaders)),runtimeHeaders,runtimeHeaderNames);
            if(status!=NVRTC_SUCCESS)throw std::runtime_error(a.nvrtcGetErrorString(status));
            const auto architecture="--gpu-architecture=compute_"+std::to_string(major)+std::to_string(minor);
            const char* options[]={"--std=c++17","--fmad=false","--ftz=false","--prec-div=true","--prec-sqrt=true","--generate-line-info","--device-as-default-execution-space",architecture.c_str()};
            status=a.nvrtcCompileProgram(program.value,int(std::size(options)),options);
            if(status!=NVRTC_SUCCESS){size_t size=0;a.nvrtcGetProgramLogSize(program.value,&size);std::string log(size,'\0');a.nvrtcGetProgramLog(program.value,log.data());throw std::runtime_error(log);}
            if(stop.stop_requested())throw ModelError(ErrorCode::Cancelled,{},"GPU compilation superseded");
            size_t size=0;status=a.nvrtcGetPTXSize(program.value,&size);if(status!=NVRTC_SUCCESS)throw std::runtime_error(a.nvrtcGetErrorString(status));
            std::vector<char> ptx(size);status=a.nvrtcGetPTX(program.value,ptx.data());if(status!=NVRTC_SUCCESS)throw std::runtime_error(a.nvrtcGetErrorString(status));
            checked(a.cuModuleLoadDataEx(&kernel->module,ptx.data(),0,nullptr,nullptr));checked(a.cuModuleGetFunction(&kernel->fit,kernel->module,"runtimeFit"));checked(a.cuModuleGetFunction(&kernel->evaluate,kernel->module,"runtimeEvaluate"));
            checked(a.cuModuleGetFunction(&kernel->noise,kernel->module,"runtimeNoise"));
            if(a.cuFuncGetAttribute(&kernel->registers,CU_FUNC_ATTRIBUTE_NUM_REGS,kernel->fit)!=CUDA_SUCCESS)kernel->registers=-1;
            if(a.cuFuncGetAttribute(&kernel->localBytes,CU_FUNC_ATTRIBUTE_LOCAL_SIZE_BYTES,kernel->fit)!=CUDA_SUCCESS)kernel->localBytes=-1;
            out.kernel=kernel;if(cache.size()==8)cache.erase(cache.begin());cache.push_back({uuid,revision.model.definition.mathVersion,std::move(kernel)});
        }
    }catch(const ModelError& e){if(e.code==ErrorCode::Cancelled)throw;out.reason=e.what();}catch(const std::exception& e){out.reason=e.what();}
    if(out.reason.size()>16384)out.reason.resize(16384);
    if(out.kernel){out.registers=out.kernel->registers;out.localBytes=out.kernel->localBytes;}
    out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return out;
}
EvalStatus EvaluateJFMRuntimeGpu(const JFMRuntimeGpu& kernel,const CompiledModel& model,InputView input,std::span<const double> params,std::span<double> values,std::span<double> jacobian) {
    const auto free=std::count_if(model.parameters().begin(),model.parameters().end(),[](const auto& p){return p.free;});
    if(params.size()!=model.parameters().size()||input.values.size()!=input.points*model.inputs().size()||values.size()!=input.points||(!jacobian.empty()&&jacobian.size()!=input.points*free))return {ErrorCode::BufferSize};
    if(input.points>Limits::points)return {ErrorCode::Limit};if(!input.points)return {};
    if(kernel.semantic!=JFMModelSemanticHash(model))return {ErrorCode::InvalidModel};
    Current current(kernel.context);Stream stream;
    Buffer x(input.values.size_bytes()),p(params.size_bytes()),v(values.size_bytes()),j(jacobian.size_bytes()),s(input.points*sizeof(RuntimeStatus));
    x.upload(input.values.data(),stream.stream);p.upload(params.data(),stream.stream);int n=int(input.points);
    void* args[]={&x.ptr,&p.ptr,&n,&v.ptr,&j.ptr,&s.ptr};stream.launch(kernel.evaluate,n,args);v.download(values.data());j.download(jacobian.data());
    std::vector<RuntimeStatus> status(input.points);s.download(status.data());
    for(size_t i=0;i<status.size();++i)if(status[i].code!=ErrorCode::Ok)return {status[i].code,model.instructions()[status[i].node].authors.front(),i};return {};
}
JFMRuntimeGpuBatch FitJFMRuntimeGpu(const JFMRuntimeGpu& kernel,const JFMRuntimeFitRequest& request,const GpuParamLayout& layout,const std::function<bool()>& cancelled) {
    if(kernel.semantic!=JFMModelSemanticHash(*request.revision->compiled))throw std::runtime_error("GPU revision mismatch");
    const auto start=std::chrono::steady_clock::now();Current current(kernel.context);Stream stream;
    const auto& data=*request.data;int n=int(data.measured.size());
    if(auto reason=JFMRuntimeGpuLimit(request);!reason.empty())throw std::runtime_error(reason);
    const int chunk=std::clamp(request.samples,1,8192);
    Buffer x(data.inputs.size()*sizeof(double)),p(request.starts.size()*sizeof(double)),y(n*sizeof(double)),s(data.sigma.size()*sizeof(double)),ideal(request.samples?n*sizeof(double):0),result(chunk*sizeof(lm::Result)),states(request.samples?n*sizeof(RuntimeStatus):0);
    Buffer noisy(request.samples?size_t(chunk)*n*sizeof(double):0);
    x.upload(data.inputs.data(),stream.stream);p.upload(request.starts.data(),stream.stream);y.upload(data.measured.data(),stream.stream);s.upload(data.sigma.data(),stream.stream);
    RuntimeObjective objective{x.ptr,p.ptr,y.ptr,s.ptr,ideal.ptr,n,-1,int(layout.objective),request.seed,layout.shift,request.noise==NoiseAssumption::Deterministic};
    JFMRuntimeGpuBatch out;out.draws.resize(request.samples);
    auto run=[&](int offset,int size,lm::Result* destination){
        if(cancelled())throw ModelError(ErrorCode::Cancelled,{},"GPU fit cancelled between chunks");
        objective.measured=offset<0?y.ptr:noisy.ptr;
        if(offset>=0){void* args[]={&objective,&offset,&size,&noisy.ptr};stream.launch(kernel.noise,n*size,args);}
        auto l=layout;int limit=request.iterations;void* args[]={&objective,&l,&offset,&size,&limit,&result.ptr};stream.launch(kernel.fit,size,args);
        checked(api().cuMemcpyDtoH(destination,result.ptr,size*sizeof(lm::Result)));
        if(cancelled())throw ModelError(ErrorCode::Cancelled,{},"GPU fit cancelled before publication");
    };
    run(-1,1,&out.baseline);
    if(request.samples) {
        if(!std::isfinite(out.baseline.chi))throw std::runtime_error("GPU baseline is invalid");
        std::vector<double> fitted=request.starts;unsigned c=0;
        const auto parameters=request.revision->compiled->parameters();for(unsigned i=0;i<parameters.size();++i)if(parameters[i].free)fitted[i]=out.baseline.p[c++];
        // Baseline buffer is immutable for every draw; starts retain the request values.
        Buffer baseline(fitted.size()*sizeof(double));baseline.upload(fitted.data(),stream.stream);CUdeviceptr noJacobian=0;
        void* args[]={&x.ptr,&baseline.ptr,&n,&ideal.ptr,&noJacobian,&states.ptr};stream.launch(kernel.evaluate,n,args);
        std::vector<RuntimeStatus> status(n);states.download(status.data());
        for(const auto& point:status)if(point.code!=ErrorCode::Ok)
            throw ModelError(point.code,request.revision->compiled->instructions()[point.node].authors.front(),"GPU MC baseline evaluation failed");
        for(int offset=0;offset<request.samples;offset+=chunk)run(offset,std::min(chunk,request.samples-offset),out.draws.data()+offset);
    }
    out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return out;
}
#else
struct JFMRuntimeGpu {};
JFMRuntimeGpuCompilation PrepareJFMRuntimeGpu(const JFMRuntimeRevision&,std::stop_token){return {{},"CUDA/NVRTC is not built",0,false};}
JFMRuntimeGpuBatch FitJFMRuntimeGpu(const JFMRuntimeGpu&,const JFMRuntimeFitRequest&,const GpuParamLayout&,const std::function<bool()>&){throw std::runtime_error("CUDA/NVRTC is not built");}
EvalStatus EvaluateJFMRuntimeGpu(const JFMRuntimeGpu&,const CompiledModel&,InputView,std::span<const double>,std::span<double>,std::span<double>){return {ErrorCode::InvalidModel};}
#endif
}
