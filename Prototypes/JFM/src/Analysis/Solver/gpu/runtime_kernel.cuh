#pragma once
#include "solver/lm_policy425.hpp"
#include "sst/physics/detail/jfm_runtime_kernel.hpp"
#include "sst/physics/detail/coupled_kernel.hpp"
using namespace sst::math::model;
struct RuntimeStatus { ErrorCode code=ErrorCode::Ok; unsigned node=0; };
// Generated only from validated canonical instructions, never author source.
__device__ double runtimePoint(const double*,const double*,double*,RuntimeStatus&);
struct RuntimeObjective {
    const double *inputs,*parameters,*measured,*sigma,*ideal;
    int count,sample,mode;
    unsigned long long seed;
    double shift;
    bool deterministic;
    __device__ bool cancelled() const {return false;}
    __device__ double projectedGradient(const GpuParamLayout& l,const double* p,double chi,const double* h,const double* g) const {
        return lm::gradient(l,p,l.objective==JfmObjective::LogLegacy?chi:fmax(chi,double(max(1,l.dof))),h,g);
    }
    __device__ double operator()(GpuModelType,const GpuParamLayout& l,const double* p,const double*,const double*,int,double* h,double* g,bool,bool) {
        double all[RUNTIME_PARAMETERS?RUNTIME_PARAMETERS:1];for(int j=0;j<RUNTIME_PARAMETERS;++j)all[j]=parameters[j];
        for(int j=0;j<l.n_free;++j)all[runtimeFree[j]]=p[j];
        if(g){for(int j=0;j<8;++j)g[j]=0;for(int j=0;j<64;++j)h[j]=0;}
        double chi=0;
        for(int i=0;i<count;++i) {
            double dj[RUNTIME_FREE?RUNTIME_FREE:1];RuntimeStatus status;
            const double value=runtimePoint(inputs+i*RUNTIME_INPUTS,all,g?dj:nullptr,status);
            if(status.code!=ErrorCode::Ok)return lm::inf;
            const double s=sigma?sigma[i]:1;
            const double y=measured[i];
            double residual,derivative;
            if(mode==0){residual=lm::relativeLogResidual(value,y);derivative=-1/value/log(y);}
            else {auto layout=l;layout.shift=shift;residual=lm::statisticalResidual(value,y,s,layout,&derivative);}
            if(!isfinite(residual)||!isfinite(derivative))return lm::inf;
            chi+=residual*residual;
            if(g)for(int c=0;c<RUNTIME_FREE;++c){double jc=dj[c]*derivative;g[c]+=jc*residual;
                for(int k=0;k<=c;++k)h[c*8+k]+=jc*dj[k]*derivative;}
        }
        if(g)for(int c=0;c<RUNTIME_FREE;++c)for(int k=0;k<c;++k)h[k*8+c]=h[c*8+k];
        return chi;
    }
};
extern "C" __global__ void runtimeFit(RuntimeObjective objective,GpuParamLayout layout,int offset,int size,int limit,lm::Result* output) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);if(i>=size)return;
    objective.sample=offset<0?-1:offset+i;
    if(offset>=0)objective.measured+=i*objective.count;
    double start[8]={};for(int c=0;c<RUNTIME_FREE;++c)start[c]=objective.parameters[runtimeFree[c]];
    output[i]=lm::fit_variant<RuntimeObjective,false>(GpuModelType::SD0,layout,start,nullptr,nullptr,objective.count,limit,objective);
}
extern "C" __global__ void runtimeNoise(RuntimeObjective objective,int offset,int size,double* output) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);if(i>=size*objective.count)return;
    const int point=i%objective.count,sample=offset+i/objective.count;
    output[i]=objective.ideal[point]+(objective.deterministic?0:objective.sigma[point]*lm::normal(objective.seed,sample,point));
}
extern "C" __global__ void runtimeEvaluate(const double* inputs,const double* parameters,int count,double* output,double* jacobian,RuntimeStatus* status) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);if(i>=count)return;
    RuntimeStatus current;
    output[i]=runtimePoint(inputs+i*RUNTIME_INPUTS,parameters,jacobian?jacobian+i*RUNTIME_FREE:nullptr,current);
    status[i]=current;
}
