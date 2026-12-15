#pragma once
// C++ port of python/jfm_arrhenius/fit_arrhenius.py (modes te_ir and te_scr), used by the Arrhenius panel
// for A(T) and 1/A(T). Same Levenberg-Marquardt, same start values, same covariance scaling as the script.
#include "Analysis/JFMArrheniusAnalysis.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace SST::Prototypes::JFM
{
	struct JFMTeFit
	{
		double slope = 0, intercept = 0; // line through the model curve in the plot coordinates
		double e00 = 0, e00Std = 0, chi2 = 0;
		std::optional<double> eStar, eStarStd, tStar, tStarStd; // TE-SCR only
		std::vector<double> fitX, fitY;
	};

	namespace te_detail
	{
		inline constexpr double KB = 1.380649e-23 / 1.602176634e-19; // CODATA 2022, eV/K (python/jfm_constants.py)

		struct Row { double T, x, y, sigma, A, aStd; };
		struct Linear { double b, m, cbb, cbm, cmm, chi2; };

		inline std::optional<std::array<double, 3>> Inv2(double a, double b, double c)
		{
			const double det = a * c - b * b;
			if (std::abs(det) < 1e-300) return std::nullopt;
			return std::array<double, 3>{c / det, -b / det, a / det};
		}

		inline std::optional<Linear> WeightedLinear(const std::vector<double> &x, const std::vector<double> &y, const std::vector<double> &sigma, bool absolute)
		{
			double s = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
			for (std::size_t i = 0; i < x.size(); ++i)
			{
				const double w = 1.0 / (sigma[i] * sigma[i]);
				s += w; sx += w * x[i]; sy += w * y[i]; sxx += w * x[i] * x[i]; sxy += w * x[i] * y[i];
			}
			const auto inv = Inv2(s, sx, sxx);
			if (!inv) return std::nullopt;
			double cbb = (*inv)[0], cbm = (*inv)[1], cmm = (*inv)[2];
			const double b = cbb * sy + cbm * sxy, m = cbm * sy + cmm * sxy;
			double chi2 = 0;
			for (std::size_t i = 0; i < x.size(); ++i) { const double r = (y[i] - (b + m * x[i])) / sigma[i]; chi2 += r * r; }
			if (!absolute && x.size() > 2)
			{
				const double scale = chi2 / static_cast<double>(x.size() - 2);
				cbb *= scale; cbm *= scale; cmm *= scale;
			}
			return Linear{b, m, cbb, cbm, cmm, chi2};
		}

		inline double ZCothZ(double z)
		{
			const double az = std::abs(z);
			if (az < 1e-4) { const double z2 = z * z; return 1.0 + z2 / 3.0 - z2 * z2 / 45.0; }
			if (az > 50.0) return az;
			return z * std::cosh(z) / std::sinh(z);
		}

		inline double DZCothDE00(double e00, double T)
		{
			const double z = e00 / (KB * T), az = std::abs(z);
			double bracket;
			if (az < 1e-4) bracket = 2.0 * z / 3.0 - 4.0 * z * z * z / 45.0;
			else if (az > 50.0) bracket = 1.0;
			else { const double sinh = std::sinh(z); bracket = std::cosh(z) / sinh - z / (sinh * sinh); }
			return bracket / (KB * T);
		}

		struct Evaluation { std::vector<double> residuals; std::vector<std::vector<double>> jacobian; };
		using Model = std::function<Evaluation(const std::vector<double> &)>;
		struct Solution { std::vector<double> theta; std::vector<std::vector<double>> cov; double chi2; };

		inline double SumSquares(const std::vector<double> &r) { double s = 0; for (double v : r) s += v * v; return s; }

		inline std::optional<std::vector<double>> SolveNormal(const std::vector<std::vector<double>> &jtj, const std::vector<double> &jtr)
		{
			if (jtr.size() == 1)
			{
				if (std::abs(jtj[0][0]) < 1e-300) return std::nullopt;
				return std::vector<double>{-jtr[0] / jtj[0][0]};
			}
			const auto inv = Inv2(jtj[0][0], jtj[0][1], jtj[1][1]);
			if (!inv) return std::nullopt;
			const auto &[ia, ib, ic] = *inv;
			return std::vector<double>{-(ia * jtr[0] + ib * jtr[1]), -(ib * jtr[0] + ic * jtr[1])};
		}

		inline std::optional<Solution> LevenbergMarquardt(std::vector<double> theta, const Model &model, bool absolute, int maxIter = 80)
		{
			double damping = 1e-3;
			std::optional<std::pair<double, std::vector<double>>> best;
			const std::size_t p = theta.size();
			for (int iter = 0; iter < maxIter; ++iter)
			{
				const auto [residuals, jacobian] = model(theta);
				const double chi2 = SumSquares(residuals);
				if (!best || chi2 < best->first) best = {chi2, theta};
				std::vector<std::vector<double>> jtj(p, std::vector<double>(p, 0.0));
				std::vector<double> jtr(p, 0.0);
				for (std::size_t k = 0; k < residuals.size(); ++k)
					for (std::size_t i = 0; i < p; ++i)
					{
						jtr[i] += jacobian[k][i] * residuals[k];
						for (std::size_t j = i; j < p; ++j) jtj[i][j] += jacobian[k][i] * jacobian[k][j];
					}
				for (std::size_t i = 0; i < p; ++i) jtj[i][i] *= 1.0 + damping;
				if (p == 2) jtj[1][0] = jtj[0][1];
				const auto delta = SolveNormal(jtj, jtr);
				if (!delta) break;
				std::vector<double> candidate(p);
				for (std::size_t i = 0; i < p; ++i) candidate[i] = theta[i] + (*delta)[i];
				if (SumSquares(model(candidate).residuals) < chi2)
				{
					theta = candidate;
					damping = std::max(damping * 0.25, 1e-12);
					double largest = 0;
					for (double d : *delta) largest = std::max(largest, std::abs(d));
					if (largest < 1e-10) break;
				}
				else damping = std::min(damping * 10.0, 1e12);
			}
			if (!best) return std::nullopt;
			theta = best->second;
			const auto [residuals, jacobian] = model(theta);
			const double chi2 = SumSquares(residuals);
			std::vector<std::vector<double>> jtj(p, std::vector<double>(p, 0.0));
			for (const auto &row : jacobian)
				for (std::size_t i = 0; i < p; ++i)
					for (std::size_t j = i; j < p; ++j) jtj[i][j] += row[i] * row[j];
			std::vector<std::vector<double>> cov;
			if (p == 1) cov = {{std::abs(jtj[0][0]) > 1e-300 ? 1.0 / jtj[0][0] : 0.0}};
			else if (const auto inv = Inv2(jtj[0][0], jtj[0][1], jtj[1][1])) cov = {{(*inv)[0], (*inv)[1]}, {(*inv)[1], (*inv)[2]}};
			else cov = {{0.0, 0.0}, {0.0, 0.0}};
			if (!absolute && residuals.size() > p)
			{
				const double scale = chi2 / static_cast<double>(residuals.size() - p);
				for (auto &row : cov) for (double &v : row) v *= scale;
			}
			return Solution{theta, cov, chi2};
		}

		inline std::pair<double, bool> SafeSigma(double v) { return std::isfinite(v) && v > 0.0 ? std::pair{v, true} : std::pair{1.0, false}; }

		inline std::vector<Row> Usable(const std::vector<JFMArrheniusPoint> &points)
		{
			std::vector<Row> rows;
			for (const auto &p : points)
			{
				const Row row{p.temperatureK, p.x, p.y, p.uncertainty.value_or(0.0), p.a.value_or(0.0), p.aStd.value_or(0.0)};
				if (row.T > 0 && row.A > 0) rows.push_back(row);
			}
			return rows;
		}

		inline void LineThroughModel(JFMTeFit &fit)
		{
			const std::vector<double> unit(fit.fitX.size(), 1.0);
			if (const auto lin = WeightedLinear(fit.fitX, fit.fitY, unit, false)) { fit.slope = lin->m; fit.intercept = lin->b; }
		}
	}

	// quantity must be A or InvA. Returns nullopt when the script would have written ok=0.
	inline std::optional<JFMTeFit> FitJFMArrheniusTeIr(const std::vector<JFMArrheniusPoint> &points, JFMArrheniusQuantity quantity)
	{
		using namespace te_detail;
		const auto rows = Usable(points);
		if (rows.size() < 2) return std::nullopt;
		std::vector<double> sigma, estimates;
		bool absolute = true;
		for (const auto &row : rows)
		{
			const auto [s, ok] = SafeSigma(row.aStd > 0 ? row.aStd : row.sigma);
			sigma.push_back(s);
			absolute = absolute && ok;
			estimates.push_back(KB * row.T * std::sqrt(std::max(3.0 * (row.A - 1.0), 1e-10)));
		}
		std::sort(estimates.begin(), estimates.end());
		const double start = std::max(1e-6, estimates[estimates.size() / 2]);
		const Model model = [&](const std::vector<double> &theta) {
			const double e00 = std::exp(theta[0]);
			Evaluation out;
			for (std::size_t i = 0; i < rows.size(); ++i)
			{
				const double value = ZCothZ(e00 / (KB * rows[i].T));
				const double derivative = DZCothDE00(e00, rows[i].T) * e00;
				out.residuals.push_back((rows[i].A - value) / sigma[i]);
				out.jacobian.push_back({-derivative / sigma[i]});
			}
			return out;
		};
		const auto solved = LevenbergMarquardt({std::log(start)}, model, absolute);
		if (!solved) return std::nullopt;
		JFMTeFit fit;
		fit.e00 = std::exp(solved->theta[0]);
		fit.e00Std = std::abs(fit.e00) * std::sqrt(std::max(solved->cov[0][0], 0.0));
		fit.chi2 = solved->chi2;
		for (const auto &row : rows)
		{
			const double a = ZCothZ(fit.e00 / (KB * row.T));
			fit.fitX.push_back(row.x);
			fit.fitY.push_back(quantity == JFMArrheniusQuantity::InvA ? 1.0 / a : a);
		}
		LineThroughModel(fit);
		return fit;
	}

	inline std::optional<JFMTeFit> FitJFMArrheniusTeScr(const std::vector<JFMArrheniusPoint> &points, JFMArrheniusQuantity quantity)
	{
		using namespace te_detail;
		const auto rows = Usable(points);
		if (rows.size() < 3) return std::nullopt;
		std::vector<double> g, sigma;
		bool absolute = true;
		double s11 = 0, s12 = 0, s22 = 0, t1 = 0, t2 = 0;
		for (const auto &row : rows)
		{
			g.push_back(1.0 / row.A);
			const auto [s, ok] = SafeSigma(row.aStd > 0 ? row.aStd / (row.A * row.A) : row.sigma);
			sigma.push_back(s);
			absolute = absolute && ok;
		}
		for (const auto &row : rows)
		{
			const double a = 1.0 / (row.T * row.T), b = row.T, y = 2.0 / row.A - 1.0;
			s11 += a * a; s12 += a * b; s22 += b * b; t1 += a * y; t2 += b * y;
		}
		const auto inv = Inv2(s11, s12, s22);
		const double beta1 = inv ? (*inv)[0] * t1 + (*inv)[1] * t2 : -1e-10;
		const double beta2 = inv ? (*inv)[1] * t1 + (*inv)[2] * t2 : 1e-3;
		const double e00Start = std::max(KB * std::sqrt(std::max(-3.0 * beta1, 1e-8)), 1e-8);
		const double eStarStart = std::max(beta2 > 0 ? KB / beta2 : 0.05, 1e-8);
		const auto values = [](double e00, double estar, const Row &row) {
			const double kbt = KB * row.T;
			return std::array<double, 3>{0.5 * (1.0 - e00 * e00 / (3.0 * kbt * kbt) + kbt / estar),
				-e00 / (3.0 * kbt * kbt), -kbt / (2.0 * estar * estar)};
		};
		const Model model = [&](const std::vector<double> &theta) {
			const double e00 = std::exp(theta[0]), estar = std::exp(theta[1]);
			Evaluation out;
			for (std::size_t i = 0; i < rows.size(); ++i)
			{
				const auto [m, dE00, dEstar] = values(e00, estar, rows[i]);
				out.residuals.push_back((g[i] - m) / sigma[i]);
				out.jacobian.push_back({-(dE00 * e00) / sigma[i], -(dEstar * estar) / sigma[i]});
			}
			return out;
		};
		const auto solved = LevenbergMarquardt({std::log(e00Start), std::log(eStarStart)}, model, absolute);
		if (!solved) return std::nullopt;
		JFMTeFit fit;
		fit.e00 = std::exp(solved->theta[0]);
		const double estar = std::exp(solved->theta[1]);
		fit.e00Std = std::abs(fit.e00) * std::sqrt(std::max(solved->cov[0][0], 0.0));
		const double estarStd = std::abs(estar) * std::sqrt(std::max(solved->cov[1][1], 0.0));
		fit.eStar = estar; fit.eStarStd = estarStd; fit.tStar = estar / KB; fit.tStarStd = estarStd / KB;
		fit.chi2 = solved->chi2;
		for (const auto &row : rows)
		{
			const double m = values(fit.e00, estar, row)[0];
			fit.fitX.push_back(row.x);
			fit.fitY.push_back(quantity == JFMArrheniusQuantity::A ? 1.0 / m : m);
		}
		LineThroughModel(fit);
		return fit;
	}
}
