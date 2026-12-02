#include "solver/lm_core.hpp"
#include <cuda_runtime.h>
#include <gtest/gtest.h>
#include <vector>

namespace {
__global__ void wlogSweep(double* values, int count) {
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=count)return;
    double L=-700.+5700.*i/(count-1);
    values[2*i]=lm::wlog(L,true);
    values[2*i+1]=lm::mixedWlog(L,true);
}
}
TEST(JFMMixedPrecision, RefinesAcrossFloatExponentRange) {
    int devices=0;
    if(cudaGetDeviceCount(&devices)!=cudaSuccess||!devices)GTEST_SKIP();
    constexpr int count=4097;
    double* device=nullptr;
    ASSERT_EQ(cudaMalloc(&device,2*count*sizeof(double)),cudaSuccess);
    wlogSweep<<<(count+127)/128,128>>>(device,count);
    const auto launch=cudaGetLastError();
    std::vector<double> values(2*count);
    const auto copy=cudaMemcpy(values.data(),device,values.size()*sizeof(double),cudaMemcpyDeviceToHost);
    const auto freed=cudaFree(device);
    ASSERT_EQ(launch,cudaSuccess);ASSERT_EQ(copy,cudaSuccess);ASSERT_EQ(freed,cudaSuccess);
    for(int i=0;i<count;++i) {
        ASSERT_TRUE(std::isfinite(values[2*i+1]));
        EXPECT_LE(std::abs(values[2*i+1]-values[2*i]),4e-15*std::abs(values[2*i]))<<i;
    }
    for(double L:{-40.,0.,1.,3.,1e31})
        EXPECT_LE(std::abs(lm::mixedWlog(L,true)-lm::wlog(L,true)),4e-15*lm::wlog(L,true));
}
