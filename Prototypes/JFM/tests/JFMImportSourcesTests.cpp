#include <gtest/gtest.h>
#include "IO/JFMImportSources.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <chrono>

namespace SST::Prototypes::JFM
{
    TEST(JFMImportSources, SharedCollectorPreservesSeriesFolderTreeAndExtensions)
    {
        const Path root{FileSystem::TempDirectoryPath()/("jfm-clshare2-"+std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()))};
        struct Cleanup { Path root; ~Cleanup() {FileSystem::RemoveAll(root.Native());} } cleanup{root};
        ASSERT_TRUE(FileSystem::CreateDirectories(root.Join("group/series").Native()));
        std::string error;
        const auto top=root.Join("a.DAT"), nested=root.Join("group/series/b.iv");
        ASSERT_TRUE(TextFileIO::Save(top,"test",error)); ASSERT_TRUE(TextFileIO::Save(nested,"test",error));
        ASSERT_TRUE(TextFileIO::Save(root.Join("ignored.bin"),"test",error));
        auto flat=BuildImportGroups({root},false,JFMImportPlacement::NewSeries,{});
        ASSERT_EQ(flat.size(),1); EXPECT_EQ(flat[0].paths,std::vector<Path>{top});
        auto tree=BuildImportGroups({root},false,JFMImportPlacement::PreserveFolderTree,{});
        ASSERT_EQ(tree.size(),2);
        EXPECT_EQ(tree[1].seriesName,"series"); EXPECT_EQ(tree[1].paths,std::vector<Path>{nested});
        EXPECT_EQ(tree[1].groupPath,(std::vector<std::string>{root.filename().Utf8(),"group"}));
        auto existing=BuildImportGroups({root},true,JFMImportPlacement::ExistingSeries,"existing");
        ASSERT_EQ(existing.size(),2);
        for (const auto &group : existing) { EXPECT_EQ(group.targetSeriesId,"existing"); EXPECT_TRUE(group.groupPath.empty()); }
        EXPECT_EQ(CollectImportSourcePaths({root,nested},true).size(),2);
        std::vector<std::string> warnings;
        EXPECT_TRUE(BuildImportGroups({root.Join("missing-folder")},true,JFMImportPlacement::NewSeries,{},&warnings).empty());
        EXPECT_FALSE(warnings.empty());
        // Explicit missing data files still reach the parser, preserving JFM's per-file error policy.
        auto missing=BuildImportGroups({root.Join("missing.dat")},false,JFMImportPlacement::NewSeries,{});
        ASSERT_EQ(missing.size(),1); EXPECT_EQ(missing[0].paths.size(),1);
    }
}

#include "IO/JFMNativeDat.hpp"
TEST(JFMNativeDat, ImportsWithoutPythonAndReportsActionableFileErrors) {
    using namespace SST;using namespace SST::Prototypes::JFM;
    const Path path=Path::FromResolved(FileSystem::TempDirectoryPath()/"sst-native-T280.dat");
    struct Cleanup {Path path;~Cleanup(){FileSystem::Remove(path.Native());}} cleanup{path};
    std::string error;ASSERT_TRUE(TextFileIO::Save(path,"# measurement\n-1;0,1\n0;0,2\n1;0,3\n",error));
    JFMPythonImportBridge bridge(Path{"missing-python-root"});
    auto imported=bridge.ImportFiles({path},{});ASSERT_TRUE(imported)<<imported.Error().technicalDetails;
    ASSERT_EQ(imported->characteristics.size(),1u);const auto& curve=imported->characteristics.front();
    EXPECT_EQ(curve.data.voltage,(std::vector<double>{-1,0,1}));EXPECT_EQ(curve.data.current,(std::vector<double>{.1,.2,.3}));
    EXPECT_EQ(curve.info.temperatureK,280);EXPECT_EQ(curve.info.sourceRecordKey,"0");
    auto missing=bridge.ImportFiles({path.parent_path()/"missing.dat"},{});ASSERT_FALSE(missing);
    EXPECT_EQ(missing.Error().category,ErrorCategory::IO);EXPECT_FALSE(missing.Error().suggestion.empty());
    ASSERT_TRUE(TextFileIO::Save(path,"Voltage [V];I [A];J [A/cm2]\n0;0.1;0.2\n1;0.3;0.4\n",error));
    auto named=bridge.ImportFiles({path},{});ASSERT_TRUE(named)<<named.Error().technicalDetails;
    EXPECT_EQ(named->characteristics.front().data.current,(std::vector<double>{.1,.3}));
    EXPECT_EQ(named->characteristics.front().data.currentDensity,(std::vector<double>{.2,.4}));
    EXPECT_EQ(named->characteristics.front().info.columns[0].unit,"V");
    JFMImportOptions custom;custom.namePattern="{T}";EXPECT_FALSE(CanImportNativeDat({path},custom));
    custom={};custom.parser="dat_python";EXPECT_FALSE(CanImportNativeDat({path},custom));
}

