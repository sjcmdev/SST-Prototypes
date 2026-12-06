#pragma once

enum class GpuModelType : int
{
    SD0 = 0,
    SDRs,
    SDRsh,
    SDRsRsh,
    SD0Iph,
    SDRsIph,
    SDRshIph,
    SDRsRshIph,
    SDRsRshAlphaRsh2,
    SDRsRshAlphaRsh2Iph,
    Diode4P = SDRsRsh,
    Diode6P = SDRsRshAlphaRsh2
};
enum class JfmObjective : int { LogLegacy, IscShift, SignedSigma };
struct GpuParamLayout
{
    static constexpr int MAX_PARAMS = 8;
    int n_total = 0;
    int n_free = 0;
    int free_to_total[MAX_PARAMS] = {};
    double fixed_values[MAX_PARAMS] = {};
    double min_bounds[MAX_PARAMS] = {};
    double max_bounds[MAX_PARAMS] = {};
    double T = 300.0;
    int dof = 1;
    JfmObjective objective = JfmObjective::LogLegacy;
    double sigma_rel = .01;
    double sigma_abs = 0;
    double shift = 0;
    double switch_k = 3;
    const double* point_sigma = nullptr;
};

enum class JfmRecovery : int { SingleStart = 0, Local2V1 = 1, HybridV1 = 2 };
enum class JfmMinimumStatus : int { Unchecked, Passed, Failed };

struct GpuNmConfig
{
    double alpha = 1.0;
    double gamma = 2.0;
    double rho = 0.5;
    double sigma_shrink = 0.5;
    double degenerate_tol = 1e-12;
    int max_iter = 5000;
    JfmRecovery recovery = JfmRecovery::HybridV1;
    bool check_minimum = true;
    double reduced_chi2_tol = 1.0;
    bool sa_enabled = false;
    double sa_T_initial = 0.0;
    double sa_geometric_rate = 0.99;
};

struct GpuMcResult
{
    static constexpr int MAX_FREE = 8;
    double best_free_params[MAX_FREE] = {};
    double chi2_min = 0.0;
    double reduced_chi2_min = 0.0;
    double ref_reduced_chi2 = 0.0;
    double delta_reduced_chi2 = 0.0;
    int iterations = 0;
    int converged = 0;
    int solver_converged = 0;
    int stop_status = 0;
    int lm_status = -1;
    int lm_fallback = 0;
    int flat_directions = 0;
    int restartCount = 0;
    JfmMinimumStatus minimumStatus = JfmMinimumStatus::Unchecked;
    double objective_chi2 = 0;
    int linear_points = 0;
    int log_points = 0;
    int n_free = 0;
};

struct GpuSimplexStepResult
{
    static constexpr int MAX_FREE = 8;
    static constexpr int MAX_VERTICES = 9;
    double vertices[MAX_VERTICES][MAX_FREE] = {};
    double chi2[MAX_VERTICES] = {};
    int n_free = 0;
    int n_vertices = 0;
    int best_idx = 0;
    int worst_idx = 0;
    int step_type = 0;
    int iteration = 0;
};
