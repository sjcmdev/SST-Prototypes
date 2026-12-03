#include <gtest/gtest.h>
#include "solver/lm_core.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <thread>
#include <vector>

namespace {
constexpr std::array domains{lm::RngDomain::NoiseRadius,lm::RngDomain::NoiseAngle,lm::RngDomain::Start};
double correlation(const std::vector<double>& x,const std::vector<double>& y,int lag=0) {
    double sx=0,sy=0,xx=0,yy=0,xy=0;
    const auto n=x.size()-lag;
    for (std::size_t i=0;i<n;++i) {
        const auto a=x[i],b=y[i+lag];sx+=a;sy+=b;xx+=a*a;yy+=b*b;xy+=a*b;
    }
    return (xy-sx*sy/n)/std::sqrt((xx-sx*sx/n)*(yy-sy*sy/n));
}
void unique(std::vector<std::uint64_t>& keys) {
    std::sort(keys.begin(),keys.end());
    EXPECT_EQ(std::adjacent_find(keys.begin(),keys.end()),keys.end());
}
}

TEST(JFMRng, ExhaustiveSmallCountersAndHashedKeysNeverOverlap) {
    for (auto seed:{0ULL,42ULL,~0ULL}) {
        std::vector<std::uint64_t> counters,bits;
        for (int sample=0;sample<64;++sample) for (int i=0;i<64;++i) for (auto domain:domains) {
            counters.push_back(lm::rngCounter(domain,sample,i));
            bits.push_back(lm::rngBits(seed,domain,sample,i));
        }
        for (int sample:{0,INT_MAX}) for (int i:{0,INT_MAX}) for (auto domain:domains) {
            if (sample==0&&i==0) continue;
            counters.push_back(lm::rngCounter(domain,sample,i));
            bits.push_back(lm::rngBits(seed,domain,sample,i));
        }
        unique(counters);unique(bits);
    }
}

TEST(JFMRng, MillionSamplesHaveDisjointNoiseAndStartKeys) {
    std::vector<std::uint64_t> bits;bits.reserve(5000000);
    for (int sample=0;sample<1000000;++sample) {
        const int point=int(lm::mix(sample)&INT_MAX);
        for (int i:{point,point^1}) for (auto domain:{lm::RngDomain::NoiseRadius,lm::RngDomain::NoiseAngle})
            bits.push_back(lm::rngBits(0xfedcba9876543210ULL,domain,sample,i));
        bits.push_back(lm::rngBits(0xfedcba9876543210ULL,lm::RngDomain::Start,sample,sample%7));
    }
    unique(bits);
}

TEST(JFMRng, GaussianNoiseAndStartAreUncorrelatedAcrossSamplesAndPoints) {
    constexpr int n=1000000;
    // Six standard errors, fixed seeds; the former noise-squared lag-1 was ~0.0594.
    constexpr double bound=.006;
    std::vector<double> noise(n),square(n),start(n),within(n),withinSquare(n);
    double mean=0,second=0;
    for (int i=0;i<n;++i) {
        noise[i]=lm::normal(12345,i,0);square[i]=noise[i]*noise[i];
        start[i]=2*lm::unit(lm::rngBits(12345,lm::RngDomain::Start,i,0))-1;
        within[i]=lm::normal(12345,i/32,i%32);withinSquare[i]=within[i]*within[i];
        mean+=noise[i];second+=square[i];
    }
    EXPECT_NEAR(mean/n,0,bound);EXPECT_NEAR(second/n,1,.009);
    for (int lag:{1,2,3,7,31}) {
        EXPECT_NEAR(correlation(noise,noise,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(square,square,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(within,within,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(withinSquare,withinSquare,lag),0,bound)<<lag;
    }
    for (int lag:{0,1,2,7}) {
        EXPECT_NEAR(correlation(noise,start,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(start,noise,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(square,start,lag),0,bound)<<lag;
        EXPECT_NEAR(correlation(start,square,lag),0,bound)<<lag;
    }
}

TEST(JFMRng, SameSeedIsBitIdenticalAcrossWorkersAndChunkOrder) {
    constexpr int n=4096;
    std::vector<double> sequential(n),parallel(n);
    const auto seed=0xfedcba9876543210ULL;
    for (int i=0;i<n;++i)sequential[i]=lm::normal(seed,i,31);
    std::vector<std::thread> workers;
    for (int t=0;t<4;++t)workers.emplace_back([&,t]{
        for (int i=n-1-t;i>=0;i-=4)parallel[i]=lm::normal(seed,i,31);
    });
    for (auto& worker:workers)worker.join();
    EXPECT_EQ(sequential,parallel);
    EXPECT_NE(sequential[0],lm::normal(seed^1,0,31));
}
