/**
 * test_mf20.cpp — Test suite for MF20Filter.hpp (run by tests/run.sh)
 *
 * All expected values are derived from the filter's transfer function;
 * references in comments point to the source papers:
 *   [H] Huovilainen (2010) MSc thesis
 *   [S] Stinchcombe (2006) MS10/MS20 filter study
 */

#include "../../src/mf20/MF20Filter.hpp"
#include "../../src/mf20/engine.hpp"
#include <cmath>
#include <cstdio>
#include <cassert>
#include <cfloat>
#include <vector>
#include <algorithm>

using mf20::resTaper;
using mf20::VoiceEngine;
using mf20::Revision;
using mf20::revisionToJson;
using mf20::revisionFromJson;
using mf20::revisionFromJsonOptional;
using mf20::limitFromJsonOptional;
using mf20::kDefaultRevision;
using mf20::kDefaultLimit;
using mf20::revisionToMenuIndex;
using mf20::revisionFromMenuIndex;
using mf20::classicMode;
using mf20::isSoftRevision;
using mf20::EnginePool;
using mf20::Quality;

// The tests drive the filter as a standalone filter, in Hz at its own sample
// rate and with Drive as a gain; the module precomputes g and the drive
// character instead.
struct MF20Filter : mf20::MF20Filter {
    float sampleRate = 44100.f;
    void setSampleRate(float fs) { sampleRate = fs; }
    Out process(float in, float cutoffHz, float res) {
        return processG(in, cutoffToG(cutoffHz, sampleRate), res);
    }
    void setDriveCharacter(float drive) {
        mf20::MF20Filter::setDriveCharacter(1.f / std::sqrt(drive), std::sqrt(drive));
    }
};

// Hz-domain step for a filter living inside an engine.
static mf20::MF20Filter::Out processHz(mf20::MF20Filter& f, float in, float cutoffHz,
                                       float res, float fs = 44100.f) {
    return f.processG(in, mf20::MF20Filter::cutoffToG(cutoffHz, fs), res);
}

// ── Test harness ─────────────────────────────────────────────────────────────

static int sPassed = 0, sFailed = 0;

static void report(bool ok, const char* name, const char* detail = nullptr) {
    if (ok) {
        printf("  PASS  %s\n", name);
        ++sPassed;
    } else {
        printf("  FAIL  %s", name);
        if (detail) printf("  (%s)", detail);
        printf("\n");
        ++sFailed;
    }
}

// Check float within a relative tolerance.
static bool near(float actual, float expected, float tol = 0.05f) {
    if (expected == 0.f) return std::fabs(actual) < tol;
    return std::fabs(actual - expected) / std::fabs(expected) < tol;
}

// ── Signal utilities ─────────────────────────────────────────────────────────

// Compute RMS of a run of samples.
static float rmsRun(const float* buf, int n) {
    double acc = 0.0;
    for (int i = 0; i < n; i++) acc += (double)buf[i] * buf[i];
    return (float)std::sqrt(acc / n);
}

// Check any sample in buf[0..n) is NaN or Inf.
static bool anyNonFinite(const float* buf, int n) {
    for (int i = 0; i < n; i++)
        if (!std::isfinite(buf[i])) return true;
    return false;
}

/**
 * Feed a sine wave through the filter and return the RMS of the LP and HP
 * outputs over the measurement window (after a settling period).
 *
 * Returned amplitudes relate to the input amplitude by |H(jω)|:
 *   rms_out / rms_in  ≈  |H(jω)| × (1/√2) / (1/√2) = |H(jω)|
 * (the √2 factors cancel when comparing RMS of two sine waves at the same
 *  amplitude, so we can compare rms_out directly to |H| × amp/√2.)
 */
struct SineResult { float lpRMS, bpRMS, hpRMS; };

static SineResult runSine(MF20Filter& f,
                           float freqHz, float amp,
                           float cutoffHz, float res,
                           float sampleRate,
                           int settleSamples,
                           int measureSamples) {
    f.reset();
    const float phaseInc = 2.f * 3.14159265f * freqHz / sampleRate;
    double accLp = 0.0, accBp = 0.0, accHp = 0.0;
    for (int i = 0; i < settleSamples + measureSamples; i++) {
        float in = amp * std::sin(phaseInc * (float)i);
        auto [lp, bp, hp] = f.process(in, cutoffHz, res);
        if (i >= settleSamples) {
            accLp += (double)lp * lp;
            accBp += (double)bp * bp;
            accHp += (double)hp * hp;
        }
    }
    return {
        (float)std::sqrt(accLp / measureSamples),
        (float)std::sqrt(accBp / measureSamples),
        (float)std::sqrt(accHp / measureSamples)
    };
}

// ── Tests ─────────────────────────────────────────────────────────────────────

// 1. Zero input → zero output
//    With state initialised to 0 and input = 0, all outputs must be exactly 0.
//    Verifies no spontaneous energy / DC drift at idle.
static void test_zero_io() {
    printf("\n1. Zero input → zero output\n");
    MF20Filter f;
    bool allOk = true;
    for (float res : {0.f, 0.5f, 1.f}) {
        for (float fc : {200.f, 1000.f, 8000.f}) {
            f.setSampleRate(44100.f);
            f.reset();
            bool ok = true;
            for (int i = 0; i < 1000; i++) {
                auto [lp, bp, hp] = f.process(0.f, fc, res);
                if (lp != 0.f || bp != 0.f || hp != 0.f) { ok = false; break; }
            }
            allOk = allOk && ok;
        }
    }
    report(allOk, "zero input → zero LP and HP for all (fc, res) combos");
}

// 2. reset() clears all state
//    Drive the filter to a non-zero state (impulse + resonance), reset it,
//    then verify the very next output with zero input is exactly zero.
static void test_reset() {
    printf("\n2. reset() clears state\n");
    MF20Filter f;
    f.setSampleRate(44100.f);

    // Kick the filter so it has non-zero internal state.
    for (int i = 0; i < 200; i++)
        f.process(i == 0 ? 1.f : 0.f, 1000.f, 0.9f);

    f.reset();

    // After reset, zero input → zero output immediately.
    auto [lp, bp, hp] = f.process(0.f, 1000.f, 0.f);
    report(lp == 0.f && bp == 0.f && hp == 0.f, "output is exactly 0 immediately after reset()");
}

