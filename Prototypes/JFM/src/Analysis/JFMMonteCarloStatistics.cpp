#include "Core/dspch.hpp"

#include "Analysis/JFMMonteCarloStatistics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace SST::Prototypes::JFM
{
    const char* JFMMinimumStatusName(JFMMinimumStatus status) noexcept {
        switch(status) {
        case JFMMinimumStatus::Passed:return "passed";
        case JFMMinimumStatus::Failed:return "failed";
        default:return "unchecked";
        }
    }
    const char* JFMUncertaintyQualityName(JFMUncertaintyQuality quality) noexcept {
        switch (quality) {
        case JFMUncertaintyQuality::Ok: return "ok";
        case JFMUncertaintyQuality::Boundary: return "boundary";
        case JFMUncertaintyQuality::Multimodal: return "multimodal";
        default: return "weak";
        }
    }

    std::vector<JFMParameterUncertainty> CalculateJFMUncertainty(const JFMMonteCarloResult& result) {
        std::vector<JFMParameterUncertainty> summaries(result.parameterNames.size());
        const bool boundsKnown = result.parameterLowerBounds.size()==summaries.size()
            && result.parameterUpperBounds.size()==summaries.size() && result.parameterFree.size()==summaries.size();
        for (std::size_t j=0;j<summaries.size();++j) {
            auto& s=summaries[j]; s.sampleCount=result.samples.size();
            s.minimumStatus=result.pointMinimumStatus;
            s.intervalUnavailableReason=result.pointMinimumStatus==JFMMinimumStatus::Failed ? "point_minimum_check_failed" :
                result.pointMinimumStatus==JFMMinimumStatus::Unchecked ? "point_minimum_unchecked" :
                !result.estimatorParity ? "legacy_mc_estimator" : !result.confidenceAvailable ? "zero_noise_variance" : "incomplete_draws";
            s.conductance=result.parameterNames[j]=="Rsh" || result.parameterNames[j]=="Rsh2";
            s.profileLikelihood=j<result.determinability.size() && (result.determinability[j].nuisanceBoundary || (result.determinability[j].profileInterval68.has_value() && result.determinability[j].profileInterval95.has_value()));
            // A parameter coupled to an unidentified shunt moves along the shunt's flat valley: its draws form a mixed cloud, not an sd.
            bool coupledToUnidentified=false;
            if(j<result.determinability.size())
                for(const auto& partner:result.determinability[j].couplingPartners) {
                    const auto k=static_cast<std::size_t>(std::find(result.parameterNames.begin(),result.parameterNames.end(),partner)-result.parameterNames.begin());
                    coupledToUnidentified|=k<result.determinability.size() && JFMIsNotIdentifiable(result.determinability[k]);
                }
            const bool report=!coupledToUnidentified && (j>=result.determinability.size() || (!result.determinability[j].fixed && result.determinability[j].classification==JFMParameterClass::Determined));
            std::vector<double> values;if(report)values.reserve(s.sampleCount);
            s.mean=s.standardDeviation=std::numeric_limits<double>::quiet_NaN();
            s.quantiles.fill(std::numeric_limits<double>::quiet_NaN());
            for (const auto& draw:result.samples) {
                s.nonStationaryCount+=!draw.solverConverged;
                if (!draw.converged || j>=draw.parameters.size() || !std::isfinite(draw.parameters[j])) continue;
                const double value=draw.parameters[j];
                if (s.conductance && !(value>0.0)) continue;
                if (boundsKnown && result.parameterFree[j]) {
                    s.lowerBoundCount+=value<=result.parameterLowerBounds[j]+std::abs(result.parameterLowerBounds[j])*1e-12;
                    s.upperBoundCount+=value>=result.parameterUpperBounds[j]-std::abs(result.parameterUpperBounds[j])*1e-12;
                }
                ++s.finiteCount;
                if(report)values.push_back(s.conductance ? 1.0/value : value);
            }
            if(!report) {
                if(result.pointMinimumStatus==JFMMinimumStatus::Passed && result.estimatorParity && result.confidenceAvailable && s.finiteCount==s.sampleCount)
                    s.intervalUnavailableReason=result.determinability[j].reason;
                if(coupledToUnidentified)s.intervalUnavailableReason="coupled_shunt_not_identifiable; see one-sided profile bound";
                continue;
            }
            // An incomplete draw set has no full-population moments; never shrink its denominator.
            if (values.empty() || s.finiteCount!=s.sampleCount) continue;
            // Welford keeps tiny currents and large resistances in their own physical scale.
            double mean=0.0, m2=0.0; std::size_t n=0;
            for (double value:values) { const double delta=value-mean;mean+=delta/++n;m2+=delta*(value-mean); }
            s.mean=mean;
            if(n>1)s.standardDeviation=std::sqrt(std::max(0.0,m2/(n-1)));
            std::sort(values.begin(),values.end());
            const auto quantile=[&](double p) {
                const double index=p*(n-1);const auto lo=static_cast<std::size_t>(index);
                return values[lo]+(values[std::min(lo+1,n-1)]-values[lo])*(index-lo);
            };
            constexpr double probabilities[]={.025,.16,.5,.84,.975};
            for(int q=0;q<5;++q)s.quantiles[q]=quantile(probabilities[q]);
            if(result.pointMinimumStatus==JFMMinimumStatus::Passed && result.estimatorParity && result.confidenceAvailable && n>=3 && j<result.determinability.size()) {
                const bool checked=std::all_of(result.samples.begin(),result.samples.end(),[](const auto& draw){return draw.minimumStatus==JFMMinimumStatus::Passed;});
                if(checked) {
                    const auto& diagnostic=result.determinability[j];
                    // Boundary-coupled parameters never fall back to MC percentiles (inconsistent there, pilot4); others use MC only without LR sets.
                    s.profileLikelihood=diagnostic.nuisanceBoundary || (diagnostic.profileInterval68.has_value() && diagnostic.profileInterval95.has_value());
                    s.interval68=s.profileLikelihood?diagnostic.profileInterval68:std::optional{std::array<double,2>{s.quantiles[1],s.quantiles[3]}};
                    s.interval95=s.profileLikelihood?diagnostic.profileInterval95:std::optional{std::array<double,2>{s.quantiles[0],s.quantiles[4]}};
                    s.intervalUnavailableReason.clear();
                    if(!s.interval68 || !s.interval95)s.intervalUnavailableReason="nuisance_profile_unavailable";
                } else s.intervalUnavailableReason="mc_minimum_check_failed_or_unchecked";
            }
            if(j>=result.determinability.size() && result.pointMinimumStatus==JFMMinimumStatus::Passed && result.estimatorParity && result.confidenceAvailable)
                s.intervalUnavailableReason="parameter_determinability_unavailable; refit";
            const bool boundary=s.lowerBoundCount || s.upperBoundCount;
            const bool weak=!boundsKnown || !result.confidenceAvailable || n<3 || n!=s.sampleCount || s.nonStationaryCount
                || (s.conductance && s.standardDeviation>=s.mean);
            s.quality=weak ? JFMUncertaintyQuality::Weak : boundary ? JFMUncertaintyQuality::Boundary : JFMUncertaintyQuality::Ok;
            // shortcut: separated clusters only; use a validated modality test if overlapping modes must be classified.
            if(!weak && (!boundsKnown || result.parameterFree[j]) && n>=20) {
                auto coordinates=values;
                if(result.parameterNames[j]=="I0" || result.parameterNames[j]=="Rs")
                    for(auto& value:coordinates)value=std::log(std::max(value,1e-300));
                std::vector<double> gaps;gaps.reserve(n-1);
                for(std::size_t i=1;i<n;++i)gaps.push_back(coordinates[i]-coordinates[i-1]);
                auto sortedGaps=gaps;std::sort(sortedGaps.begin(),sortedGaps.end());
                const auto group=std::max<std::size_t>(3,n/20);
                const double span=coordinates[n-1-group]-coordinates[group];
                for(std::size_t i=group-1;i<n-group;++i)
                    if(gaps[i]>0.25*span && gaps[i]>8*sortedGaps[sortedGaps.size()/2])s.quality=JFMUncertaintyQuality::Multimodal;
            }
            if(s.conductance && (boundary || s.quality!=JFMUncertaintyQuality::Ok) && s.quantiles[4]>0)
                s.resistanceLowerLimit=1.0/s.quantiles[4];
        }
        return summaries;
    }

	namespace
	{
        constexpr std::array<std::array<double, 7>, 3> DeltaChiSquaredThresholds = {{
            {1.00, 2.30, 3.53, 4.72, 5.89, 7.04, 8.1762},
            {4.00, 6.17, 8.02, 9.70, 11.3, 12.8, 14.3371},
            {9.00, 11.8, 14.2, 16.3, 18.2, 20.1, 21.8466},
        }};
	}

	std::uint8_t ClassifyJFMDeltaChiSquared(double deltaChiSquared, int freeParameterCount) noexcept
	{
		if (!(deltaChiSquared >= 0.0) || !std::isfinite(deltaChiSquared))
			return 3;
		const int column = std::clamp(freeParameterCount, 1, 7) - 1;
		if (deltaChiSquared <= DeltaChiSquaredThresholds[0][column])
			return 0;
		if (deltaChiSquared <= DeltaChiSquaredThresholds[1][column])
			return 1;
		if (deltaChiSquared <= DeltaChiSquaredThresholds[2][column])
			return 2;
		return 3;
	}

	std::optional<JFMMonteCarloScatterStatistics> CalculateJFMMonteCarloScatterStatistics(
		const JFMMonteCarloResult &result,
		int xParameter,
		int yParameter)
	{
		if (xParameter < 0 || yParameter < 0 || xParameter == yParameter
			|| xParameter >= static_cast<int>(result.parameterNames.size())
			|| yParameter >= static_cast<int>(result.parameterNames.size()))
			return std::nullopt;

		JFMMonteCarloScatterStatistics statistics;
		statistics.points.reserve(result.samples.size());
		for (const JFMMonteCarloSample &sample : result.samples)
		{
			if (!sample.converged
				|| xParameter >= static_cast<int>(sample.parameters.size())
				|| yParameter >= static_cast<int>(sample.parameters.size()))
				continue;
			const double x = sample.parameters[xParameter];
			const double y = sample.parameters[yParameter];
			if (!std::isfinite(x) || !std::isfinite(y))
				continue;
			statistics.points.push_back({x, y, 0.0, sample.chiSquared, result.confidenceAvailable ? ClassifyJFMDeltaChiSquared(sample.chiSquared, result.freeParameterCount) : std::uint8_t{4}});
			statistics.meanX += x;
			statistics.meanY += y;
		}
		if (statistics.points.size() < 3)
			return std::nullopt;

		const double count = static_cast<double>(statistics.points.size());
		statistics.meanX /= count;
		statistics.meanY /= count;
		for (const JFMMonteCarloScatterPoint &point : statistics.points)
		{
			const double dx = point.x - statistics.meanX;
			const double dy = point.y - statistics.meanY;
			statistics.covarianceXX += dx * dx;
			statistics.covarianceXY += dx * dy;
			statistics.covarianceYY += dy * dy;
		}
		const double denominator = count - 1.0;
		statistics.covarianceXX /= denominator;
		statistics.covarianceXY /= denominator;
		statistics.covarianceYY /= denominator;

		const double trace = statistics.covarianceXX + statistics.covarianceYY;
		const double root = std::sqrt(std::max(0.0,
			(statistics.covarianceXX - statistics.covarianceYY) * (statistics.covarianceXX - statistics.covarianceYY)
			+ 4.0 * statistics.covarianceXY * statistics.covarianceXY));
		statistics.eigenvalueMajor = std::max(0.0, 0.5 * (trace + root));
		statistics.eigenvalueMinor = statistics.eigenvalueMajor > 0.0
            ? std::max(0.0, (statistics.covarianceXX * statistics.covarianceYY - statistics.covarianceXY * statistics.covarianceXY) / statistics.eigenvalueMajor) : 0.0;
		statistics.eigenvectorAngle = 0.5 * std::atan2(2.0 * statistics.covarianceXY,
			statistics.covarianceXX - statistics.covarianceYY);

        const double sx = std::sqrt(statistics.covarianceXX);
        const double sy = std::sqrt(statistics.covarianceYY);
        const double correlation = sx > 0.0 && sy > 0.0
            ? std::clamp(statistics.covarianceXY / sx / sy, -1.0, 1.0) : 0.0;
        for (JFMMonteCarloScatterPoint &point : statistics.points)
        {
            const double x = sx > 0.0 ? (point.x - statistics.meanX) / sx : 0.0;
            const double y = sy > 0.0 ? (point.y - statistics.meanY) / sy : 0.0;
            // Pseudoinverse in standardized axes excludes constant and collinear dimensions.
            const double plus = 1.0 + correlation, minus = 1.0 - correlation;
            point.mahalanobisSquared = (plus > 1e-12 ? (x + y) * (x + y) / (2.0 * plus) : 0.0)
                + (minus > 1e-12 ? (x - y) * (x - y) / (2.0 * minus) : 0.0);
        }
		return statistics;
	}
} // namespace SST::Prototypes::JFM
