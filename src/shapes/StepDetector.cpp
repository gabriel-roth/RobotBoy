#include "shapes/StepDetector.hpp"
#include <algorithm>
#include <cmath>

namespace shapes {

namespace {
constexpr float kTriggerWindow = 0.003f;  // trigger capture settle window, +-volts
constexpr double kTriggerCapture = 0.005;  // s after the edge

float sanitize(float v) {
	if (!std::isfinite(v))
		return 0.f;
	return v < -10.f ? -10.f : (v > 10.f ? 10.f : v);
}
}  // namespace

float StepDetector::window() const {
	return std::max(0.003f, threshold / 4.f);
}

double StepDetector::settleTime() const {
	switch (slew) {
		case SlewTolerance::Medium:
			return 0.010;
		case SlewTolerance::Long:
			return 0.040;
		default:
			return 0.002;
	}
}

void StepDetector::push(EventLog& log, double t, float v) {
	if (log.count >= kMaxEvents)
		return;
	// Keep times monotonic
	if (log.count > 0 && t < log.times[log.count - 1])
		t = log.times[log.count - 1];
	log.times[log.count] = t;
	log.values[log.count] = v;
	log.count++;
	if (log.count >= kMaxEvents)
		isFull = true;
}

void StepDetector::start(EventLog& log, float input, bool triggerConnected) {
	float x = sanitize(input);
	log.count = 0;
	isFull = false;
	lastInput = x;
	wasHigh = false;
	capturing = false;
	settled = true;
	moveStamped = false;
	moveStart = 0.0;
	winStart = 0.0;
	anchor = x;
	sum = x;
	n = 1;
	prevTick = 0.0;
	lastIndex = 0;
	if (!triggerConnected)
		push(log, 0.0, x);
}

void StepDetector::process(EventLog& log, double t, float input, bool triggerConnected, bool triggerHigh, bool clockTick) {
	float x = sanitize(input);
	lastInput = x;
	if (triggerConnected)
		processTrigger(log, t, x, triggerHigh);
	else
		processChange(log, t, x, clockTick);
}

void StepDetector::stop(EventLog& log) {
	if (capturing) {
		log.values[capIndex] = lastInput;
		capturing = false;
	}
}

void StepDetector::processTrigger(EventLog& log, double t, float x, bool high) {
	bool edge = high && !wasHigh;
	wasHigh = high;

	if (capturing) {
		// A new edge cuts the capture short
		if (edge) {
			log.values[capIndex] = x;
			capturing = false;
		} else {
			if (std::fabs(x - capAnchor) > kTriggerWindow) {
				capAnchor = x;
				capWinStart = t;
			}
			if (t - capWinStart >= settleTime() || t - capEdge >= kTriggerCapture) {
				log.values[capIndex] = x;
				capturing = false;
			}
		}
	}

	if (edge && log.count < kMaxEvents) {
		capIndex = log.count;
		push(log, t, x);
		capturing = true;
		capEdge = t;
		capWinStart = t;
		capAnchor = x;
	}
}

void StepDetector::processChange(EventLog& log, double t, float x, bool clockTick) {
	const float w = window();
	if (settled) {
		float value = log.values[lastIndex];
		if (std::fabs(x - value) > threshold && log.count < kMaxEvents) {
			// Moving: this sample starts both the move and a fresh settle window
			settled = false;
			moveStamped = true;
			moveStart = t;
			winStart = t;
			anchor = x;
			sum = x;
			n = 1;
		} else if (std::fabs(x - anchor) <= w) {
			// Settled stretch: its mean is the step's value
			sum += x;
			n++;
			log.values[lastIndex] = (float)(sum / (double)n);
		}
	} else {
		if (std::fabs(x - anchor) > w) {
			anchor = x;
			winStart = t;
			sum = x;
			n = 1;
		} else {
			sum += x;
			n++;
		}
		if (t - winStart >= settleTime()) {
			float mean = (float)(sum / (double)n);
			if (moveStamped) {
				if (log.count < kMaxEvents) {
					lastIndex = log.count;
					push(log, moveStart, mean);
				}
			} else if (winStart > log.times[lastIndex] && std::fabs(mean - log.values[lastIndex]) > w) {
				// A clock tick logged part of this move before the input settled: the settled value gets its own
				// event. lastIndex only moves when the push lands, so a full log never leaves it out of bounds.
				if (log.count < kMaxEvents) {
					lastIndex = log.count;
					push(log, winStart, mean);
				}
			} else {
				// The stretch already held at the last tick sample, or barely moved from it: that event takes the mean
				log.values[lastIndex] = mean;
			}
			settled = true;
			moveStamped = false;
		}
	}

	if (clockTick) {
		// Only a move that began at or before the previous tick has gone a whole clock step without settling.
		// A younger one is an ordinary step still settling, logged at its start once it settles.
		if (unstepped == Unstepped::SampleOnClock && !settled && moveStart <= prevTick && log.count < kMaxEvents
		    && std::fabs(x - log.values[lastIndex]) > w) {
			lastIndex = log.count;
			push(log, t, x);
			moveStamped = false;
		}
		prevTick = t;
	}
}

}  // namespace shapes