// 3. DC passthrough (LP, res = 0)
//    At res=0 there is no feedback, so the LP output at DC must equal the input.
//    The HP must converge to 0 (DC is fully blocked by the first-order HP).
//    DC gain derivation: at steady state all derivatives = 0, so the integrators
//    pass through DC unchanged, giving lp = in.  HP = in − lp1 → 0.
static void test_dc_passthrough() {
    printf("\n3. DC passthrough (res = 0)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    // Settle for 5× the time constant (τ = fs/(π·fc) samples).
    const float fc = 500.f, sr = 44100.f;
    const int settle = (int)(5.f * sr / (3.14159f * fc)) + 10;

    float lastLp = 0.f, lastHp = 0.f;
    for (int i = 0; i < settle + 200; i++) {
        auto [lp, bp, hp] = f.process(1.f, fc, 0.f);
        if (i >= settle) { lastLp = lp; lastHp = hp; }
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "lp=%.4f (want 1.0)", lastLp);
    report(near(lastLp, 1.f, 0.01f), "LP → 1.0 at DC with res=0", buf);
    snprintf(buf, sizeof(buf), "hp=%.6f (want 0.0)", lastHp);
    report(std::fabs(lastHp) < 0.001f, "HP → 0 at DC with res=0", buf);
}

// 4. LP amplitude at fc (two-pole response, no resonance)
//    Each one-pole LP stage attenuates by 1/√2 at its own cutoff frequency.
//    Two identical stages → combined gain = (1/√2)² = 0.5 at fc.
//    We check: rms_out / rms_in ≈ 0.5 × 1/√2 / 1/√2 = 0.5.
//    (RMS of the sine cancels; the amplitude ratio = |H(jωc)|.)
static void test_lp_at_fc() {
    printf("\n4. LP amplitude at fc = 0.5 (−6 dB)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 1000.f, amp = 1.f;
    // Settle for ~100 cycles, measure over 100 cycles.
    int settle  = (int)(44100.f / fc * 100.f);
    int measure = (int)(44100.f / fc * 100.f);
    auto res = runSine(f, fc, amp, fc, 0.f, 44100.f, settle, measure);

    // Expected RMS of output: amp/√2 × |H| = amp/√2 × 0.5
    float expectedRMS = amp / std::sqrt(2.f) * 0.5f;
    char buf[64];
    snprintf(buf, sizeof(buf), "lp_rms=%.4f, expected=%.4f", res.lpRMS, expectedRMS);
    report(near(res.lpRMS, expectedRMS, 0.05f), "LP RMS at fc ≈ 0.5 × amp/√2", buf);
}

// 5. LP rolloff: more than 6 dB/oct above fc
//    Between fc and 2×fc the amplitude should drop by more than half.
//    (Exact two-pole 2nd order: |H(2fc)| = 1/(1+4) = 0.2, so the drop from
//     fc to 2fc is 0.5 → 0.2, well over 6 dB in one octave.)
static void test_lp_rolloff() {
    printf("\n5. LP rolloff > 6 dB/oct above fc\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 500.f, amp = 1.f;
    int settle  = (int)(44100.f / fc * 100.f);
    int measure = (int)(44100.f / fc * 100.f);

    auto at_fc  = runSine(f, fc,       amp, fc, 0.f, 44100.f, settle, measure);
    auto at_2fc = runSine(f, fc * 2.f, amp, fc, 0.f, 44100.f, settle, measure);

    // lp at 2fc should be less than lp at fc × 0.6
    // (exact ratio ≈ 0.2/0.5 = 0.4; we allow generous tolerance)
    float ratio = at_2fc.lpRMS / at_fc.lpRMS;
    char buf[64];
    snprintf(buf, sizeof(buf), "ratio(2fc/fc)=%.3f (want < 0.6)", ratio);
    report(ratio < 0.6f, "LP(2fc) < LP(fc) × 0.6 → steeper than 6 dB/oct", buf);

    // LP at 4fc should drop by another factor ≥ 2 relative to 2fc.
    auto at_4fc = runSine(f, fc * 4.f, amp, fc, 0.f, 44100.f, settle, measure);
    float ratio2 = at_4fc.lpRMS / at_2fc.lpRMS;
    snprintf(buf, sizeof(buf), "ratio(4fc/2fc)=%.3f (want < 0.5)", ratio2);
    report(ratio2 < 0.5f, "LP drops further octave above 2fc", buf);
}

// 6. BP rolloff: 6 dB/oct below fc (per Stinchcombe §7)
//    bp = x₁_mid (the BP node); transfer function has 6 dB/oct slope below fc.
//    Well below fc: amplitude doubles for each octave going up.
//    We test two frequencies an octave apart, both at fc/8 and fc/4.
static void test_hp_rolloff() {
    printf("\n6. BP rolloff: 6 dB/oct below fc\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 2000.f, amp = 1.f;
    const float f_lo = fc / 8.f;   // 250 Hz
    const float f_hi = fc / 4.f;   // 500 Hz  (one octave above f_lo)
    int settle  = (int)(44100.f / f_lo * 20.f);
    int measure = (int)(44100.f / f_lo * 20.f);

    auto at_lo = runSine(f, f_lo, amp, fc, 0.f, 44100.f, settle, measure);
    auto at_hi = runSine(f, f_hi, amp, fc, 0.f, 44100.f, settle, measure);

    // 6 dB/oct means amplitude doubles each octave going up → ratio ≈ 2.
    float ratio = at_hi.bpRMS / at_lo.bpRMS;
    char buf[64];
    snprintf(buf, sizeof(buf), "ratio(f_hi/f_lo)=%.3f (want ≈ 2.0, tol 15%%)", ratio);
    report(near(ratio, 2.f, 0.15f), "BP doubles in amplitude per octave (6 dB/oct)", buf);
}

// 7. Self-oscillation at res = 1.0
//    At res=1 the loop gain reaches the self-oscillation threshold (k=2,
//    per Stinchcombe eq. 5 and the loop-gain analysis at fc).
//    We kick with a single impulse then feed zeros and check the oscillation
//    persists (sustained RMS well above zero after initial transient).
static void test_self_oscillation() {
    printf("\n7. Self-oscillation at res = 1.0\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    const float fc = 1000.f;
    const int kickSamples   = 1;
    const int settleSamples = 4000;
    const int measureSamples = 1024;
    float buf[1024];

    for (int i = 0; i < kickSamples + settleSamples + measureSamples; i++) {
        float in = (i == 0) ? 1.f : 0.f;
        auto [lp, bp, hp] = f.process(in, fc, 1.f);
        int j = i - kickSamples - settleSamples;
        if (j >= 0) buf[j] = lp;
    }
    float rms = rmsRun(buf, measureSamples);
    char detail[64];
    snprintf(detail, sizeof(detail), "RMS after 4000 samples = %.4f (want > 0.05)", rms);
    report(rms > 0.05f, "LP sustains oscillation after impulse (res=1)", detail);
}

// 8. Stability just below oscillation threshold (res = 0.9)
//    With res=0.9 the loop gain is 0.9 × 0.5 × 2 = 0.9 < 1 at fc.
//    The impulse response must decay: RMS well after the impulse must
//    be much smaller than immediately after it.
static void test_stable_below_threshold() {
    printf("\n8. Stability just below threshold (res = 0.9)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    const float fc = 1000.f;
    // Measure early RMS (first 64 samples after impulse) vs late (last 64 of 8192).
    float early[64], late[64];
    for (int i = 0; i < 8192; i++) {
        float in = (i == 0) ? 1.f : 0.f;
        auto [lp, bp, hp] = f.process(in, fc, 0.9f);
        if (i < 64)          early[i] = lp;
        if (i >= 8192 - 64)  late[i - (8192 - 64)] = lp;
    }
    float earlyRMS = rmsRun(early, 64);
    float lateRMS  = rmsRun(late,  64);
    char detail[64];
    snprintf(detail, sizeof(detail),
             "earlyRMS=%.4f, lateRMS=%.6f (want late << early)", earlyRMS, lateRMS);
    report(lateRMS < earlyRMS * 0.01f,
           "impulse decays to <1%% of initial within 8192 samples (res=0.9)", detail);
}

// 9. Numerical robustness: no NaN/Inf under adversarial inputs
//    Sweep cutoff, resonance, and input amplitude (including above clip threshold).
//    Nothing should produce a non-finite output.
static void test_no_nan_inf() {
    printf("\n9. Numerical robustness (no NaN / Inf)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);

    bool ok = true;
    float out[2];
    for (float fc : {20.f, 100.f, 500.f, 1000.f, 5000.f, 15000.f, 20000.f}) {
        for (float res : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
            f.reset();
            for (int i = 0; i < 512 && ok; i++) {
                // Loud input: well above the diode clip threshold.
                float in = 3.f * std::sin(2.f * 3.14159f * 1000.f / 44100.f * (float)i);
                auto [lp, bp, hp] = f.process(in, fc, res);
                out[0] = lp; out[1] = hp;
                if (anyNonFinite(out, 2) || !std::isfinite(bp)) { ok = false; }
            }
        }
    }
    report(ok, "no NaN or Inf across (fc, res, loud-input) sweep");
}

// 9b. Sub-20 Hz cutoff is stable and closes the filter further.
//     The Module clamps CV-modulated cutoff to the core's low limit (lowered
//     from 20 Hz to 1 Hz so deep negative CV can nearly close the filter like
//     an MS-20). That clamp lives in the Module (needs a Rack context), so here
//     we pin the *premise* directly on the core: below 20 Hz it stays finite and
//     a fixed 200 Hz tone is attenuated monotonically more as cutoff drops.
static void test_low_cutoff_below_20hz() {
    printf("\n9b. Sub-20 Hz cutoff stability + closure\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float sr = 44100.f, sig = 200.f, amp = 1.f, res = 0.f;
    // Long settle: the LP transient decays over ~5·fs/(2π·fc); at 1 Hz that is
    // ~35k samples.
    const int settle = 40000, measure = 20000;
    auto r1  = runSine(f, sig, amp, 1.f,  res, sr, settle, measure);
    auto r5  = runSine(f, sig, amp, 5.f,  res, sr, settle, measure);
    auto r20 = runSine(f, sig, amp, 20.f, res, sr, settle, measure);
    bool finite = std::isfinite(r1.lpRMS) && std::isfinite(r5.lpRMS) && std::isfinite(r20.lpRMS);
    report(finite, "sub-20 Hz cutoff: LP output stays finite at fc = 1 / 5 / 20 Hz");
    char buf[160];
    snprintf(buf, sizeof(buf), "lpRMS  fc1=%.4g  fc5=%.4g  fc20=%.4g  (in RMS≈%.4g)",
             r1.lpRMS, r5.lpRMS, r20.lpRMS, amp / 1.41421356f);
    report(r1.lpRMS < r5.lpRMS && r5.lpRMS < r20.lpRMS && r20.lpRMS < amp,
           "lower cutoff closes the filter further (fc1 < fc5 < fc20 < input)", buf);
}

// 10. Sample-rate independence of cutoff frequency
//     At both 44100 Hz and 48000 Hz, a sine at 500 Hz with fc=1000 Hz should
//     produce approximately the same LP amplitude.  The bilinear prewarping
//     (tan(π·fc/fs)) corrects for the different sampling periods, keeping the
//     −3 dB point at exactly fc regardless of sample rate.
//     Expected |H(j·500)| with fc=1000 (two poles): 1/(1+(0.5)²) = 1/1.25 = 0.8
static void test_samplerate_independence() {
    printf("\n10. Sample-rate independence of cutoff frequency\n");
    const float fc = 1000.f, testFreq = 500.f, amp = 1.f;
    float rms44 = 0.f, rms48 = 0.f;
    {
        MF20Filter f;
        f.setSampleRate(44100.f);
        int settle  = (int)(44100.f / testFreq * 100.f);
        int measure = (int)(44100.f / testFreq * 100.f);
        auto r = runSine(f, testFreq, amp, fc, 0.f, 44100.f, settle, measure);
        rms44 = r.lpRMS;
    }
    {
        MF20Filter f;
        f.setSampleRate(48000.f);
        int settle  = (int)(48000.f / testFreq * 100.f);
        int measure = (int)(48000.f / testFreq * 100.f);
        auto r = runSine(f, testFreq, amp, fc, 0.f, 48000.f, settle, measure);
        rms48 = r.lpRMS;
    }
    // Both should be ≈ amp/√2 × 0.8 (|H| at 500 Hz with fc=1000 Hz, two poles).
    float expected = amp / std::sqrt(2.f) * 0.8f;
    char detail[96];
    snprintf(detail, sizeof(detail),
             "rms44=%.4f, rms48=%.4f, expected≈%.4f", rms44, rms48, expected);
    report(near(rms44, expected, 0.05f), "44100 Hz LP RMS ≈ 0.8 × amp/√2", detail);
    report(near(rms48, expected, 0.05f), "48000 Hz LP RMS ≈ 0.8 × amp/√2", detail);
    report(near(rms44, rms48, 0.02f),   "amplitudes match within 2% between sample rates", detail);
}

// 11. HP stage blocks DC
//     Feed a constant 1.0 into the filter. After settling, the true HP output
//     (hp = in − 2·x1 + clip(k·x1) − x2) must converge to ~0 at DC.
static void test_hp_blocks_dc() {
    printf("\n11. HP stage blocks DC\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    const float fc = 500.f, sr = 44100.f;
    const int settle = (int)(10.f * sr / (3.14159f * fc)) + 10;

    float lastHp = 1.f;
    for (int i = 0; i < settle + 200; i++) {
        auto [lp, bp, hp] = f.process(1.f, fc, 0.f);
        if (i >= settle) lastHp = hp;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "hp=%.6f (want ≈ 0.0)", lastHp);
    report(std::fabs(lastHp) < 0.005f, "true HP → 0 at DC with res=0", buf);
}

// 12. HP stage 12 dB/oct rolloff
//     The true HP should pass signals well above fc and attenuate below.
//     RMS at 4×fc should be substantially larger than at fc/4.
static void test_hp_12dboct() {
    printf("\n12. HP stage 12 dB/oct rolloff\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 500.f, amp = 1.f;
    int settle  = (int)(44100.f / fc * 50.f);
    int measure = (int)(44100.f / fc * 50.f);

    auto at_low  = runSine(f, fc / 4.f, amp, fc, 0.f, 44100.f, settle, measure);
    auto at_high = runSine(f, fc * 4.f, amp, fc, 0.f, 44100.f, settle, measure);

    float ratio = at_high.hpRMS / (at_low.hpRMS + 1e-9f);
    char buf[64];
    snprintf(buf, sizeof(buf), "hpRMS(4fc)=%.4f, hpRMS(fc/4)=%.4f, ratio=%.2f (want>5)",
             at_high.hpRMS, at_low.hpRMS, ratio);
    report(ratio > 5.f, "HP at 4×fc is >5× RMS of HP at fc/4 (12 dB/oct rolloff)", buf);
}

// 13. Cascaded HP→LP midband pass
//     With HP fc = 200 Hz and LP fc = 2000 Hz, a midband tone at 500 Hz
//     should pass through the HP stage much better than tones near either cutoff.
//     We directly test the HP output of a single filter: hp passes high freqs.
//     Test: 500 Hz (midband) vs 50 Hz (below fc/4) — HP should be much larger.
static void test_hp_midband() {
    printf("\n13. HP passes midband, attenuates below cutoff\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 500.f, amp = 1.f;
    int settle  = (int)(44100.f / (fc / 10.f) * 20.f);
    int measure = (int)(44100.f / (fc / 10.f) * 20.f);

    auto at_mid  = runSine(f, fc * 2.f,  amp, fc, 0.f, 44100.f, settle, measure);
    auto at_low  = runSine(f, fc / 10.f, amp, fc, 0.f, 44100.f, settle, measure);

    float ratio = at_mid.hpRMS / (at_low.hpRMS + 1e-9f);
    char buf[64];
    snprintf(buf, sizeof(buf), "hp(2fc)=%.4f, hp(fc/10)=%.4f, ratio=%.2f (want>3)",
             at_mid.hpRMS, at_low.hpRMS, ratio);
    report(ratio > 3.f, "HP at 2×fc is >3× RMS of HP at fc/10", buf);
}

// 14. HP stage unity gain well above cutoff
//     A high-frequency tone far above fc should pass through the HP stage
//     with near-unity amplitude (true 12 dB/oct HP approaches 1 as f→∞).
static void test_hp_unity_above_fc() {
    printf("\n14. HP stage approaches unity gain well above fc\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 200.f, amp = 1.f;
    const float testFreq = fc * 20.f;  // 4000 Hz — well above fc
    int settle  = (int)(44100.f / testFreq * 100.f);
    int measure = (int)(44100.f / testFreq * 100.f);

    auto r = runSine(f, testFreq, amp, fc, 0.f, 44100.f, settle, measure);

    // Expected RMS ≈ amp/√2 (near-unity gain)
    float expectedRMS = amp / std::sqrt(2.f);
    char buf[64];
    snprintf(buf, sizeof(buf), "hpRMS=%.4f, expected≈%.4f", r.hpRMS, expectedRMS);
    report(near(r.hpRMS, expectedRMS, 0.15f), "HP RMS ≈ amp/√2 at 20×fc (near-unity gain)", buf);
}

// 15. Drive character affects saturation at loud inputs
//     With res=0.7 and a loud sine at fc, drive=4 clips the BP feedback harder
//     than drive=1, so LP RMS must be lower under drive=4.
static void test_drive_character() {
    printf("\n15. Drive character scaling\n");
    MF20Filter fLow, fHigh;
    fLow.setSampleRate(44100.f);
    fHigh.setSampleRate(44100.f);
    fLow.setDriveCharacter(1.f);
    fHigh.setDriveCharacter(4.f);

    const float fc = 1000.f, amp = 1.f, res = 0.7f;
    int settle  = (int)(44100.f / fc * 50.f);
    int measure = (int)(44100.f / fc * 50.f);

    auto rLow  = runSine(fLow,  fc, amp, fc, res, 44100.f, settle, measure);
    auto rHigh = runSine(fHigh, fc, amp, fc, res, 44100.f, settle, measure);

    char buf[96];
    snprintf(buf, sizeof(buf), "lpRMS(drive=1)=%.4f, lpRMS(drive=4)=%.4f (want drive4 < drive1)",
             rLow.lpRMS, rHigh.lpRMS);
    report(rHigh.lpRMS < rLow.lpRMS,
           "drive=4 produces lower LP RMS than drive=1 (harder saturation)", buf);
}

// 16. processVCVG is a ×5 scaling wrapper around processG()
//     processVCVG(in×5, g, res) == processG(in, g, res) × 5 sample-by-sample.
//     Both paths get the same normalised input, so states track and the
//     output ratio is exactly 5.
static void test_processVCV_scaling() {
    printf("\n16. processVCVG scaling (×5 in/out)\n");
    MF20Filter fA, fB;
    fA.setSampleRate(44100.f);
    fB.setSampleRate(44100.f);

    const float fc = 500.f, res = 0.5f;
    const float phaseInc = 2.f * 3.14159265f * 300.f / 44100.f;
    bool ok = true;

    for (int i = 0; i < 1000 && ok; i++) {
        float in = std::sin(phaseInc * (float)i);
        auto rA = fA.process(in, fc, res);
        auto rB = fB.processVCVG(in * 5.f, MF20Filter::cutoffToG(fc, 44100.f), res);
        const float tol = 1e-4f;
        if (std::fabs(rB.lp - rA.lp * 5.f) > tol ||
            std::fabs(rB.bp - rA.bp * 5.f) > tol ||
            std::fabs(rB.hp - rA.hp * 5.f) > tol) {
            ok = false;
        }
    }
    report(ok, "processVCVG(in×5) == process(in) × 5 for LP, BP, HP");
}

// 17. Instance independence — no shared/static state
//     Two filters: fA is excited with an impulse, fB always receives 0.
//     fB must produce exactly {0,0,0} throughout.
static void test_independent_instances() {
    printf("\n17. Independent instances (no shared state)\n");
    MF20Filter fA, fB;
    fA.setSampleRate(44100.f);
    fB.setSampleRate(44100.f);

    bool ok = true;
    for (int i = 0; i < 500 && ok; i++) {
        float inA = (i == 0) ? 1.f : 0.f;
        fA.process(inA, 1000.f, 0.5f);
        auto [lp, bp, hp] = fB.process(0.f, 1000.f, 0.5f);
        if (lp != 0.f || bp != 0.f || hp != 0.f) ok = false;
    }
    report(ok, "quiescent instance produces exactly {0,0,0} while other is excited");
}

// 18. BP bandpass peaks at fc
//     At res=0, BP RMS at the cutoff frequency must exceed BP at fc/4 and 4fc.
static void test_bp_peaks_at_fc() {
    printf("\n18. BP peaks at fc\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    const float fc = 1000.f, amp = 1.f, res = 0.f;
    int settle  = (int)(44100.f / (fc / 4.f) * 20.f);
    int measure = (int)(44100.f / (fc / 4.f) * 20.f);

    auto at_low  = runSine(f, fc / 4.f, amp, fc, res, 44100.f, settle, measure);
    auto at_fc   = runSine(f, fc,       amp, fc, res, 44100.f, settle, measure);
    auto at_high = runSine(f, fc * 4.f, amp, fc, res, 44100.f, settle, measure);

    char buf[96];
    snprintf(buf, sizeof(buf), "bp(fc/4)=%.4f, bp(fc)=%.4f, bp(4fc)=%.4f",
             at_low.bpRMS, at_fc.bpRMS, at_high.bpRMS);
    report(at_fc.bpRMS > at_low.bpRMS && at_fc.bpRMS > at_high.bpRMS,
           "BP RMS at fc > BP at fc/4 and BP at fc > BP at 4fc", buf);
}

// 19. Rapid cutoff sweep — no NaN/Inf
//     Cutoff swept linearly from 20 Hz to 20 kHz over 2000 samples.
static void test_rapid_cutoff_sweep() {
    printf("\n19. Rapid cutoff sweep (no NaN/Inf)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    bool ok = true;
    const int N = 2000;
    for (int i = 0; i < N && ok; i++) {
        float t  = (float)i / (float)(N - 1);
        float fc = 20.f + t * (20000.f - 20.f);
        float in = std::sin(2.f * 3.14159265f * 1000.f / 44100.f * (float)i);
        auto [lp, bp, hp] = f.process(in, fc, 0.5f);
        if (!std::isfinite(lp) || !std::isfinite(bp) || !std::isfinite(hp)) ok = false;
    }
    report(ok, "no NaN/Inf while sweeping cutoff 20→20 kHz over 2000 samples");
}

// 20. Extreme resonance + loud input — filter stays alive
//     res=0.999, amplitude=5.  Run 2000 samples.
//     No NaN/Inf and RMS must be finite and > 0.
static void test_extreme_resonance_loud() {
    printf("\n20. Extreme resonance + loud input\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();

    float buf[2000];
    for (int i = 0; i < 2000; i++) {
        float in = 5.f * std::sin(2.f * 3.14159265f * 1000.f / 44100.f * (float)i);
        auto [lp, bp, hp] = f.process(in, 1000.f, 0.999f);
        buf[i] = lp;
        (void)bp; (void)hp;
    }
    bool noNan = !anyNonFinite(buf, 2000);
    float rms  = rmsRun(buf, 2000);
    char detail[64];
    snprintf(detail, sizeof(detail), "noNaN=%d, RMS=%.4f (want finite and > 0)",
             (int)noNan, rms);
    report(noNan && std::isfinite(rms) && rms > 0.f,
           "res=0.999 + loud input: no NaN/Inf, filter alive (RMS > 0)", detail);
}

// 21a. K35 output differs from OTA (proves implementation is distinct)
//      With res=0.5 and a sinusoidal input, K35 and OTA must produce
//      different LP outputs (different topology, different resonance scaling).
static void test_k35_differs_from_ota() {
    printf("\n21a. K35 output differs from OTA\n");
    MF20Filter fOTA, fK35;
    fOTA.setSampleRate(44100.f);
    fK35.setSampleRate(44100.f);
    fOTA.setMode(MF20Filter::Mode::OTA);
    fK35.setMode(MF20Filter::Mode::K35);

    bool anyDiff = false;
    for (int i = 0; i < 500; i++) {
        float in  = 0.5f * std::sin(2.f * 3.14159265f * 440.f / 44100.f * (float)i);
        auto rOTA = fOTA.process(in, 1000.f, 0.5f);
        auto rK35 = fK35.process(in, 1000.f, 0.5f);
        if (rOTA.lp != rK35.lp) { anyDiff = true; break; }
    }
    report(anyDiff, "K35 LP output differs from OTA LP output (distinct topology)");
}

// 21b. K35 self-oscillation at res = 1.0
//      K35's self-oscillation onset is at k = 8/3, mapped from res = 1.0.
//      Kick with an impulse, feed zeros, verify oscillation sustains.
static void test_k35_self_oscillation() {
    printf("\n21b. K35 self-oscillation at res = 1.0\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();
    f.setMode(MF20Filter::Mode::K35);

    const float fc = 1000.f;
    const int kickSamples    = 1;
    const int settleSamples  = 4000;
    const int measureSamples = 1024;
    float buf[1024];

    for (int i = 0; i < kickSamples + settleSamples + measureSamples; i++) {
        float in = (i == 0) ? 1.f : 0.f;
        auto [lp, bp, hp] = f.process(in, fc, 1.f);
        int j = i - kickSamples - settleSamples;
        if (j >= 0) buf[j] = lp;
    }
    float rms = rmsRun(buf, measureSamples);
    char detail[64];
    snprintf(detail, sizeof(detail), "RMS after 4000 samples = %.4f (want > 0.05)", rms);
    report(rms > 0.05f, "K35 LP sustains oscillation after impulse (res=1)", detail);
}

// K35 stability through the module's resonance taper.
// MF20FilterModule maps the knob through resTaper() (max 1.025), so the
// filter must stay bounded for res up to 1.025. fc=12000 exercises the
// D1<=0 (bistable) branch at k > 8/3.
static void test_k35_res_taper_stability() {
    printf("\n19. K35 bounded at res = resTaper(knob), knob up to 1.0\n");
    const float fs = 48000.f;
    bool allOk = true;
    char detail[128] = {0};
    for (float knob : {0.85f, 0.90f, 1.00f}) {
        for (float fc : {1000.f, 12000.f}) {
            MF20Filter f;
            f.setSampleRate(fs);
            f.setMode(MF20Filter::Mode::K35);
            f.setDriveCharacter(1.f);
            f.reset();
            const float res = resTaper(knob);
            float peak = 0.f;
            bool finite = true;
            // 0.5 s of 220 Hz sine at 0.2 amplitude, then 2 s of silence.
            for (int i = 0; i < (int)(2.5f * fs); i++) {
                float in = (i < (int)(0.5f * fs))
                    ? 0.2f * std::sin(2.f * 3.14159265f * 220.f * i / fs) : 0.f;
                auto [lp, bp, hp] = f.process(in, fc, res);
                if (!std::isfinite(lp) || !std::isfinite(bp) || !std::isfinite(hp)) {
                    finite = false; break;
                }
                float a = std::fabs(lp);
                if (a > peak) peak = a;
            }
            if (!finite || peak > 2.f) {
                allOk = false;
                snprintf(detail, sizeof(detail), "knob=%.2f fc=%.0f finite=%d peak=%g",
                         knob, fc, (int)finite, peak);
            }
        }
    }
    report(allOk, "K35 finite and |lp| < 2 for knob {0.85,0.9,1.0} × fc {1k,12k}", detail);
}

// K35 self-oscillation must survive (bounded) at the taper's maximum.
static void test_k35_taper_self_oscillation() {
    printf("\n20. K35 sustains bounded self-oscillation at res = resTaper(1.0)\n");
    const float fs = 48000.f;
    MF20Filter f;
    f.setSampleRate(fs);
    f.setMode(MF20Filter::Mode::K35);
    f.setDriveCharacter(1.f);
    f.reset();
    const float res = resTaper(1.f);   // 1.025 → k ≈ 2.733
    f.process(0.5f, 1000.f, res);      // kick
    bool finite = true;
    for (int i = 0; i < 48000 && finite; i++) {          // settle 1 s
        auto [lp, bp, hp] = f.process(0.f, 1000.f, res);
        (void)bp; (void)hp;
        finite = std::isfinite(lp);
    }
    static float buf[24000];
    for (int i = 0; i < 24000 && finite; i++) {          // measure 0.5 s
        auto [lp, bp, hp] = f.process(0.f, 1000.f, res);
        (void)bp; (void)hp;
        if (!std::isfinite(lp)) { finite = false; break; }
        buf[i] = lp;
    }
    float rms = finite ? rmsRun(buf, 24000) : 0.f;
    char detail[64];
    snprintf(detail, sizeof(detail), "finite=%d rms=%g", (int)finite, rms);
    report(finite && rms > 0.02f && rms < 2.f,
           "K35 at resTaper(1.0): finite, 0.02 < RMS < 2", detail);
}

// 21c. K35 clips forward path, OTA does not clip at res=0
//      At res=0 there is no resonance feedback in either mode.
//      K35 clips the INPUT → LP output is amplitude-limited.
//      OTA clips k·x₁ = 0·x₁ = 0, which is never above threshold → no clipping.
//      Feed a large DC input (5.0 >> clipThreshold=1.0) and compare settled LP.
//      K35 LP → clip(5.0) ≈ 2.0;  OTA LP → 5.0 (no clip at res=0).
static void test_k35_forward_clip_isolation() {
    printf("\n21c. K35 clips forward path; OTA does not clip at res=0\n");
    MF20Filter fOTA, fK35;
    fOTA.setSampleRate(44100.f);
    fK35.setSampleRate(44100.f);
    fOTA.setMode(MF20Filter::Mode::OTA);
    fK35.setMode(MF20Filter::Mode::K35);

    // Settle for ~10 time constants at fc=100 Hz.
    const float fc = 100.f, sr = 44100.f;
    const int settle = (int)(10.f * sr / (3.14159f * fc)) + 10;

    float lastLpOTA = 0.f, lastLpK35 = 0.f;
    for (int i = 0; i < settle + 200; i++) {
        auto rOTA = fOTA.process(5.f, fc, 0.f);
        auto rK35 = fK35.process(5.f, fc, 0.f);
        if (i >= settle) { lastLpOTA = rOTA.lp; lastLpK35 = rK35.lp; }
    }
    // K35 LP must be limited below the raw input level.
    bool k35Clipped = lastLpK35 < 3.f;
    // OTA LP must converge near the raw input (no clipping at res=0).
    bool otaNotClipped = lastLpOTA > 3.f;

    char buf[96];
    snprintf(buf, sizeof(buf), "lpOTA=%.3f (want>3), lpK35=%.3f (want<3)", lastLpOTA, lastLpK35);
    report(k35Clipped && otaNotClipped,
           "K35 LP < 3.0 (forward clip active); OTA LP > 3.0 (no clip at res=0)", buf);
}

// 22. Mode switch mid-stream — no NaN/Inf
//     Start in OTA mode, run 100 samples, switch to K35, run 100 more.
static void test_mode_switch_mid_stream() {
    printf("\n22. Mode switch mid-stream (no NaN/Inf)\n");
    MF20Filter f;
    f.setSampleRate(44100.f);
    f.reset();
    f.setMode(MF20Filter::Mode::OTA);

    bool ok = true;
    for (int i = 0; i < 200 && ok; i++) {
        if (i == 100) f.setMode(MF20Filter::Mode::K35);
        float in = 0.5f * std::sin(2.f * 3.14159265f * 440.f / 44100.f * (float)i);
        auto [lp, bp, hp] = f.process(in, 1000.f, 0.5f);
        if (!std::isfinite(lp) || !std::isfinite(bp) || !std::isfinite(hp)) ok = false;
    }
    report(ok, "no NaN/Inf when switching OTA→K35 at sample 100");
}

// 23. K35 asymmetric clipping: positive half clips less hard than negative
//     At Drive=4, T_pos = clipThreshold, T_neg = clipThreshold * (1 - 0.15).
//     The positive output peak should exceed the negative peak by at least 3%.
static void test_k35_asymmetric_clip() {
    printf("\n23. K35 asymmetric clip (positive peak > negative peak)\n");

    // 23a: K35 asymmetric — positive peak > |negative peak| by ≥3%
    {
        MF20Filter f;
        f.setSampleRate(44100.f);
        f.setMode(MF20Filter::Mode::K35);
        f.setDriveCharacter(4.f);

        float peak_pos = 0.f, peak_neg = 0.f;
        for (int i = 0; i < 500; i++) {
            float in = 0.8f * std::sin(2.f * 3.14159f * 440.f * i / 44100.f);
            auto out = f.process(in, 1000.f, 0.5f);
            if (out.lp > peak_pos) peak_pos = out.lp;
            if (out.lp < peak_neg) peak_neg = out.lp;
        }
        peak_neg = -peak_neg;  // make positive for comparison
        char buf[96];
        snprintf(buf, sizeof(buf), "peak_pos=%.5f, peak_neg=%.5f, ratio=%.4f (want>1.03)",
                 peak_pos, peak_neg, peak_pos / (peak_neg + 1e-9f));
        report(peak_pos > peak_neg * 1.03f,
               "K35 asymmetric clip: positive peak > negative peak by >=3%", buf);
    }

    // 23b: OTA clip remains symmetric
    {
        MF20Filter f;
        f.setSampleRate(44100.f);
        f.setMode(MF20Filter::Mode::OTA);
        f.setDriveCharacter(4.f);

        float peak_pos = 0.f, peak_neg = 0.f;
        for (int i = 0; i < 500; i++) {
            float in = 0.8f * std::sin(2.f * 3.14159f * 440.f * i / 44100.f);
            auto out = f.process(in, 1000.f, 0.5f);
            if (out.lp > peak_pos) peak_pos = out.lp;
            if (out.lp < peak_neg) peak_neg = out.lp;
        }
        peak_neg = -peak_neg;
        float asymm = std::fabs(peak_pos - peak_neg) / (peak_pos + 1e-9f);
        char buf[96];
        snprintf(buf, sizeof(buf), "peak_pos=%.5f, peak_neg=%.5f, asymm=%.4f (want<0.01)",
                 peak_pos, peak_neg, asymm);
        report(asymm < 0.01f,
               "OTA clip symmetric: positive and negative peaks within 1%", buf);
    }
}

static void test_nan_recovery() {
    printf("\nNaN recovery (stateFinite + reset)\n");
    for (auto mode : {MF20Filter::Mode::OTA, MF20Filter::Mode::K35}) {
        const char* mn = (mode == MF20Filter::Mode::OTA) ? "OTA" : "K35";
        MF20Filter f;
        f.setSampleRate(48000.f);
        f.setMode(mode);
        for (int i = 0; i < 200; ++i) f.process(0.5f, 1000.f, 0.5f);
        char b1[64]; snprintf(b1, sizeof(b1), "%s: finite after normal use", mn);
        report(f.stateFinite(), b1);
        f.process(NAN, 1000.f, 0.5f);
        char b2[64]; snprintf(b2, sizeof(b2), "%s: non-finite after NaN input", mn);
        report(!f.stateFinite(), b2);
        f.reset();
        bool ok = f.stateFinite();
        for (int i = 0; i < 200; ++i) {
            auto [lp, bp, hp] = f.process(0.5f, 1000.f, 0.5f);
            ok = ok && std::isfinite(lp) && std::isfinite(bp) && std::isfinite(hp);
        }
        char b3[64]; snprintf(b3, sizeof(b3), "%s: finite output after reset", mn);
        report(ok, b3);
    }
}

static void test_voice_sanitize() {
    printf("\nVoiceEngine::sanitize recovers poisoned voice\n");
    VoiceEngine v;
    processHz(v.hpFilter, NAN, 1000.f, 0.5f, 48000.f);   // poison one filter
    v.sanitize();
    bool ok = v.hpFilter.stateFinite();
    for (int i = 0; i < 200; ++i) {
        auto [lp, bp, hp] = processHz(v.hpFilter, 0.5f, 1000.f, 0.5f, 48000.f);
        ok = ok && std::isfinite(lp);
        (void)bp; (void)hp;
    }
    report(ok, "sanitize() resets non-finite filter state");
}

// EnginePool::setVoices(n) with n > activeVoices must reset the engines
// newly entering [activeVoices, n) — a voice that rang hard while inactive
// (e.g. left self-oscillating at res=1 from a previous polyphony setting)
// must not re-emit its stale state once it becomes active again.
static void test_engine_pool_reset_on_growth() {
    printf("\nEnginePool::setVoices resets voices (re)entering the active range\n");
    EnginePool pool;
    pool.setVoices(1);   // baseline: only voice 0 active

    // Ring voice index 1 hard: impulse + res=1 self-oscillation (OTA, hot input),
    // exactly as test_self_oscillation() establishes sustains after 4000 samples.
    const float fc = 1000.f;
    for (int i = 0; i < 5000; i++) {
        float in = (i == 0) ? 1.f : 0.f;
        processHz(pool.engines[1].lpFilter, in, fc, 1.f);
    }
    bool ringing = std::fabs(processHz(pool.engines[1].lpFilter, 0.f, fc, 1.f).lp) > 0.05f;
    report(ringing, "voice 1 is ringing before growth (sanity check)");

    pool.setVoices(3);   // growth 1 -> 3: engines[1], engines[2] must be reset

    bool clean = true;
    float firstOut[2] = {0.f, 0.f};
    for (int idx = 1; idx <= 2; idx++) {
        float out = processHz(pool.engines[idx].lpFilter, 0.f, fc, 1.f).lp;
        firstOut[idx - 1] = out;
        clean = clean && std::fabs(out) < 1e-6f;
    }
    char detail[96];
    snprintf(detail, sizeof(detail), "voice1=%.6f voice2=%.6f (want ~0)", firstOut[0], firstOut[1]);
    report(clean, "voices entering active range start clean (not ringing)", detail);

    // No-op / shrink must not touch any engine state (loop range is empty).
    EnginePool pool2;
    pool2.setVoices(3);
    for (int i = 0; i < 5000; i++) {
        float in = (i == 0) ? 1.f : 0.f;
        processHz(pool2.engines[2].lpFilter, in, fc, 1.f);
    }
    float beforeNoop = processHz(pool2.engines[2].lpFilter, 0.f, fc, 1.f).lp;
    pool2.setVoices(3);   // no growth (n <= activeVoices): must be a no-op
    float afterNoop = processHz(pool2.engines[2].lpFilter, 0.f, fc, 1.f).lp;
    char detail2[96];
    snprintf(detail2, sizeof(detail2), "before=%.6f after=%.6f", beforeNoop, afterNoop);
    report(std::fabs(beforeNoop) > 0.05f && std::fabs(afterNoop) > 0.05f,
           "setVoices(n) with n <= activeVoices does not reset any engine", detail2);
}

// K35 forward clip: full-range equivalence against the plain piecewise clip
// (no knees) away from the knee regions.
static void test_k35_forward_clip_helper_equivalence() {
    printf("\n24. k35ForwardClip matches the hard-cornered clip away from the knees\n");
    auto hardClip = [](float in_n) -> float {
        constexpr float kSatSlope = 0.25f;
        if (in_n >= 0.f)
            return (in_n <= 1.f) ? in_n : kSatSlope * in_n + (1.f - kSatSlope) * 1.f;
        constexpr float T_neg_n = 0.85f;   // 1 - kK35Asymmetry
        return (in_n >= -T_neg_n) ? in_n : kSatSlope * in_n - (1.f - kSatSlope) * T_neg_n;
    };
    bool ok = true;
    float maxErr = 0.f;
    for (int i = -30000; i <= 30000; ++i) {           // x in [-3, 3], step 1e-4
        float x = i * 1e-4f;
        const bool inPosKnee = x > 0.9f && x < 1.1f;
        const bool inNegKnee = x > -0.95f && x < -0.75f;
        if (inPosKnee || inNegKnee) continue;
        float err = std::fabs(MF20Filter::k35ForwardClip(x) - hardClip(x));
        if (err > maxErr) maxErr = err;
        if (err > 1e-6f) ok = false;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "maxErr=%.3g", maxErr);
    report(ok, "k35ForwardClip == hard-cornered clip outside knee regions", buf);
}

// 25. The clip must be C1 (no slope jumps) everywhere. A hard
//     corner has a one-sided derivative jump of 0.75 at x=1.0 and x=-0.85;
//     the quadratic knee's derivative changes by at most 2q·step ≈ 0.004
//     between adjacent probes at this resolution.
static void test_k35_clip_is_c1() {
    printf("\n25. K35 forward clip is C1 (rounded knees)\n");
    const float h = 1e-4f, step = 1e-3f;
    float prevD = 1.f;   // slope well below any corner
    float maxJump = 0.f;
    for (int i = -3000; i <= 3000; ++i) {
        float x = i * step;
        float d = (MF20Filter::k35ForwardClip(x + h)
                 - MF20Filter::k35ForwardClip(x - h)) / (2.f * h);
        if (i > -3000) maxJump = std::fmax(maxJump, std::fabs(d - prevD));
        prevD = d;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "max derivative jump %.4f (corner would be ~0.375+)", maxJump);
    report(maxJump < 0.02f, "no slope discontinuity across [-3, 3]", buf);
}

// 26. Outside the two knee bands the curve is exactly the hard-cornered clip.
static void test_k35_clip_unchanged_outside_knees() {
    printf("\n26. K35 forward clip unchanged outside the knee regions\n");
    auto hardClip = [](float in_n) -> float {
        constexpr float kSatSlope = 0.25f;
        if (in_n >= 0.f)
            return (in_n <= 1.f) ? in_n : kSatSlope * in_n + (1.f - kSatSlope) * 1.f;
        constexpr float T_neg_n = 0.85f;
        return (in_n >= -T_neg_n) ? in_n : kSatSlope * in_n - (1.f - kSatSlope) * T_neg_n;
    };
    bool ok = true;
    for (int i = -30000; i <= 30000; ++i) {
        float x = i * 1e-4f;
        const bool inPosKnee = x > 0.9f && x < 1.1f;
        const bool inNegKnee = x > -0.95f && x < -0.75f;
        if (inPosKnee || inNegKnee) continue;
        if (std::fabs(MF20Filter::k35ForwardClip(x) - hardClip(x)) > 1e-6f) ok = false;
    }
    report(ok, "identical to hard clip for |x - corner| >= 0.1");
}

// 27. Inside each knee the curve is monotone and hugs the corner's
//     two-line envelope. Geometry: at the POSITIVE corner slope drops 1 ->
//     0.25 (concave), so the knee sits at or BELOW min(linear, sat), by at
//     most q·w² = 0.01875 (the depth at the corner itself). At the NEGATIVE
//     corner the mirror holds: the knee sits at or ABOVE max(linear, sat),
//     by at most the same 0.01875.
static void test_k35_clip_knee_sanity() {
    printf("\n27. K35 forward clip knee regions well-behaved\n");
    const float kDepth = 0.01875f + 1e-5f;   // q·w² plus float slack
    bool monotone = true, bounded = true;
    float prev = MF20Filter::k35ForwardClip(0.9f);
    for (int i = 1; i <= 200; ++i) {
        float x = 0.9f + i * 1e-3f;                     // (0.9, 1.1]
        float v = MF20Filter::k35ForwardClip(x);
        if (v < prev) monotone = false;
        float env = std::fmin(x, 0.25f * x + 0.75f);    // lower envelope of the corner
        if (v > env + 1e-6f || v < env - kDepth) bounded = false;
        prev = v;
    }
    prev = MF20Filter::k35ForwardClip(-0.95f);
    for (int i = 1; i <= 200; ++i) {
        float x = -0.95f + i * 1e-3f;                   // (-0.95, -0.75]
        float v = MF20Filter::k35ForwardClip(x);
        if (v < prev) monotone = false;
        float env = std::fmax(x, 0.25f * x - 0.75f * 0.85f);   // upper envelope
        if (v < env - 1e-6f || v > env + kDepth) bounded = false;
        prev = v;
    }
    report(monotone, "knee output is monotone increasing");
    report(bounded,  "knee output hugs the corner envelope (within q*w^2)");
}


// ── Revisions (Task 9) ───────────────────────────────────────────────────────

static void test_revision_json() {
    printf("\nRevision JSON mapping\n");
    bool rt = true;
    for (int v = 0; v < 4; ++v)
        rt = rt && revisionToJson(revisionFromJson(v)) == v;
    report(rt, "0..3 round-trip");
    report(revisionFromJson(0) == Revision::OTAClassic && revisionFromJson(1) == Revision::K35Classic &&
           revisionFromJson(2) == Revision::OTA && revisionFromJson(3) == Revision::K35,
           "0/1 keep their old meaning, 2 = OTA, 3 = Korg35");
    report(revisionFromJsonOptional(nullptr) == Revision::OTAClassic, "missing key -> OTA classic");
    int bad = 7, neg = -1;
    report(revisionFromJsonOptional(&bad) == Revision::OTAClassic &&
           revisionFromJsonOptional(&neg) == Revision::OTAClassic, "unknown value -> OTA classic");
    int two = 2;
    report(revisionFromJsonOptional(&two) == Revision::OTA, "present value is used");
    report(kDefaultRevision == Revision::OTA && revisionToJson(kDefaultRevision) == 2 && kDefaultLimit,
           "default revision is OTA (2), Limit on");
    VoiceEngine v;
    report(v.revision() == Revision::OTA, "fresh voice runs OTA");
    int zero = 0, one = 1;
    report(limitFromJsonOptional(nullptr) && limitFromJsonOptional(&one) && !limitFromJsonOptional(&zero),
           "_limit: missing -> on");
    bool menuOk = true;
    for (int i = 0; i < 4; ++i)
        menuOk = menuOk && revisionToMenuIndex(revisionFromMenuIndex(i)) == i;
    report(menuOk && revisionFromMenuIndex(0) == Revision::OTA && revisionFromMenuIndex(1) == Revision::K35 &&
           revisionFromMenuIndex(2) == Revision::OTAClassic && revisionFromMenuIndex(3) == Revision::K35Classic,
           "menu order OTA, Korg35, OTA classic, Korg35 classic");
}

static void test_classic_labels_map_to_old_cores() {
    printf("\nClassic revisions drive the old cores\n");
    report(classicMode(Revision::OTAClassic) == MF20Filter::Mode::OTA &&
           classicMode(Revision::K35Classic) == MF20Filter::Mode::K35,
           "OTAClassic -> Mode::OTA, K35Classic -> Mode::K35");
    report(!isSoftRevision(Revision::OTAClassic) && !isSoftRevision(Revision::K35Classic) &&
           isSoftRevision(Revision::OTA) && isSoftRevision(Revision::K35),
           "OTA and Korg35 use the new core");
}

// Voice-level helpers: run a voice in `rev` at modulate rate 2.5 ms (120 samples).
static void modulateVoice(VoiceEngine& v, Revision rev, float lpHz, float knob, bool limit = true, float fs = 48000.f) {
    v.applyRevision(rev, limit, fs);
    if (isSoftRevision(rev)) {
        v.modulateSoft(lpHz, 20.f, knob, 0.f);
    } else {
        v.lpGTarget = MF20Filter::cutoffToG(lpHz, fs);
        v.hpGTarget = MF20Filter::cutoffToG(20.f, fs);
        v.lpResTarget = knob;
        v.hpResTarget = 0.f;
    }
    v.finishModulate();
}

static float stepVoice(VoiceEngine& v, Revision rev, float in) {
    if (isSoftRevision(rev)) {
        const auto g = v.softSlew();
        return v.processSoft(false, in, g, 1.f);
    }
    MF20Filter::Mode m = classicMode(rev);
    v.lpFilter.setMode(m);
    v.hpFilter.setMode(m);
    float gLp = v.lpGSlew.process(v.lpGTarget), gHp = v.hpGSlew.process(v.hpGTarget);
    float lpRes = resTaper(v.lpResSlew.process(v.lpResTarget)), hpRes = resTaper(v.hpResSlew.process(v.hpResTarget));
    auto h = v.hpFilter.processVCVG(in, gHp, hpRes);
    return v.lpFilter.processVCVG(h.hp, gLp, lpRes).lp;
}

static void test_revision_switch_while_ringing() {
    printf("\nRevision switch while ringing (VoiceEngine)\n");
    struct Case { Revision from, to; const char* name; bool limit = false; };
    const Case cases[] = {
        {Revision::OTAClassic, Revision::OTA, "OTA classic -> OTA"},
        {Revision::OTAClassic, Revision::OTA, "OTA classic -> OTA (Limit on)", true},
        {Revision::OTA, Revision::K35, "OTA -> Korg35"},
        {Revision::K35, Revision::OTA, "Korg35 -> OTA"},
        {Revision::OTA, Revision::OTAClassic, "OTA -> OTA classic"},
    };
    for (const auto& c : cases) {
        VoiceEngine v;
        modulateVoice(v, c.from, 1000.f, 1.f, c.limit);
        float prePeak = 0.f;
        bool finite = true;
        int n = 0;
        // Excite with a 1 kHz burst, then let it ring; modulate every 120 samples.
        for (int i = 0; i < 24000; ++i) {
            if (i % 120 == 0) modulateVoice(v, c.from, 1000.f, 1.f, c.limit);
            float in = i < 200 ? 4.f * std::sin(2.f * 3.14159265f * 1000.f * i / 48000.f) : 0.f;
            float y = stepVoice(v, c.from, in);
            finite = finite && std::isfinite(y);
            if (i >= 12000) prePeak = std::max(prePeak, std::fabs(y));
            n = i;
        }
        (void)n;
        float postPeak = 0.f, maxStep = 0.f, prev = 0.f;
        for (int i = 0; i < 12000; ++i) {
            if (i % 120 == 0) modulateVoice(v, c.to, 1000.f, 1.f, c.limit);
            float y = stepVoice(v, c.to, 0.f);
            finite = finite && std::isfinite(y);
            postPeak = std::max(postPeak, std::fabs(y));
            if (i == 0) prev = y;
            maxStep = std::max(maxStep, std::fabs(y - prev));
            prev = y;
        }
        char d[128];
        snprintf(d, sizeof d, "%s: finite=%d pre %.3f post %.3f step %.3f", c.name, (int)finite, prePeak, postPeak, maxStep);
        // "peak step < 2x pre-switch peak": no spike beyond twice the ring's own peak.
        if ((c.from == Revision::K35 || (c.from == Revision::OTAClassic && !c.limit)) && c.to == Revision::OTA) {
            // Dirty compresses the ring; Clean at the same settings rings up to its own level.
            // Limit off self-starts in the new core, so it also oscillates past the classic ring.
            report(finite && postPeak < 24.f, c.name, d);
        } else {
            report(finite && prePeak > 0.01f && postPeak < 2.f * prePeak && maxStep < 2.f * prePeak, c.name, d);
        }
    }
}

static void test_revision_switch_mid_block() {
    printf("\nRevision switch between modulate ticks applies on the same sample\n");
    struct Case { Revision from, to; const char* name; };
    const Case cases[] = {
        {Revision::OTAClassic, Revision::OTA, "OTA classic -> OTA"},
        {Revision::K35Classic, Revision::K35, "Korg35 classic -> Korg35"},
        {Revision::OTA, Revision::OTAClassic, "OTA -> OTA classic"},
        {Revision::K35, Revision::K35Classic, "Korg35 -> Korg35 classic"},
        {Revision::OTA, Revision::K35, "OTA -> Korg35"},
    };
    for (const auto& c : cases) {
        VoiceEngine v;
        Revision applied = c.from;
        bool appliedLimit = false;
        modulateVoice(v, c.from, 1000.f, 1.f, false);
        bool finite = true;
        float maxStep = 0.f, prev = 0.f, ringPeak = 0.f;
        bool domainOk = true;
        // Mimic MF20Filter::process: a pending change forces a modulate now.
        int steps = 0;
        const int switchAt = 12000 + 57;   // not on a 120-sample boundary
        Revision want = c.from;
        for (int i = 0; i < 20000; ++i) {
            if (i == switchAt) want = c.to;
            if (revisionChangePending(applied, appliedLimit, want, false)) steps = 120;
            if (++steps >= 120) {
                steps = 0;
                modulateVoice(v, want, 1000.f, 1.f, false);
                applied = want;
            }
            if (i == switchAt) {
                // Slews must already hold the new family's domain: classic
                // res is the 0..1 knob, the new core's k is far above it.
                // (OTA <-> Korg35 keeps its slews, which already share the
                // domain: with Limit off their targets differ slightly, Task 3,
                // so the slews are only checked to be near them.)
                if (isSoftRevision(c.from) && isSoftRevision(c.to))
                    domainOk = std::fabs(v.lpResSlew.value - v.lpResTarget) < 0.05f
                            && std::fabs(v.lpGSlew.value - v.lpGTarget) < 0.01f * v.lpGTarget;
                else
                    domainOk = v.lpResSlew.value == v.lpResTarget && v.lpGSlew.value == v.lpGTarget;
                if (!isSoftRevision(c.to)) domainOk = domainOk && v.lpResSlew.value <= 1.f;
            }
            float in = i < 200 ? 4.f * std::sin(2.f * 3.14159265f * 1000.f * i / 48000.f) : 0.f;
            float y = stepVoice(v, want, in);
            finite = finite && std::isfinite(y);
            if (i < switchAt) ringPeak = std::max(ringPeak, std::fabs(y));
            else maxStep = std::max(maxStep, std::fabs(y - prev));
            prev = y;
        }
        char d[160];
        snprintf(d, sizeof d, "%s: finite=%d domain=%d maxStep %.3f", c.name, (int)finite, (int)domainOk, maxStep);
        // Bounded: no larger than a filter reset (the ring's peak) and no
        // k-domain value fed to the classic path (that would blow past 24 V).
        report(finite && domainOk && maxStep < 24.f, c.name, d);
    }
    // classic -> new -> classic -> new: the second entry starts from silence
    // (Limit on: with Limit off the new core self-starts from a dither).
    VoiceEngine v;
    modulateVoice(v, Revision::OTA, 1000.f, 1.f, true);
    for (int i = 0; i < 4000; ++i) {
        if (i % 120 == 0) modulateVoice(v, Revision::OTA, 1000.f, 1.f, true);
        stepVoice(v, Revision::OTA, i < 200 ? 4.f * std::sin(2.f * 3.14159265f * 1000.f * i / 48000.f) : 0.f);
    }
    modulateVoice(v, Revision::OTAClassic, 1000.f, 1.f, true);
    modulateVoice(v, Revision::OTA, 1000.f, 1.f, true);
    float y = 0.f;
    for (int i = 0; i < 64; ++i) y = std::max(y, std::fabs(stepVoice(v, Revision::OTA, 0.f)));
    report(y == 0.f, "re-entering the new core starts silent", nullptr);
}

static void test_classic_start_untouched() {
    printf("\nA fresh voice started in a classic revision keeps today's start-up\n");
    VoiceEngine v;
    modulateVoice(v, Revision::OTAClassic, 3000.f, 0.5f);
    report(v.lpGSlew.value == VoiceEngine::kDefaultLpG && v.lpResSlew.value == VoiceEngine::kDefaultRes,
           "smoothers still start from the defaults (no snap)");
}

static void test_soft_voices_independent() {
    printf("\n4 voices stay independent in the new revisions\n");
    for (Revision rev : {Revision::OTA, Revision::K35}) {
        const float freqs[4] = {110.f, 440.f, 1500.f, 5000.f};
        const float amps[4] = {0.3f, 1.f, 2.5f, 4.f};
        EnginePool pool;
        pool.setVoices(4);
        EnginePool solo[4];
        for (int c = 0; c < 4; ++c) solo[c].setVoices(1);
        bool same = true;
        for (int i = 0; i < 9600; ++i) {
            if (i % 120 == 0) {
                for (int c = 0; c < 4; ++c) {
                    modulateVoice(pool.engines[c], rev, 800.f * (1 + c), 0.9f);
                    modulateVoice(solo[c].engines[0], rev, 800.f * (1 + c), 0.9f);
                }
            }
            for (int c = 0; c < 4; ++c) {
                float in = amps[c] * std::sin(2.f * 3.14159265f * freqs[c] * i / 48000.f);
                float a = stepVoice(pool.engines[c], rev, in);
                float b = stepVoice(solo[c].engines[0], rev, in);
                same = same && a == b && std::isfinite(a);
            }
        }
        report(same, rev == Revision::OTA ? "OTA: pool voices match solo runs bit for bit"
                                          : "Korg35: pool voices match solo runs bit for bit");
    }
}

static void test_soft_nan_recovery() {
    printf("\nNew core NaN recovery through sanitize()\n");
    VoiceEngine v;
    modulateVoice(v, Revision::OTA, 1000.f, 0.5f);
    for (int i = 0; i < 100; ++i) stepVoice(v, Revision::OTA, 1.f);
    stepVoice(v, Revision::OTA, NAN);
    v.sanitize();
    bool ok = true;
    for (int i = 0; i < 2000; ++i) ok = ok && std::isfinite(stepVoice(v, Revision::OTA, 1.f * (i % 2)));
    report(ok, "output finite after a NaN input and sanitize()");
}

static void test_soft_reference_level() {
    printf("\nNew revisions: 5 V = -12 dBFS\n");
    // Open filter at low level: unity gain regardless of the scale pair.
    VoiceEngine v;
    modulateVoice(v, Revision::OTA, 4000.f, 0.f);
    float pk = 0.f;
    for (int i = 0; i < 24000; ++i) {
        if (i % 120 == 0) modulateVoice(v, Revision::OTA, 4000.f, 0.f);
        float y = stepVoice(v, Revision::OTA, 0.5f * std::sin(2.f * 3.14159265f * 1000.f * i / 48000.f));
        if (i > 12000) pk = std::max(pk, std::fabs(y));
    }
    report(pk > 0.5f * 0.85f && pk < 0.5f * 1.4f, "0.5 V sine passes at about unity level");
}

// ── Main ─────────────────────────────────────────────────────────────────────

static void test_soft_oversample_switch_snaps_slews() {
    printf("\nSoft oversample switch snaps the g slews\n");
    VoiceEngine v;
    modulateVoice(v, Revision::OTA, 1000.f, 0.8f);
    for (int b = 0; b < 40; ++b) {
        for (int i = 0; i < 120; ++i) stepVoice(v, Revision::OTA, 0.1f * std::sin(0.13f * (float)(b * 120 + i)));
        modulateVoice(v, Revision::OTA, 1000.f, 0.8f);
    }
    const float oldG = v.lpGTarget;
    v.setSoftOversample(8);
    modulateVoice(v, Revision::OTA, 1000.f, 0.8f);
    const float newG = v.lpGTarget;
    const float g0 = v.softSlew().gLp;
    report(std::fabs(newG - oldG) > 0.1f * oldG && std::fabs(g0 - newG) < 1e-6f * newG,
           "first sample after os 2 -> 8 uses the new target g (no glide)");
}

static void test_quality_json() {
    printf("\nQuality JSON / menu mapping\n");
    bool rt = true;
    for (int v = 0; v < 3; ++v) { int x = v; rt = rt && mf20::qualityToJson(mf20::qualityFromJsonOptional(&x)) == v; }
    report(rt, "0..2 round-trip");
    int bad = 9, neg = -1;
    report(mf20::qualityFromJsonOptional(nullptr) == Quality::Standard &&
           mf20::qualityFromJsonOptional(&bad) == Quality::Standard &&
           mf20::qualityFromJsonOptional(&neg) == Quality::Standard, "absent/unknown -> Standard");
    report(mf20::kDefaultQuality == Quality::Standard, "default is Standard");
    report(mf20::qualityOversample(Quality::Standard) == 2 && mf20::qualityOversample(Quality::High) == 4 &&
           mf20::qualityOversample(Quality::Ultra) == 8, "oversample 2/4/8");
    report(mf20::qualityChangePending(Quality::Standard, Quality::High) && !mf20::qualityChangePending(Quality::High, Quality::High),
           "qualityChangePending");
}

// One voice as the module drives it: quality applied at modulate rate (forced
// on the sample a change is pending), output through the host-rate ceiling.
static float qualityStep(VoiceEngine& v, Quality, float in) {
    const auto g = v.softSlew();
    return robotboy::outputSaturate(v.processSoft(false, in, g, 1.f));
}
static void qualityModulate(VoiceEngine& v, Quality q, float hz) {
    v.applyRevision(Revision::K35, true, 48000.f);
    v.setSoftOversample(mf20::qualityOversample(q));
    v.modulateSoft(hz, 20.f, 0.9f, 0.f);
    v.finishModulate();
}

static void test_quality_switch_no_nan() {
    printf("\nQuality switching (VoiceEngine)\n");
    VoiceEngine v;
    Quality applied = Quality::Standard, want = Quality::Standard;
    qualityModulate(v, want, 2000.f);
    int steps = 0, k = 0;
    bool finite = true;
    float maxStep = 0.f, prev = 0.f, phase = 0.f, peak = 0.f;
    const Quality seq[] = {Quality::Standard, Quality::High, Quality::Standard, Quality::Ultra};
    for (int i = 0; i < 96000; ++i) {
        if (i > 0 && i % 4800 == 0) want = seq[(++k) % 4];
        if (mf20::qualityChangePending(applied, want)) steps = 120;
        if (++steps >= 120) { steps = 0; qualityModulate(v, want, 2000.f); applied = want; }
        phase += 220.f / 48000.f; phase -= std::floor(phase);
        float y = qualityStep(v, applied, 4.f * (2.f * phase - 1.f));
        finite = finite && std::isfinite(y);
        peak = std::max(peak, std::fabs(y));
        if (i % 4800 < 240 && i > 4800) maxStep = std::max(maxStep, std::fabs(y - prev));
        prev = y;
    }
    char d[120];
    snprintf(d, sizeof d, "finite=%d peak %.2f maxStep after switch %.3f", (int)finite, peak, maxStep);
    report(finite && maxStep < 10.f && peak > 0.1f, "Standard/High/Ultra every 4800 samples: finite, no jump over 10 V", d);
}

static bool os_r_ok(VoiceEngine& v, int o) { return v.softR.getParams().oversample == o; }

static void test_quality_pool_propagation() {
    printf("\nQuality reaches the pool's voices\n");
    auto os = [](VoiceEngine& v) { return v.softL.getParams().oversample; };
    EnginePool pool;
    pool.setVoices(4);
    pool.applyQuality(mf20::qualityOversample(Quality::Ultra));
    bool all = true;
    for (int c = 0; c < 4; ++c) all = all && os(pool.engines[c]) == 8 && os_r_ok(pool.engines[c], 8);
    report(all, "change reaches every active voice");
    pool.setVoices(9);
    bool joined = true;
    for (int c = 4; c < 9; ++c) joined = joined && os(pool.engines[c]) == 8 && os_r_ok(pool.engines[c], 8);
    report(joined, "voices added later come up at the current tier");
    pool.applyQuality(mf20::qualityOversample(Quality::High));
    pool.setVoices(2);
    pool.setVoices(6);
    report(os(pool.engines[5]) == 4 && os(pool.engines[0]) == 4, "shrink then grow keeps the new tier");
}

static void test_quality_poly16() {
    printf("\nQuality poly16 at Ultra\n");
    EnginePool pool;
    pool.setVoices(16);
    for (int c = 0; c < 16; ++c) qualityModulate(pool.engines[c], Quality::Ultra, 500.f + 300.f * c);
    bool finite = true;
    float phase = 0.f, peak = 0.f;
    for (int i = 0; i < 48000; ++i) {
        phase += 110.f / 48000.f; phase -= std::floor(phase);
        float in = 5.f * (2.f * phase - 1.f);
        for (int c = 0; c < 16; ++c) {
            float y = qualityStep(pool.engines[c], Quality::Ultra, in);
            finite = finite && std::isfinite(y);
            peak = std::max(peak, std::fabs(y));
        }
    }
    report(finite && peak > 0.1f && peak < 12.f, "16 voices x 1 s finite and bounded");
}

// One soft voice at a Quality tier, open filter (LP 20 kHz, HP 20 Hz, Peak 0,
// Limit on), as the module drives it: modulate every 120 samples, host-rate
// outputSaturate after the core. Returns the last n of total samples.
static std::vector<float> runQualityOpen(Revision rev, Quality q, float amp, float hz, int total, int n,
                                         bool coreSat = true) {
    VoiceEngine v;
    auto mod = [&] {
        v.setSoftOversample(mf20::qualityOversample(q));
        if (!coreSat) v.softL.setOutputSaturation(0.f);
        v.applyRevision(rev, true, 48000.f);
        v.modulateSoft(20000.f, 20.f, 0.f, 0.f);
        v.finishModulate();
    };
    std::vector<float> out;
    for (int i = 0; i < total; ++i) {
        if (i % 120 == 0) mod();
        const float x = amp * (float)std::sin(2.0 * 3.14159265358979 * hz * (double)i / 48000.0);
        const float y = qualityStep(v, q, x);
        if (i >= total - n) out.push_back(y);
    }
    return out;
}

static double rmsDb(const std::vector<float>& y) {
    double acc = 0;
    for (float v : y) acc += (double)v * v;
    return 10.0 * std::log10(acc / y.size() + 1e-30);
}

static void test_quality_hf_level() {
    printf("\nQuality: High/Ultra keep the top end of a quiet signal\n");
    // 0.5 V = -20 dBFS-equivalent (5 V = 0 dBFS), far below the 8 V knee.
    // 10 kHz: within 0.3 dB. 15 kHz: no loss beyond 0.3 dB; the faster core
    // itself is up to 0.8 dB brighter there (the 2x core's bilinear warp
    // steepens the open LP's slope above its 12.5 kHz ceiling), so the
    // saturator's own share is checked separately: bit-transparent.
    bool ok = true, transparent = true;
    char d[400];
    int len = 0;
    for (Revision rev : {Revision::OTA, Revision::K35})
        for (float hz : {10000.f, 15000.f}) {
            const double s = rmsDb(runQualityOpen(rev, Quality::Standard, 0.5f, hz, 24000, 9600));
            const double h = rmsDb(runQualityOpen(rev, Quality::High, 0.5f, hz, 24000, 9600));
            const double u = rmsDb(runQualityOpen(rev, Quality::Ultra, 0.5f, hz, 24000, 9600));
            const double hi = hz < 12000.f ? 0.3 : 1.0;
            for (double t : {h, u})
                if (t - s < -0.3 || t - s > hi) ok = false;
            len += snprintf(d + len, sizeof d - len, "%s %gk: H %+.2f U %+.2f dB; ",
                            rev == Revision::OTA ? "OTA" : "K35", hz / 1000.f, h - s, u - s);
            for (Quality q : {Quality::High, Quality::Ultra})
                if (runQualityOpen(rev, q, 0.5f, hz, 24000, 9600) != runQualityOpen(rev, q, 0.5f, hz, 24000, 9600, false))
                    transparent = false;
        }
    printf("    %s\n", d);
    report(ok, "10 kHz within 0.3 dB of Standard, 15 kHz no more than 0.3 dB down", d);
    report(transparent, "in-core saturation leaves a 0.5 V signal bit-identical");
}

// Strongest non-harmonic bin below 20 kHz relative to the fundamental (dB),
// 4800-sample DFT (10 Hz bins, 4.1 kHz = 410 cycles exactly).
static double worstAliasRelDb(const std::vector<float>& y) {
    const int N = 4800;
    auto bin = [&](int k) {
        double re = 0, im = 0;
        for (int n = 0; n < N; ++n) {
            const double a = 2 * 3.14159265358979 * (double)((long long)k * n % N) / N;
            re += y[n] * std::cos(a);
            im -= y[n] * std::sin(a);
        }
        return std::sqrt(re * re + im * im);
    };
    const double fund = bin(410);
    double worst = 0;
    for (int k = 1; k < 2000; ++k)
        if (k % 410 != 0) worst = std::max(worst, bin(k));
    return 20.0 * std::log10(worst / fund + 1e-30);
}

static void test_quality_hot_alias() {
    printf("\nQuality: hot 4.1 kHz tone aliases less at High\n");
    // 14 V into an open filter: the output runs well past the 8 V knee.
    bool ok = true;
    char d[200];
    int len = 0;
    for (Revision rev : {Revision::OTA, Revision::K35}) {
        const auto ys = runQualityOpen(rev, Quality::Standard, 14.f, 4100.f, 14400, 4800);
        const auto yh = runQualityOpen(rev, Quality::High, 14.f, 4100.f, 14400, 4800);
        float pk = 0.f;
        for (float v : ys) pk = std::max(pk, std::fabs(v));
        const double as = worstAliasRelDb(ys), ah = worstAliasRelDb(yh);
        if (!(ah <= as - 3.0)) ok = false;
        if (rev == Revision::OTA && !(pk > 8.5f)) ok = false;  // Korg35's Dirty clip keeps it lower
        len += snprintf(d + len, sizeof d - len, "%s peak %.1f V, Standard %.1f dB, High %.1f dB; ",
                        rev == Revision::OTA ? "OTA" : "K35", pk, as, ah);
    }
    printf("    %s\n", d);
    report(ok, "strongest alias at High at least 3 dB below Standard", d);
}

static void test_quality_switch_keeps_oscillation() {
    printf("\nQuality switch while self-oscillating (Limit off)\n");
    bool ok = true;
    char d[400];
    int len = 0;
    for (Revision rev : {Revision::OTA, Revision::K35}) {
        VoiceEngine v;
        Quality q = Quality::Standard;
        auto mod = [&] {
            v.setSoftOversample(mf20::qualityOversample(q));
            v.applyRevision(rev, false, 48000.f);
            v.modulateSoft(1000.f, 20.f, 1.f, 0.f);
            v.finishModulate();
        };
        const int win = 960;  // 20 ms
        const int sw[] = {48000, 72000};
        const Quality to[] = {Quality::Ultra, Quality::High};
        std::vector<float> y;
        bool finite = true;
        float peak = 0.f;
        for (int i = 0; i < 96000; ++i) {
            bool force = false;
            for (int j = 0; j < 2; ++j)
                if (i == sw[j]) { q = to[j]; force = true; }
            if (force || i % 120 == 0) mod();
            const float o = qualityStep(v, q, 0.f);
            finite = finite && std::isfinite(o);
            peak = std::max(peak, std::fabs(o));
            y.push_back(o);
        }
        len += snprintf(d + len, sizeof d - len, "%s:", rev == Revision::OTA ? "OTA" : "K35");
        for (int j = 0; j < 2; ++j) {
            const std::vector<float> before(y.begin() + sw[j] - win, y.begin() + sw[j]);
            const std::vector<float> after(y.begin() + sw[j], y.begin() + sw[j] + win);
            const double b = rmsDb(before), a = rmsDb(after);
            if (!(b > -20.0 && std::fabs(a - b) <= 3.0)) ok = false;
            len += snprintf(d + len, sizeof d - len, " %.1f->%.1f dB", b, a);
        }
        len += snprintf(d + len, sizeof d - len, " peak %.2f V; ", peak);
        if (!finite || peak > 11.7f) ok = false;
    }
    printf("    %s\n", d);
    report(ok, "Standard->Ultra->High: rms within 3 dB in the 20 ms after each switch, bounded", d);
}

static void test_quality_classic_untouched() {
    printf("\nQuality on a classic voice\n");
    // A patch loaded as Korg35 classic with Quality Ultra: the module applies
    // Quality before the revision. The classic slews must not jump.
    VoiceEngine a, b;
    bool same = true;
    for (int i = 0; i < 4800; ++i) {
        if (i % 120 == 0) {
            b.setSoftOversample(8);
            modulateVoice(a, Revision::K35Classic, 2000.f, 0.6f);
            modulateVoice(b, Revision::K35Classic, 2000.f, 0.6f);
        }
        const float x = 0.5f * (float)std::sin(0.05 * i);
        same = same && stepVoice(a, Revision::K35Classic, x) == stepVoice(b, Revision::K35Classic, x);
    }
    report(same, "Korg35 classic output bit-identical with Quality Ultra applied");
}

int main() {
    printf("MF20Filter test suite\n");
    printf("=======================\n");

    test_zero_io();
    test_reset();
    test_dc_passthrough();
    test_lp_at_fc();
    test_lp_rolloff();
    test_hp_rolloff();
    test_self_oscillation();
    test_stable_below_threshold();
    test_no_nan_inf();
    test_low_cutoff_below_20hz();
    test_samplerate_independence();
    test_hp_blocks_dc();
    test_hp_12dboct();
    test_hp_midband();
    test_hp_unity_above_fc();
    test_drive_character();
    test_processVCV_scaling();
    test_independent_instances();
    test_bp_peaks_at_fc();
    test_rapid_cutoff_sweep();
    test_extreme_resonance_loud();
    test_k35_differs_from_ota();
    test_k35_self_oscillation();
    test_k35_res_taper_stability();
    test_k35_taper_self_oscillation();
    test_k35_forward_clip_isolation();
    test_mode_switch_mid_stream();
    test_k35_asymmetric_clip();
    test_k35_forward_clip_helper_equivalence();
    test_k35_clip_is_c1();
    test_k35_clip_unchanged_outside_knees();
    test_k35_clip_knee_sanity();
    test_nan_recovery();
    test_voice_sanitize();
    test_engine_pool_reset_on_growth();
    test_revision_json();
    test_classic_labels_map_to_old_cores();
    test_revision_switch_while_ringing();
    test_revision_switch_mid_block();
    test_quality_json();
    test_quality_switch_no_nan();
    test_quality_pool_propagation();
    test_quality_poly16();
    test_quality_hf_level();
    test_quality_hot_alias();
    test_quality_switch_keeps_oscillation();
    test_quality_classic_untouched();
    test_classic_start_untouched();
    test_soft_voices_independent();
    test_soft_nan_recovery();
    test_soft_reference_level();
    test_soft_oversample_switch_snaps_slews();

    printf("\n=======================\n");
    printf("%d passed, %d failed\n", sPassed, sFailed);
    return sFailed > 0 ? 1 : 0;
}