TEST(JFMNativeDat, SeriesLayoutsTemperaturesAndStableKeys) {
    using namespace SST;using namespace SST::Prototypes::JFM;
    const Path path=Path::FromResolved(FileSystem::TempDirectoryPath()/"series_290K.dat");
    struct Cleanup {Path path;~Cleanup(){FileSystem::Remove(path.Native());}} cleanup{path};
    const auto load=[&](const std::string& text,JFMImportOptions options=JFMImportOptions{}) {
        std::string error;EXPECT_TRUE(TextFileIO::Save(path,text,error));
        return ImportNativeDat({path},options,{});
    };
    auto sweeps=load("0 1\n1 2\n2 3\n0 4\n1 5\n2 6\n");
    ASSERT_TRUE(sweeps);ASSERT_EQ(sweeps->characteristics.size(),2u);
    EXPECT_EQ(sweeps->characteristics[1].data.current,(std::vector<double>{4,5,6}));
    EXPECT_EQ(sweeps->characteristics[0].info.sweep.direction,"increasing");
    auto reverse=load("0 1\n1 2\n2 3\n1 4\n0 5\n");
    ASSERT_TRUE(reverse);ASSERT_EQ(reverse->characteristics.size(),2u);
    EXPECT_EQ(reverse->characteristics[1].info.sweep.direction,"decreasing");
    JFMImportOptions loop;loop.splitForwardReverse=false;
    auto full=load("0 1\n1 2\n2 3\n1 4\n0 5\n",loop);
    ASSERT_TRUE(full);EXPECT_EQ(full->characteristics.size(),1u);
    auto wide=load("V;I_300K;I_310K\n0;1;2\n1;3;4\n");
    ASSERT_TRUE(wide);ASSERT_EQ(wide->characteristics.size(),2u);
    EXPECT_EQ(wide->characteristics[0].info.temperatureK,300);
    EXPECT_EQ(wide->characteristics[1].info.temperatureSource,"column_header");
    auto chosen=wide->characteristics[0].info.importOptions;
    chosen.seriesTemperaturesK[path.Utf8()+"|"+wide->characteristics[0].info.sourceRecordKey]=330;
    auto manual=ImportNativeDat({path},chosen,{});ASSERT_TRUE(manual);
    EXPECT_EQ(manual->characteristics[0].info.temperatureK,330);
    EXPECT_EQ(manual->characteristics[0].info.temperatureSource,"manual");
    EXPECT_EQ(manual->characteristics[1].info.sourceRecordKey,wide->characteristics[1].info.sourceRecordKey);
    auto blocks=load("# T=27°C\n0 1\n1 2\n\n# T=310 K\n0 3\n1 4\n");
    ASSERT_TRUE(blocks);ASSERT_EQ(blocks->characteristics.size(),2u);
    EXPECT_NEAR(*blocks->characteristics[0].info.temperatureK,300.15,1e-9);
    EXPECT_EQ(blocks->characteristics[1].info.temperatureK,310);
    auto paired=load("V1;I1;V2;I2\n0;1;2;3\n1;2;3;4\n");
    ASSERT_TRUE(paired);ASSERT_EQ(paired->characteristics.size(),2u);
    EXPECT_EQ(paired->characteristics[1].data.voltage,(std::vector<double>{2,3}));
    auto longData=load("V;I_320K;T [K]\n0;1;300\n1;2;300.000001\n0;3;310\n1;4;310\n");
    ASSERT_TRUE(longData);ASSERT_EQ(longData->characteristics.size(),2u);
    EXPECT_EQ(longData->characteristics[0].info.temperatureK,300);
    EXPECT_EQ(longData->characteristics[0].info.temperatureSource,"column");
    auto single=load("0 1\n1 2\n");ASSERT_TRUE(single);
    EXPECT_EQ(single->characteristics[0].info.sourceRecordKey,"0");
    EXPECT_EQ(single->characteristics[0].info.temperatureK,290);
    JFMImportOptions off;off.temperatureExtraction="off";
    auto missing=load("0 1\n1 2\n",off);ASSERT_TRUE(missing);
    EXPECT_TRUE(missing->characteristics[0].info.qc.hasMissingTemperature);
    EXPECT_FALSE(missing->warnings.empty());
}

TEST(JFMNativeDat, TsvUsesTheNativeReaderAndPreservesScapsTemperature) {
    using namespace SST; using namespace SST::Prototypes::JFM;
    const Path path=Path::FromResolved(FileSystem::TempDirectoryPath()/"cigs-light-T340K.tsv");
    struct Cleanup {Path path;~Cleanup(){FileSystem::Remove(path.Native());}} cleanup{path};
    std::string error;
    ASSERT_TRUE(TextFileIO::Save(path,"voltage_V\tcurrent_A\n-0.1\t-0.03\n0\t-0.029\n0.1\t-0.028\n",error));
    EXPECT_TRUE(IsJFMDataFile(path)); EXPECT_TRUE(CanImportNativeDat({path},{}));
    auto imported=ImportNativeDat({path},{},{});ASSERT_TRUE(imported)<<imported.Error().technicalDetails;
    ASSERT_EQ(imported->characteristics.size(),1);
    EXPECT_EQ(imported->characteristics[0].info.temperatureK,340.);
    EXPECT_TRUE(imported->characteristics[0].data.currentDensity.empty());
    EXPECT_EQ(imported->characteristics[0].data.current,(std::vector<double>{-.03,-.029,-.028}));
}

