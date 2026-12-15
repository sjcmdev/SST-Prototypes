#pragma once
#include "Storage/AnalysisData.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <map>
#include <span>

// Typed ports of the former caplab.analysis / admittance / walter Python modules.
// Pure numeric kernels take spans and return plain structs so batch / automatic ranges can reuse them.
namespace SST::Prototypes::CapLab {
struct ASPeak { std::size_t index=0; double frequency_Hz=0,D_F=0; };
struct ASDerivative {
    std::vector<double> raw,processed,derivative;  // raw = dC/dln(f) of C; derivative = dC/dln(f) of smoothed C
    std::vector<ASPeak> peaks;                     // minima of D with 3-point log-frequency refinement
};
// frequency must be strictly increasing and positive. Smoothing method "none" or "Savitzky-Golay".
ASDerivative ComputeASDerivative(std::span<const double> frequency_Hz,std::span<const double> capacitance_F,const AnalysisSmoothing& smoothing);

// Walter apparent-DOS energy/quadrature kernels live in SST-Physics; this is np.gradient on ln(omega) of C/area.
std::vector<double> WalterDerivative(std::span<const double> omega,std::span<const double> capacitancePerArea);

// Python choose_width: exact match, else nearest / linear per policy. Second = diagnostic text or empty.
std::pair<double,std::string> ChooseWidth(std::span<const double> v,std::span<const double> w,double target,const std::string& policy);

// x_d resolution shared by DLCP and Walter (Python resolve_width). dlcpFit: DLCPPolynomial source for DLCP raw widths.
AnalysisWidth ResolveWidth(const AnalysisMeasurementData& m,const AnalysisSettings& options,const AnalysisMeasurementData& xd,
    std::optional<double> epsilon,const AnalysisRecord* dlcpFit,std::optional<double> asBias,AnalysisResult& result);

AnalysisResult AnalyzeAS(const AnalysisMeasurementData&,const AnalysisSettings&,JobContext&);
AnalysisResult AnalyzeArrhenius(const AnalysisSettings&,const std::vector<AnalysisMeasurementData>& pointInputs,JobContext&);
AnalysisResult AnalyzeDLCP(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData& xd,JobContext&);
AnalysisResult AnalyzeWalter(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData& xd,
    const std::vector<AnalysisMeasurementData>& measurements,const std::map<Id,std::vector<AnalysisMeasurementData>>& snapshots,JobContext&);
// Dispatch for AS / Arrhenius / DLCPPolynomial / Walter / WalterSaved including the record fix-ups the app expects.
AnalysisResult AnalyzeSpectroscopy(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData& xd,
    const std::vector<AnalysisMeasurementData>& measurements,const std::vector<AnalysisMeasurementData>& pointInputs,
    const std::map<Id,std::vector<AnalysisMeasurementData>>& snapshots,JobContext&);

namespace SpectroscopySupport {
const std::vector<double>& NamedColumn(const AnalysisMeasurementData&,const std::string& name);  // Python column()
double Positive(std::optional<double> value,const char* name);
const std::vector<Id>& RowIds(const AnalysisMeasurementData&);
std::string TemperatureLabel(const AnalysisMeasurementData&);  // Python str(temperature_K)
AnalysisCurveData Curve(std::string name,std::span<const double> x,std::span<const double> y,bool fit=false);
AnalysisPlotData Plot(std::string name,std::string x,std::string y,std::vector<AnalysisCurveData> curves);
AnalysisNumbers Numbers(std::vector<double> values);
std::optional<double> StandardError(const AnalysisCovariance& covariance,std::span<const double> gradient);
}
AnalysisConstants CapLabKernelConstants(const AnalysisSettings&);
AnalysisMaterial CapLabMaterial(const AnalysisMeasurementData&,const AnalysisSettings&);
}
