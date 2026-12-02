#pragma once
#include "../shared/dsp_utils.hpp"
#include <cmath>

namespace mf20 {

/** First-order antiderivative anti-aliased form of robotboy::outputSaturate
    (identity within +/-8 V, rational-tanh knee to +/-11.7 V). Output is the
    divided difference of the antiderivative F, so it carries a half-sample
    delay. F is even; with w = 3.7 and x = (|v| - 8) / w:
      |v| <= 8     F = v^2/2
      x <= 3       F = 32 + 8(|v|-8) + w^2 G(x),  G = x^2/18 + 4/3 ln(1 + x^2/3)
      x > 3        F = 32 + 8(|v|-8) + w^2 (G(3) + x - 3)
    (the knee rational x(27+x^2)/(27+9x^2) = x/9 + 8x/(3(x^2+3))). */
struct AdaaSaturate {
	static constexpr double kKnee = 8.0, kW = 11.7 - 8.0;
	float xPrev = 0.f;
	double fPrev = 0.0;  // F(xPrev), cached

	void reset() { xPrev = 0.f; fPrev = 0.0; }

	static double antiderivative(double v) {
		double a = std::fabs(v);
		if (a <= kKnee) return 0.5 * v * v;
		double x = (a - kKnee) / kW;
		double g;
		if (x <= 3.0) g = x * x / 18.0 + (4.0 / 3.0) * std::log1p(x * x / 3.0);
		else g = 0.5 + (4.0 / 3.0) * std::log(4.0) + (x - 3.0);
		return 32.0 + kKnee * (a - kKnee) + kW * kW * g;
	}

	float process(float v) {
		float p = xPrev;
		double fp = fPrev;
		double fv = antiderivative(v);
		xPrev = v;
		fPrev = fv;
		if (std::fabs(v) <= 8.f && std::fabs(p) <= 8.f) return 0.5f * (v + p);
		double d = (double)v - (double)p;
		if (std::fabs(d) < 1e-4) return robotboy::outputSaturate(0.5f * (v + p));
		return (float)((fv - fp) / d);
	}
};

} // namespace mf20
