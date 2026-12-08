#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include "gpu/gpu_types.hpp"
#include "cpu_kernel.hpp"
#if defined(TRACY_ENABLE) && !defined(__CUDACC__)
#include <tracy/Tracy.hpp>
#endif
#ifdef __CUDACC__
#define JFM_HD __host__ __device__
#else
#define JFM_HD
using std::isfinite;
using std::isnan;
#endif
#include "lm_shared_math.hpp"
#include "sst/physics/detail/jfm_diode_kernel.hpp"
namespace lm {
constexpr double K = 1.380649e-23 / 1.602176634e-19;
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double ftol=1e-12, gtol=1e-8, xtol=1e-9;
struct Result {
 double p[8]={}, chi=inf, gradient=inf, relative_change=inf, step=inf;
 int iterations=0, status=0; // 0=max_iter, 1=stationary, 2=invalid, 3=damping exhausted, 4=NM stagnation
};
JFM_HD inline uint64_t mix(uint64_t x) {
 x+=0x9E3779B97F4A7C15ULL; x=(x^(x>>30))*0xBF58476D1CE4E5B9ULL;
 x=(x^(x>>27))*0x94D049BB133111EBULL; return x^(x>>31);
}
JFM_HD inline double unit(uint64_t b) { return ((b>>11)+1.0)*(1.0/9007199254740993.0); }
enum class RngDomain : uint64_t { NoiseRadius=0, NoiseAngle=1, Start=2 };
// RNG v2: nonnegative int sample/index occupy disjoint 31-bit fields; domains
// occupy two bits. For a fixed seed, XOR and the bijective mix preserve unique
// counters (including both Box-Muller uniforms). Never fold a sample into seed:
// use its global index on CPU/CUDA, independent of workers, chunks and device.
JFM_HD inline uint64_t rngCounter(RngDomain domain,int sample,int index) {
 return (uint64_t(sample)<<33)|(uint64_t(index)<<2)|uint64_t(domain);
}
JFM_HD inline uint64_t rngBits(uint64_t seed,RngDomain domain,int sample,int index) {
 return mix(mix(seed)^rngCounter(domain,sample,index));
}
JFM_HD inline double normal(uint64_t seed,int sample,int i) {
 return sqrt(-2*log(unit(rngBits(seed,RngDomain::NoiseRadius,sample,i))))*
     cos(6.28318530717958647692*unit(rngBits(seed,RngDomain::NoiseAngle,sample,i)));
}
// Archive replay only: v1 HDF5 recipes predate independent sample streams.
inline double legacyNormal(uint64_t seed,int i) {
 uint64_t b=seed+uint64_t(i)*0x9E3779B97F4A7C15ULL;
 return sqrt(-2*log(unit(mix(b))))*cos(6.28318530717958647692*unit(mix(b+0xD1B54A32D192ED03ULL)));
}
JFM_HD inline void start(const GpuParamLayout& l,uint64_t seed,int sample,double pct,double* p) {
 for(int j=0;j<l.n_free;++j) {
  double s=l.fixed_values[l.free_to_total[j]];
  double scale=fabs(s)>1e-300?fabs(s):fmax((l.max_bounds[j]-l.min_bounds[j])*1e-12,1e-15);
  p[j]=fmin(fmax(s+(2*unit(rngBits(seed,RngDomain::Start,sample,j))-1)*pct*.01*scale,l.min_bounds[j]),l.max_bounds[j]);
 }
}
using sst::math::jfm::wlog;
using sst::math::jfm::sum4;
using sst::math::jfm::ScalarMath;
using sst::physics::jfm::currentKernel;
JFM_HD inline double current(GpuModelType model,double v,const double* p,double T,double* jac=nullptr,bool shared=false) {
 return currentKernel(ScalarMath{shared},model,v,p,T,jac);
}
JFM_HD inline void full(const GpuParamLayout& l,const double* p,double* out) {
 for(int j=0;j<l.n_total;++j)out[j]=l.fixed_values[j];
 for(int j=0;j<l.n_free;++j)out[l.free_to_total[j]]=p[j];
}
// Kept verbatim for dark-fit regression.
JFM_HD inline double relativeLogResidual(double predicted, double measured, bool precise=true, bool shared=true, double* jacobian=nullptr) {
 if(!(predicted>0&&measured>0)||!isfinite(predicted)||!isfinite(measured)||measured==1)return inf;
 double ly=mlog(measured,shared);
 if(jacobian)for(int k=0;k<7;++k)jacobian[k]=-jacobian[k]/predicted/ly;
 return precise&&fabs(predicted-measured)<.5*measured?-mlog1p((predicted-measured)/measured,shared)/ly:1-mlog(predicted,shared)/ly;
}
JFM_HD inline double currentSigma(const GpuParamLayout& l, double measured, int i) {
 return l.point_sigma ? l.point_sigma[i] : l.sigma_rel*fabs(measured)+l.sigma_abs;
}
// Tangent continuation of log keeps the residual and analytic derivative continuous at k sigma.
JFM_HD inline double statisticalResidual(double predicted, double measured, double sigma,
 const GpuParamLayout& l, double* derivative=nullptr, bool shared=true) {
 if(!isfinite(predicted)||!isfinite(measured)||!(sigma>0)||!isfinite(sigma))return inf;
 double r, d;
 if(l.objective==JfmObjective::SignedSigma) { r=(predicted-measured)/sigma; d=1/sigma; }
 else {
  const double x=predicted+l.shift,y=measured+l.shift,t=l.switch_k*sigma;
  const double scale=fmax(y,t)/sigma;
  if(x<=t&&y<=t)r=(predicted-measured)/sigma;
  else if(x>t&&y>t)r=scale*mlog1p((predicted-measured)/y,shared);
  else {
   const double fx=x>t?mlog(x/t,shared):(x-t)/t;
   const double fy=y>t?mlog(y/t,shared):(y-t)/t;
   r=scale*(fx-fy);
  }
  d=scale/fmax(x,t);
 }
 if(derivative)*derivative=d;
 return r;
}
// Measured V=0 interpolation, independent of fitted Iph; never extrapolate.
JFM_HD inline double iscShift(const double* v,const double* y,int count) {
 for(int i=0;i<count;++i)if(v[i]==0)return -y[i];
 for(int i=1;i<count;++i)if((v[i-1]<0&&v[i]>0)||(v[i-1]>0&&v[i]<0))
  return -(y[i-1]+(y[i]-y[i-1])*(-v[i-1])/(v[i]-v[i-1]));
 return NAN;
}
struct ScalarCurrentEvaluator {
 bool shared;
 JFM_HD double operator()(int,double v,GpuModelType model,const double* p,double T,double* jac) {
  return current(model,v,p,T,jac,shared);
 }
};
template<class Evaluator> JFM_HD inline double objectiveKernel(GpuModelType model,const GpuParamLayout& l,const double* p,const double* v,const double* y,int count,double* h,double* g,bool precise,bool shared,Evaluator evaluate) {
#if defined(TRACY_ENABLE) && !defined(__CUDACC__)
 ZoneScopedN("JFM.objective.model");
 // Model, Lambert W and analytic Jacobian are fused; measure the batch, never individual points.
 ZoneNamedN(jfmJacobian,"JFM.Jacobian",g!=nullptr);
 ZoneNamedN(jfmLambertW,"JFM.LambertW.batch",true);
#endif
 double params[8];full(l,p,params);double chi=0;
 if(g)for(int j=0;j<l.n_free;++j){g[j]=0;for(int k=0;k<l.n_free;++k)h[j*8+k]=0;}
 for(int i=0;i<count;++i) {
  double dj[8],I=evaluate(i,v[i],model,params,l.T,g?dj:nullptr);
  double r;
  if(l.objective==JfmObjective::LogLegacy) {
   if(!(y[i]>0&&I>0)||!isfinite(I)||y[i]==1)return inf;
   r=relativeLogResidual(I,y[i],precise,shared,g?dj:nullptr);
  } else {
   double derivative;
   r=statisticalResidual(I,y[i],currentSigma(l,y[i],i),l,&derivative,shared);
   if(!isfinite(r))return inf;
   if(g)for(int k=0;k<7;++k)dj[k]*=derivative;
  }
  // Point order is part of the LM polish acceptance contract.
  chi+=r*r;
  if(g) {
   double jv[8];for(int j=0;j<l.n_free;++j)jv[j]=dj[l.free_to_total[j]];
   for(int j=0;j<l.n_free;++j){g[j]+=jv[j]*r;for(int k=0;k<=j;++k)h[j*8+k]+=jv[j]*jv[k];}
  }
 }
 if(g)for(int j=0;j<l.n_free;++j)for(int k=0;k<j;++k)h[k*8+j]=h[j*8+k];
 return chi;
}
JFM_HD inline double objectiveScalar(GpuModelType model,const GpuParamLayout& l,const double* p,const double* v,const double* y,int count,double* h=nullptr,double* g=nullptr,bool precise=false,bool shared=false) {
 return objectiveKernel(model,l,p,v,y,count,h,g,precise,shared,ScalarCurrentEvaluator{shared});
}
JFM_HD inline double objective(GpuModelType model,const GpuParamLayout& l,const double* p,const double* v,const double* y,int count,double* h=nullptr,double* g=nullptr,bool precise=false,bool shared=false) {
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__CUDACC__)
 if(shared)return cpu::objective(model,l,p,v,y,count,h,g,precise);
#endif
 return objectiveScalar(model,l,p,v,y,count,h,g,precise,shared);
}
JFM_HD inline bool active(const GpuParamLayout& l,const double* p,const double* g,int j) {
 return (p[j]<=l.min_bounds[j]&&g[j]>0)||(p[j]>=l.max_bounds[j]&&g[j]<0);
}
JFM_HD inline double gradient(const GpuParamLayout& l,const double* p,double chi,const double* h,const double* g) {
 double norm=0;
 for(int j=0;j<l.n_free;++j)if(!isfinite(g[j])||!isfinite(h[j*8+j]))return inf;
 for(int j=0;j<l.n_free;++j)if(!active(l,p,g,j))norm=fmax(norm,fabs(g[j])/sqrt(fmax(h[j*8+j]*chi,1e-300)));
 return norm;
}
JFM_HD inline bool solve(double* a,double* b,int n) {
 for(int j=0;j<n;++j) {
  int pivot=j;for(int k=j+1;k<n;++k)if(fabs(a[k*8+j])>fabs(a[pivot*8+j]))pivot=k;
  if(!(fabs(a[pivot*8+j])>1e-30))return false;
  if(pivot!=j) {for(int k=j;k<n;++k){double t=a[j*8+k];a[j*8+k]=a[pivot*8+k];a[pivot*8+k]=t;}double t=b[j];b[j]=b[pivot];b[pivot]=t;}
  for(int k=j+1;k<n;++k){double c=a[k*8+j]/a[j*8+j];for(int t=j+1;t<n;++t)a[k*8+t]-=c*a[j*8+t];b[k]-=c*b[j];}
 }
 for(int j=n-1;j>=0;--j){for(int k=j+1;k<n;++k)b[j]-=a[j*8+k]*b[k];b[j]/=a[j*8+j];}
 return true;
}
}