TEST(JFMNativeDat, BoundedPreviewDoesNotReadMalformedTailAndReviewIsRecorded) {
    using namespace SST;using namespace SST::Prototypes::JFM;
    const Path path=Path::FromResolved(FileSystem::TempDirectoryPath()/"plimp3_T280.dat");
    struct Cleanup {Path p;~Cleanup(){FileSystem::Remove(p.Native());}} cleanup{path};
    std::string text="# T = 290 K\n",error;
    for(int i=0;i<20000;++i)text+=std::to_string(i)+" 1\n";
    text+="broken tail\n";ASSERT_TRUE(TextFileIO::Save(path,text,error));
    JFMPythonImportBridge bridge(Path{});JFMImportOptions options;options.seriesLayout="single";
    auto sample=bridge.PreviewFile(path,options);ASSERT_TRUE(sample)<<sample.Error().technicalDetails;
    ASSERT_EQ(sample->characteristics.size(),1);EXPECT_EQ(sample->characteristics[0].data.voltage.size(),512);
    EXPECT_EQ(sample->characteristics[0].info.importMetadata.front().status,sst::plotlab::MetadataStatus::Conflict);
    EXPECT_FALSE(bridge.ImportFiles({path},options,{}));
    ASSERT_TRUE(TextFileIO::Save(path,"# T = 290 K\n0 1\n1 2\n",error));
    EXPECT_FALSE(bridge.ImportFiles({path},options,{}));
    options.measurementProfile=sst::plotlab::ImportRecipe{};
    options.measurementProfile->resolutions.push_back({path.Utf8(),"temperature_K","jfm.header_temperature/header","Reviewed instrument header",{}});
    auto accepted=bridge.ImportFiles({path},options,{});ASSERT_TRUE(accepted)<<accepted.Error().technicalDetails;
    EXPECT_EQ(accepted->characteristics[0].info.temperatureK,290);
    EXPECT_EQ(accepted->characteristics[0].info.importMetadata.front().resolution,"Reviewed instrument header");
}
TEST(JFMNativeDat, SharedHzbPresetImportsSixteenFilesWithTheirTemperatures) {
    using namespace SST;using namespace SST::Prototypes::JFM;
    const char* directory=std::getenv("SST_JFM_GUI_HZB");if(!directory)GTEST_SKIP()<<"Set SST_JFM_GUI_HZB to the original HZB files";
    std::vector<Path> paths;for(const auto& file:std::filesystem::directory_iterator(directory))if(file.path().extension()==".dat")paths.emplace_back(file.path());
    JFMImportOptions options;options.measurementProfile=sst::plotlab::hzbImportRecipe();
    auto result=ImportNativeDat(paths,options,{});ASSERT_TRUE(result)<<result.Error().technicalDetails;
    ASSERT_EQ(result->characteristics.size(),16);
    std::vector<double> temperatures;for(const auto& curve:result->characteristics){ASSERT_TRUE(curve.info.temperatureK);temperatures.push_back(*curve.info.temperatureK);EXPECT_EQ(curve.data.voltage.size(),301);EXPECT_EQ(curve.info.importMetadata.size(),3);}
    std::sort(temperatures.begin(),temperatures.end());
    EXPECT_EQ(temperatures,(std::vector<double>{181,191,201,209,217,227,237,247,257,267,277,286,296,306,321,330}));
}

TEST(JFMImportMetadata, SharedTemperatureClearsTheParsersMissingTemperatureState) {
    using namespace SST;using namespace SST::Prototypes::JFM;
    JFMCharacteristicInfo info;info.sourceRecordKey="0";info.temperatureSource="missing";
    info.qc.hasMissingTemperature=true;info.qc.warnings={"temperature_missing"};
    JFMImportOptions options;options.measurementProfile=sst::plotlab::ImportRecipe{};
    sst::plotlab::MetadataRule rule;rule.id="temperature";rule.field="temperature_K";
    rule.source=sst::plotlab::MetadataSource::HeaderKey;rule.key="temperature";rule.delimiter="";rule.units="K";rule.numeric=true;rule.confirm=true;
    options.measurementProfile->variables.push_back(rule);
    ApplyJFMImportMetadata(info,Path{"sample.dat"},"temperature = 315",options,false);
    EXPECT_EQ(info.temperatureK,315.);EXPECT_FALSE(info.qc.hasMissingTemperature);EXPECT_TRUE(info.qc.warnings.empty());
    EXPECT_TRUE(info.temperatureSource.starts_with("profile_"));EXPECT_EQ(info.metadata.at("temperature_source"),info.temperatureSource);
}
