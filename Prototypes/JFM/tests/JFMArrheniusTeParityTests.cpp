#include <gtest/gtest.h>
#include "Analysis/JFMArrheniusTeFit.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

// C++ TE-IR / TE-SCR fits against python/jfm_arrhenius/fit_arrhenius.py (fixtures/arrhenius-te/gen_golden.py).
namespace SST::Prototypes::JFM {
TEST(JFMArrheniusTeParity, MatchesPythonScriptOnEveryPanelOutput) {
    std::ifstream in(std::filesystem::path(__FILE__).parent_path() / "fixtures" / "arrhenius-te" / "golden.json", std::ios::binary);
    const auto cases = nlohmann::json::parse(in);
    double worst = 0;
    std::size_t ok = 0;
    const auto check = [&](const char *what, double actual, double expected) {
        const double error = std::abs(actual - expected) / std::max(std::abs(expected), 1e-300);
        worst = std::max(worst, std::abs(expected) < 1e-300 && std::abs(actual) < 1e-300 ? 0.0 : error);
        EXPECT_LE(error, 1e-9) << what << " actual=" << actual << " expected=" << expected;
    };
    for (const auto &item : cases) {
        SCOPED_TRACE(item.at("id").get<std::string>());
        std::vector<JFMArrheniusPoint> points;
        for (const auto &r : item.at("rows")) {
            JFMArrheniusPoint p;
            p.temperatureK = r[0]; p.x = r[1]; p.y = r[2]; p.uncertainty = r[3].get<double>();
            p.a = r[4].get<double>(); p.aStd = r[5].get<double>(); p.i0 = r[6].get<double>(); p.i0Std = r[7].get<double>();
            points.push_back(p);
        }
        const auto quantity = item.at("quantity") == "A" ? JFMArrheniusQuantity::A : JFMArrheniusQuantity::InvA;
        const auto fit = item.at("mode") == "te_ir" ? FitJFMArrheniusTeIr(points, quantity) : FitJFMArrheniusTeScr(points, quantity);
        const auto &want = item.at("expected");
        ASSERT_EQ(fit.has_value(), want.at("ok").get<bool>());
        if (!fit) continue;
        ++ok;
        check("slope", fit->slope, want.at("slope")); check("intercept", fit->intercept, want.at("intercept"));
        check("E_00", fit->e00, want.at("E_00")); check("E_00_std", fit->e00Std, want.at("E_00_std")); check("chi2", fit->chi2, want.at("chi2"));
        ASSERT_EQ(fit->eStar.has_value(), want.contains("E_star"));
        if (fit->eStar) {
            check("E_star", *fit->eStar, want.at("E_star")); check("E_star_std", *fit->eStarStd, want.at("E_star_std"));
            check("T_star", *fit->tStar, want.at("T_star")); check("T_star_std", *fit->tStarStd, want.at("T_star_std"));
        }
        ASSERT_EQ(fit->fitX.size(), want.at("fit_x").size());
        ASSERT_EQ(fit->fitY.size(), want.at("fit_y").size());
        for (std::size_t i = 0; i < fit->fitX.size(); ++i) { check("fit_x", fit->fitX[i], want.at("fit_x")[i]); check("fit_y", fit->fitY[i], want.at("fit_y")[i]); }
    }
    EXPECT_EQ(ok, 30u);
    std::cout << "[arrhenius-te parity] cases=" << cases.size() << " ok=" << ok << " worst relative difference=" << worst << "\n";
}
}
