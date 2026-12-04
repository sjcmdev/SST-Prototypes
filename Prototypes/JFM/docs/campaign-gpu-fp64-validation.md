# Campaign GPU FP64 matching validation

Record: `jfmgpu1b/HZB16-N25000-RNGv2/sha256:b021e89676af206fcd8a610171acdd0fb3f7e1ad533db00f9a1d3dce2978ce45`.

2026-12-04, MSVC Release /fp:strict, CUDA FP64 --fmad=false, RTX 4060; CPU24 reference. All 64 paired product campaign cells passed: 16 HZB curated curves (14 SD-RsRsh-alpha-Rsh2, 2 SD-RsRsh), noise 0.5/1/3/5 %, N25000, seed20261204, RNGv2. Fresh prefit -> point fit2500 -> MC1500, perturbation5 %, auto objective and standard floor. Every parameter passed delta median <=0.1 CPU sample sd and two-sided KS p>=0.01 for finite and accepted populations; sample IDs/RNG and accepted/finite masks matched. This is backend matching, without a closure or uncertainty calibration claim.

CPU remains the default. GPU is selectable for LM and these two model families; other models (including 7p), NM and FP32 remain unavailable in campaigns. The existing frozen input metadata `jfm_campaign_gpu_fp64_validation` carries the record into each Run manifest. Unavailable CUDA and CPU fallback are rejected. Numerical solver code, C2 chunk/storage and project schema are unchanged.

Evidence: `tools/agents/runs/jfmgpu1b/validation-record.json`, `matching-results.json`, `matching-parameters.csv`, `jfmgpu1b-report.md`. The SHA256 above identifies the validation record; each record includes binary/input/result hashes, conditions and per-cell counts/times. The tested envelope is evidence for matching, not a guarantee of inference quality for arbitrary data/settings.
