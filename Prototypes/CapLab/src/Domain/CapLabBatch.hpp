#pragma once
#include "Domain/CapLabAnalysis.hpp"
#include "Domain/CapLabCV.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include <functional>
#include <memory>
#include <span>

// Ranking 3: the accepted automatic rules (CV Auto range, AS peaks + Gaussian fit) over a measurement series.
// PlanBatch only reads metadata (cheap, no analysis) and shows how the series is grouped and how replicas are handled;
// RunBatch applies the rule to every included item independently (a shared preset is not a shared window index).
// Nothing is averaged, merged or accepted here: results are previews the user accepts per item.
namespace SST::Prototypes::CapLab {
enum class BatchRule { CVAutoRange, ASPeaksGauss };
// Repeated temperatures are separate acquisitions. KeepSeparate keeps all of them, KeepFirst keeps the first, Exclude drops all.
enum class ReplicaPolicy { KeepSeparate, KeepFirst, Exclude };
enum class BatchItemStatus { Pending, Ready, NeedsDecision, Refused, Cancelled };

// Provisional grouping tolerance for "the same temperature" (K); the owner confirms it on real series.
inline constexpr double kBatchReplicaToleranceK=0.01;

// x_d description of a CV record created by the batch without an explicit x_d decision; the width is NOT a measurement.
inline constexpr const char* kBatchWidthPlaceholder="batch: x_d not evaluated (Auto range only); use x_d_fit";

struct BatchSeriesKey {
    Id sample_id=0;
    std::string kind,variant,illumination,treatment,amplitude_definition;
    std::optional<double> bias_V,frequency_Hz;   // CV: frequency separates series; AS: bias does
    bool operator==(const BatchSeriesKey&) const = default;
};
struct BatchPlanItem {
    Id measurement_id=0;
    std::optional<double> temperature_K;
    std::string temperature_note;                // where T comes from / what is missing
    int replica_index=0;                         // 0 = unique T, 1.. = k-th acquisition at a repeated T
    bool included=true;
    std::string note;                            // why excluded / refused
};
struct BatchPlanGroup {
    BatchSeriesKey key;
    std::string label;
    std::vector<BatchPlanItem> items;            // ascending T, ties in measurement order
    int repeated_temperatures=0;
};
struct BatchPlan {
    BatchRule rule=BatchRule::CVAutoRange;
    ReplicaPolicy policy=ReplicaPolicy::KeepSeparate;
    std::vector<BatchPlanGroup> groups;
    std::vector<std::pair<Id,std::string>> unusable;  // measurement ID and reason (wrong kind, missing area, ...)
    std::vector<std::string> warnings;
    std::size_t IncludedCount() const;
};
std::vector<MeasurementMetadata> CollectBatchMetadata(const Project&);
BatchPlan PlanBatch(std::span<const MeasurementMetadata>,BatchRule,ReplicaPolicy);
// Re-applies the replica policy to an existing plan (UI: user changes the policy in the preview).
void ApplyReplicaPolicy(BatchPlan&,ReplicaPolicy);

struct BatchRunSettings {
    AnalysisSettings cv;                         // material, x_d, thresholds (cv_range) shared by all CV items
    AnalysisSettings as;                         // smoothing, peak_detection, gaussian_fit shared by all AS items
    // Provisional (not calibrated): different admissible CV windows moving N by more than this ask for a decision.
    double max_cv_N_spread=0.2;
    Id input_revision=0;
};
struct BatchItemResult {
    Id measurement_id=0;
    std::optional<double> temperature_K;
    int replica_index=0;
    BatchItemStatus status=BatchItemStatus::Pending;
    std::string reason;
    std::shared_ptr<const AnalysisResult> result;   // preview analysis; null when refused
    // Summary shown in the table (CV: N, Vb, window; AS: components, f_t).
    std::optional<double> N_m3,V_int_V,N_spread_relative;  // CV: Vint = fitted intercept (no Vbi model applied)
    std::vector<double> frequency_Hz;
    std::vector<double> ln_frequency_standard_error;
    int components=0;
};
struct BatchRun {
    BatchRule rule=BatchRule::CVAutoRange;
    std::vector<BatchItemResult> items;
    bool cancelled=false;
    int ready=0,needs_decision=0,refused=0;
};
using BatchMeasurementProvider=std::function<AnalysisMeasurementData(Id)>;
// Cancellation keeps the items already finished (run.cancelled = true; the rest are Cancelled).
BatchRun RunBatch(const BatchPlan&,const BatchRunSettings&,const BatchMeasurementProvider&,JobContext&);
const char* BatchStatusName(BatchItemStatus);
}
