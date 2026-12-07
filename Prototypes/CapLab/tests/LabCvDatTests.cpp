#include <gtest/gtest.h>
#include "IO/LabCvDat.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace SST::Prototypes::CapLab {
namespace {
std::string Load(int cell) {
    const auto path=std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/lab_cv"/("cv_100E+3Hz_295K_7_Cell_"+std::to_string(cell)+".dat");
    std::ifstream in(path,std::ios::binary);std::ostringstream s;s<<in.rdbuf();return s.str();
}
}
TEST(LabCvDat, OwnerFilesHeaderAndColumns) {
    for(int cell=1;cell<=3;++cell) {
        const auto text=Load(cell);ASSERT_FALSE(text.empty());ASSERT_TRUE(LooksLikeLabCvDat(text));
        const auto t=ParseLabCvDat(text);
        EXPECT_EQ(t.sample_name,"Cell_"+std::to_string(cell));EXPECT_DOUBLE_EQ(t.area_m2,47.5e-6);
        EXPECT_NEAR(t.temperature_K,295.12,1e-9);EXPECT_DOUBLE_EQ(t.frequency_Hz,1e5);EXPECT_DOUBLE_EQ(t.eps_r,10);
        ASSERT_TRUE(t.wait_ms);EXPECT_DOUBLE_EQ(*t.wait_ms,0);
        ASSERT_EQ(t.V.size(),57u);EXPECT_EQ(t.C_F.size(),57u);EXPECT_EQ(t.instrument_x_um.size(),57u);EXPECT_EQ(t.instrument_N_cm3.size(),57u);
        if(cell==3)EXPECT_LT(t.C_F.back(),0.);  // instrument glitch kept as measured
        EXPECT_DOUBLE_EQ(t.V.front(),-2.);EXPECT_NEAR(t.V.back(),.8,1e-12);
        // instrument depth x = eps*A/C (um) must agree with the lab's own column
        for(std::size_t i=0;i<t.V.size();++i)if(t.C_F[i]>0)EXPECT_NEAR(t.eps_r*8.8541878128e-12*t.area_m2/t.C_F[i]*1e6,t.instrument_x_um[i],1e-4*t.instrument_x_um[i]);
    }
}
TEST(LabCvDat, RefusesMissingOrUnsupportedMetadata) {
    auto text=Load(1);
    EXPECT_FALSE(LooksLikeLabCvDat("f\tC\tRp\n1\t2\t3\n"));
    auto bad=text;bad.replace(bad.find("mm^2"),4,"foo^2");EXPECT_THROW(ParseLabCvDat(bad),std::invalid_argument);
    bad=text;bad.replace(bad.find("rEspilon"),8,"rEspiloX");EXPECT_THROW(ParseLabCvDat(bad),std::invalid_argument);
    EXPECT_THROW(ParseLabCvDat("not a lab file"),std::invalid_argument);
}
}
