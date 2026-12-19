#include "audio/Audio.h"
#include "audio/Mbsin3Archive.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "core/Log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace ag {

namespace {

constexpr float kTwoPi = 6.28318530718f;
constexpr int R = Audio::kRate;

struct Synth {
    uint32_t seed;
    explicit Synth(uint32_t s) : seed(s) {}
    float noise() {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return (seed >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }
    float rnd(float a, float b) { return a + (b - a) * (noise() * 0.5f + 0.5f); }
};

struct OnePole {
    float z = 0;
    float lp(float x, float cutoff) {
        float a = 1.0f - std::exp(-kTwoPi * cutoff / R);
        z += (x - z) * a;
        return z;
    }
};

struct BandPass {   // 2-pole resonator
    float y1 = 0, y2 = 0;
    float run(float x, float f, float q) {
        float w = kTwoPi * f / R, r = std::exp(-w / (2 * q));
        float y = x * (1 - r) + 2 * r * std::cos(w) * y1 - r * r * y2;
        y2 = y1; y1 = y;
        return y;
    }
};

void normalize(std::vector<float>& d, float peak = 0.9f) {
    float m = 1e-6f;
    for (float v : d) m = std::max(m, std::fabs(v));
    for (float& v : d) v *= peak / m;
}

void fadeEdges(std::vector<float>& d, float inS = 0.002f, float outS = 0.02f) {
    int a = std::min((int)(inS * R), (int)d.size()), b = std::min((int)(outS * R), (int)d.size());
    for (int i = 0; i < a; ++i) d[i] *= (float)i / a;
    for (int i = 0; i < b; ++i) d[d.size() - 1 - i] *= (float)i / b;
}

// Crossfade the end into the start so the buffer loops seamlessly.
void makeLoop(std::vector<float>& d, float seconds) {
    int n = std::min((int)(seconds * R), (int)d.size() / 2);
    std::vector<float> out(d.begin(), d.end() - n);
    for (int i = 0; i < n; ++i) {
        float t = (float)i / n;
        out[i] = out[i] * t + d[d.size() - n + i] * (1 - t);
    }
    d.swap(out);
}

std::vector<float> explosion(float seconds, float size, uint32_t seed, float distant) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n);
    OnePole body, rumble, crack, dl;
    float subPhase = 0;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float cutoff = 150.0f + 3800.0f * std::exp(-t * (6.0f / size)) * (1.0f - distant * 0.9f);
        float b = body.lp(w, cutoff) * std::exp(-t / (0.45f * size));
        float r = rumble.lp(w, 90.0f) * std::exp(-t / (1.3f * size)) * (0.8f + 0.2f * std::sin(t * 9.0f));
        float c = (t < 0.025f ? w * (1.0f - t / 0.025f) : 0.0f) * (1.0f - distant);
        float f = 58.0f - 26.0f * std::min(1.0f, t / 0.35f);
        subPhase += kTwoPi * f / R;
        float sub = std::sin(subPhase) * std::exp(-t / (0.22f * size)) * 1.4f;
        float crackle = 0;
        if (t > 0.15f && t < 1.6f * size && s.noise() > 0.9985f - 0.001f * size) crackle = s.noise() * 0.8f;
        float x = b * 2.2f + r * 3.0f + c * 0.8f + sub + crack.lp(crackle, 2500.0f) * 2.0f;
        if (distant > 0) x = dl.lp(x, 400.0f) * 2.0f;
        d[i] = x;
    }
    normalize(d, 0.95f);
    fadeEdges(d, 0.0005f, 0.3f);
    return d;
}

std::vector<float> grains(float seconds, int count, float cutoff, float decay, uint32_t seed, float bodyFreq) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n, 0.0f);
    for (int g = 0; g < count; ++g) {
        int start = (int)(s.rnd(0.0f, seconds * 0.55f) * R) * (g == 0 ? 0 : 1);
        float amp = g == 0 ? 1.0f : s.rnd(0.25f, 0.8f);
        OnePole lp;
        BandPass bp;
        float f = bodyFreq * s.rnd(0.8f, 1.3f);
        for (int i = start; i < n; ++i) {
            float t = (float)(i - start) / R;
            float e = std::exp(-t / decay);
            if (e < 0.001f) break;
            float w = s.noise();
            d[i] += (lp.lp(w, cutoff) * 1.5f + bp.run(w, f, 3.0f) * 0.6f) * e * amp;
        }
    }
    normalize(d, 0.85f);
    fadeEdges(d);
    return d;
}

std::vector<float> modal(float seconds, const std::vector<float>& freqs, const std::vector<float>& decays, uint32_t seed,
                         float noiseAmt, int strikes) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n, 0.0f);
    for (int k = 0; k < strikes; ++k) {
        int start = k == 0 ? 0 : (int)(s.rnd(0.03f, seconds * 0.5f) * R);
        float amp = k == 0 ? 1.0f : s.rnd(0.2f, 0.6f);
        float detune = s.rnd(0.9f, 1.15f);
        for (size_t m = 0; m < freqs.size(); ++m) {
            float ph = s.rnd(0, kTwoPi), f = freqs[m] * detune, dec = decays[m];
            for (int i = start; i < n; ++i) {
                float t = (float)(i - start) / R;
                float e = std::exp(-t / dec);
                if (e < 0.001f) break;
                d[i] += std::sin(ph + kTwoPi * f * t) * e * amp / (1.0f + m * 0.5f);
            }
        }
        OnePole hp;
        for (int i = start; i < std::min(n, start + R / 50); ++i) {
            float w = s.noise();
            d[i] += (w - hp.lp(w, 1500.0f)) * noiseAmt * amp * (1.0f - (float)(i - start) / (R / 50));
        }
    }
    normalize(d, 0.8f);
    fadeEdges(d);
    return d;
}

std::vector<float> noiseLoop(float seconds, float cutoff, float lfo, float lfoDepth, uint32_t seed, float pops) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n);
    OnePole a, b, p;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float m = 1.0f - lfoDepth * 0.5f * (1.0f + std::sin(kTwoPi * lfo * t + 1.3f * std::sin(kTwoPi * lfo * 0.37f * t)));
        float x = a.lp(b.lp(w, cutoff), cutoff) * m * 3.0f;
        if (pops > 0 && s.noise() > 1.0f - pops) x += p.lp(s.noise(), 3000.0f) * 6.0f;
        d[i] = x;
    }
    normalize(d, 0.7f);
    makeLoop(d, 0.5f);
    return d;
}

std::vector<float> tone(float seconds, float f0, float f1, float decay, float noiseAmt, uint32_t seed) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n);
    float ph = 0;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float f = f0 + (f1 - f0) * (t / seconds);
        ph += kTwoPi * f / R;
        d[i] = (std::sin(ph) + s.noise() * noiseAmt) * std::exp(-t / decay);
    }
    normalize(d, 0.7f);
    fadeEdges(d, 0.001f, 0.005f);
    return d;
}

std::vector<float> rifle(uint32_t seed) {
    Synth s(seed);
    int n = (int)(0.5f * R);
    std::vector<float> d(n);
    OnePole lp, lp2;
    BandPass bp;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float crack = w * std::exp(-t / 0.004f);
        float body = bp.run(w, 900.0f, 1.5f) * std::exp(-t / 0.05f) * 3.0f;
        float tail = lp.lp(w, 500.0f) * std::exp(-t / 0.15f) * 2.0f;
        float thump = std::sin(kTwoPi * 80.0f * t) * std::exp(-t / 0.03f);
        d[i] = crack + body + tail + thump + lp2.lp(w, 2000.0f) * std::exp(-t / 0.02f);
    }
    normalize(d, 0.9f);
    fadeEdges(d, 0.0002f, 0.05f);
    return d;
}

std::vector<float> whoosh(float seconds, float f0, float f1, float amp0, float amp1, uint32_t seed, float thump) {
    Synth s(seed);
    int n = (int)(seconds * R);
    std::vector<float> d(n);
    BandPass bp;
    OnePole lp;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / seconds / R;
        float f = f0 + (f1 - f0) * t;
        float a = amp0 + (amp1 - amp0) * t;
        float w = s.noise();
        float th = thump * std::sin(kTwoPi * 60.0f * i / R) * std::exp(-(float)i / R / 0.08f);
        d[i] = bp.run(w, f, 1.2f) * a + lp.lp(w, 300.0f) * a * 0.5f + th;
    }
    normalize(d, 0.85f);
    fadeEdges(d, 0.003f, 0.08f);
    return d;
}

std::vector<float> splashSnd(uint32_t seed) {
    Synth s(seed);
    int n = (int)(1.2f * R);
    std::vector<float> d(n, 0.0f);
    OnePole lp;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        d[i] = (w - lp.lp(w, 800.0f)) * std::exp(-t / 0.25f);
    }
    for (int b = 0; b < 14; ++b) {   // bubbles: rising sine blips
        int st = (int)(s.rnd(0.05f, 0.9f) * R);
        float f = s.rnd(400.0f, 1400.0f), ph = 0;
        for (int i = st; i < std::min(n, st + R / 25); ++i) {
            float t = (float)(i - st) / R;
            ph += kTwoPi * f * (1.0f + t * 8.0f) / R;
            d[i] += std::sin(ph) * std::exp(-t / 0.012f) * 0.3f;
        }
    }
    normalize(d, 0.8f);
    fadeEdges(d);
    return d;
}

std::vector<float> oceanLoop(uint32_t seed) {
    Synth s(seed);
    int n = (int)(16.0f * R);
    std::vector<float> d(n);
    OnePole a, b;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float wave = std::pow(0.5f + 0.5f * std::sin(kTwoPi * t / 5.3f - 1.5f), 3.0f) +
                     0.6f * std::pow(0.5f + 0.5f * std::sin(kTwoPi * t / 8.0f), 4.0f);
        float w = s.noise();
        float cut = 300.0f + 1800.0f * wave;
        d[i] = a.lp(b.lp(w, cut), cut) * (0.25f + wave) * 3.0f;
    }
    normalize(d, 0.7f);
    makeLoop(d, 1.0f);
    return d;
}

// Piston engine at a fixed firing frequency (the voice pitch follows the rpm): 12 cylinders,
// uneven pulses, exhaust crackle and the propeller's blade-pass buzz. Whole cycles so it loops.
std::vector<float> propLoop(uint32_t seed) {
    Synth s(seed);
    const float f = 50.0f;   // firing frequency at the reference rpm
    int n = (int)(4.0f * R);
    std::vector<float> d(n);
    OnePole lp, lp2, ex;
    float jitter[12];
    for (float& j : jitter) j = s.rnd(0.75f, 1.0f);
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float ph = std::fmod(t * f, 1.0f);
        int cyl = (int)(t * f) % 12;
        float pulse = std::exp(-ph * 9.0f) * jitter[cyl];
        float w = s.noise();
        float body = lp.lp(pulse * (0.6f + 0.4f * w), 900.0f) * 2.5f;
        float crackle = ex.lp(w, 2400.0f) * pulse * 0.5f;
        float blade = 0.35f * std::sin(kTwoPi * f * 0.8f * t) * (0.7f + 0.3f * std::sin(kTwoPi * 2.0f * t));
        float rumble = lp2.lp(w, 120.0f) * 1.5f;
        d[i] = body + crackle + blade + rumble;
    }
    normalize(d, 0.75f);
    makeLoop(d, 0.2f);
    return d;
}

// Turbofan: broadband roar plus the compressor whine (the voice pitch follows the spool).
std::vector<float> jetLoop(uint32_t seed) {
    Synth s(seed);
    int n = (int)(6.0f * R);
    std::vector<float> d(n);
    OnePole a, b, c;
    BandPass w1, w2;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float roar = a.lp(b.lp(w, 700.0f), 700.0f) * 3.0f + c.lp(w, 3500.0f) * 0.35f;
        float whine = std::sin(kTwoPi * 1800.0f * t + 0.3f * std::sin(kTwoPi * 3.0f * t)) * 0.10f + w1.run(w, 3200.0f, 30.0f) * 0.25f +
                      w2.run(w, 5400.0f, 40.0f) * 0.12f;
        d[i] = roar + whine;
    }
    normalize(d, 0.7f);
    makeLoop(d, 1.0f);
    return d;
}

// Machine-gun round: sharper and heavier than the rifle.
std::vector<float> mgShot(uint32_t seed) {
    Synth s(seed);
    int n = (int)(0.35f * R);
    std::vector<float> d(n);
    OnePole lp;
    BandPass bp;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        d[i] = w * std::exp(-t / 0.003f) + bp.run(w, 600.0f, 1.2f) * std::exp(-t / 0.04f) * 3.0f + lp.lp(w, 300.0f) * std::exp(-t / 0.12f) * 2.5f +
               std::sin(kTwoPi * 60.0f * t) * std::exp(-t / 0.04f) * 0.8f;
    }
    normalize(d, 0.9f);
    fadeEdges(d);
    return d;
}

// Rotary cannon (100 rounds/s): a buzz at the firing rate.
std::vector<float> cannonLoop(uint32_t seed) {
    Synth s(seed);
    int n = (int)(1.0f * R);
    std::vector<float> d(n);
    OnePole lp, lp2;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float ph = std::fmod(t * 100.0f, 1.0f);
        float w = s.noise();
        d[i] = lp.lp(w, 2500.0f) * std::exp(-ph * 6.0f) * 2.0f + lp2.lp(w, 250.0f) * 1.5f + std::sin(kTwoPi * 100.0f * t) * 0.4f;
    }
    normalize(d, 0.85f);
    makeLoop(d, 0.05f);
    return d;
}

// Falling bomb: a descending whistle.
std::vector<float> bombWhistle(uint32_t seed) {
    Synth s(seed);
    int n = (int)(6.0f * R);
    std::vector<float> d(n);
    BandPass bp;
    float ph = 0;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float f = 2200.0f - 1500.0f * (t / 6.0f);
        ph += kTwoPi * f / R;
        d[i] = (std::sin(ph) * 0.3f + bp.run(s.noise(), f, 20.0f) * 0.6f) * std::min(1.0f, t * 2.0f);
    }
    normalize(d, 0.6f);
    fadeEdges(d, 0.05f, 0.1f);
    return d;
}

// Thunder from a strike within a few hundred metres: the tearing crack of the return stroke
// (broadband, a few hundred ms of ripping crackles), then the shock rolling off the buildings
// as a sub-bass boom with late echoes.
std::vector<float> thunderCrack(uint32_t seed) {
    Synth s(seed);
    const float dur = 6.5f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole lpBoom, lpBody, lpRip, hp;
    float sub = 0;
    float echoT[4], echoA[4];
    for (int k = 0; k < 4; ++k) { echoT[k] = s.rnd(0.6f, 3.2f); echoA[k] = s.rnd(0.25f, 0.6f); }
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        // the crack: a 3 ms impulse, then 0.4 s of tearing (dense crackles, brightness falling)
        float crack = t < 0.003f ? w * (1.0f - t / 0.003f) * 1.6f : 0.0f;
        float tearEnv = t < 0.45f ? std::exp(-t / 0.12f) : 0.0f;
        float tear = 0;
        if (tearEnv > 0 && std::fabs(w) > 0.55f - 0.4f * tearEnv) tear = w * tearEnv;
        float ripCut = 900.0f + 7000.0f * std::exp(-t / 0.08f);
        float rip = lpRip.lp(tear, ripCut);
        float hiPass = rip - hp.lp(rip, 180.0f);
        // the boom and the roll
        float boomEnv = std::min(1.0f, t / 0.05f) * std::exp(-t / 1.3f);
        float body = lpBody.lp(w, 220.0f + 300.0f * std::exp(-t / 0.4f)) * boomEnv;
        float f = 42.0f - 14.0f * std::min(1.0f, t / 1.2f);
        sub += kTwoPi * f / R;
        float subs = std::sin(sub) * boomEnv * 0.9f;
        float echo = 0;
        for (int k = 0; k < 4; ++k) {
            float x = t - echoT[k];
            if (x > 0 && x < 1.6f) echo += lpBoom.lp(w, 160.0f) * echoA[k] * std::exp(-x / 0.45f) * std::min(1.0f, x / 0.08f);
        }
        float tail = lpBoom.lp(w, 120.0f) * std::exp(-t / 2.6f) * (0.7f + 0.3f * std::sin(t * 5.1f));
        d[i] = crack + hiPass * 2.4f + body * 3.0f + subs + echo * 2.0f + tail * 2.0f;
    }
    normalize(d, 0.97f);
    fadeEdges(d, 0.0003f, 0.6f);
    return d;
}

// Distant thunder: no crack (air took the highs), a long low roll with several swells as the
// sound arrives from different parts of a kilometre-long channel.
std::vector<float> thunderRoll(uint32_t seed) {
    Synth s(seed);
    const float dur = 9.0f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole a, b, c;
    float swT[5], swA[5], swW[5];
    for (int k = 0; k < 5; ++k) { swT[k] = s.rnd(0.2f, 5.5f); swA[k] = s.rnd(0.4f, 1.0f); swW[k] = s.rnd(0.5f, 1.6f); }
    swT[0] = 0.25f; swA[0] = 1.0f;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float env = 0;
        for (int k = 0; k < 5; ++k) {
            float x = (t - swT[k]) / swW[k];
            env += swA[k] * (x > 0 ? x * std::exp(1.0f - x * 1.2f) : 0.0f);
        }
        env *= std::min(1.0f, t / 0.3f) * (t > dur - 2.0f ? (dur - t) / 2.0f : 1.0f);
        float low = a.lp(w, 95.0f) * 3.2f + b.lp(w, 240.0f) * 1.1f;
        float rumbleMod = 0.75f + 0.25f * std::sin(t * 7.3f + std::sin(t * 2.1f) * 2.0f);
        d[i] = c.lp(low * env * rumbleMod, 420.0f);
    }
    normalize(d, 0.95f);
    fadeEdges(d, 0.2f, 1.5f);
    return d;
}

// A fast wave front slamming into a wall: a deep body thump, the crash of breaking water and a
// long hiss of falling spray.
std::vector<float> waveCrash(uint32_t seed) {
    Synth s(seed);
    const float dur = 3.2f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole a, b, c, h;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float thump = std::sin(2 * kPi * (55.0f + 35.0f * std::exp(-t * 9.0f)) * t) * std::exp(-t * 6.0f) * 0.9f;
        float crash = (b.lp(w, 2600.0f) - a.lp(w, 220.0f)) * std::exp(-t * 2.2f) * std::min(1.0f, t / 0.015f);
        float spray = (w - h.lp(w, 3200.0f)) * 0.45f * std::exp(-std::fabs(t - 0.5f) * 1.6f);
        float gurgle = 0.8f + 0.2f * std::sin(t * 37.0f + std::sin(t * 11.0f) * 3.0f);
        d[i] = c.lp(thump + crash * gurgle + spray, 7000.0f);
    }
    normalize(d, 0.95f);
    fadeEdges(d, 0.002f, 0.6f);
    return d;
}

// Water pouring out of a breached tank or wall: a steady roar with gurgling; seamless loop.
std::vector<float> waterfallLoop(uint32_t seed) {
    Synth s(seed);
    const float dur = 6.0f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole a, b, g;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float body = b.lp(w, 1800.0f) - a.lp(w, 160.0f);
        float bub = g.lp(s.noise(), 40.0f) * 6.0f;
        float mod = 0.8f + 0.2f * std::sin(2 * kPi * t / dur * 3.0f) + 0.15f * bub;
        d[i] = body * mod;
    }
    normalize(d, 0.8f);
    // crossfade the end into the start: seamless
    int xf = (int)(0.4f * R);
    for (int i = 0; i < xf; ++i) {
        float k = (float)i / xf;
        d[i] = d[i] * k + d[n - xf + i] * (1 - k);
    }
    d.resize(n - xf);
    return d;
}

// A loaded structure about to go: steel and concrete creaking under load - a low, slowly
// sliding resonance with stick-slip ticks (fibres giving one by one).
std::vector<float> structCreak(uint32_t seed, float baseHz, float dur) {
    Synth s(seed);
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole lo, tick;
    float ph = 0, f = baseHz;
    // a two-pole resonator excited by the ticks
    float y1 = 0, y2 = 0;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        f = baseHz * (1.0f + 0.35f * std::sin(t * 1.3f + s.rnd(-0.01f, 0.01f)) + 0.2f * t / dur);
        ph += f / R;
        float saw = 2.0f * (ph - std::floor(ph)) - 1.0f;
        float env = std::min(1.0f, t / 0.25f) * std::min(1.0f, (dur - t) / 0.4f);
        float stick = (s.noise() > 0.9965f) ? s.rnd(0.5f, 1.0f) : 0.0f;   // fibres snapping
        float x = stick * 3.0f + lo.lp(saw, 260.0f) * 0.35f * (0.6f + 0.4f * std::sin(t * 23.0f));
        float r = 0.9975f, w0 = 2 * kPi * f * 2.3f / R;
        float y = x + 2 * r * std::cos(w0) * y1 - r * r * y2;
        y2 = y1;
        y1 = y;
        d[i] = (y * 0.02f + tick.lp(stick, 900.0f) * 0.6f) * env;
    }
    normalize(d, 0.9f);
    fadeEdges(d, 0.05f, 0.3f);
    return d;
}

// Outdoor rain: a broadband hiss of millions of drops plus individual near drops ticking on
// asphalt, puddles and metal; seamless loop.
std::vector<float> rainLoop(uint32_t seed) {
    Synth s(seed);
    const float dur = 9.0f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole lo, hi, body;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float w = s.noise();
        float hiss = w - lo.lp(w, 1400.0f);                   // high-passed white noise
        float bed = body.lp(w, 600.0f) * 0.6f;                // the low splatter bed
        float slow = 0.85f + 0.15f * std::sin(t * 0.9f) * std::sin(t * 0.37f + 1.0f);
        d[i] = (hiss * 0.55f + bed) * slow;
    }
    // individual drops: short damped resonances 1.5..6 kHz
    int drops = (int)(dur * 260.0f);
    for (int k = 0; k < drops; ++k) {
        int start = (int)(s.rnd(0.0f, dur) * R);
        float f = s.rnd(1500.0f, 6000.0f), amp = s.rnd(0.05f, 0.35f), dec = s.rnd(0.002f, 0.008f);
        BandPass bp;
        for (int i = start, j = 0; i < n && j < (int)(dec * 6 * R); ++i, ++j) {
            float t = (float)j / R;
            float x = (j < 6 ? s.noise() : 0.0f);
            d[i] += bp.run(x, f, 12.0f) * amp * 6.0f * std::exp(-t / dec);
        }
    }
    normalize(d, 0.8f);
    makeLoop(d, 1.0f);
    return d;
}

// Rain heard from inside / under a roof: the hiss is gone, a dull drumming of drops on the
// slab or sheet above and gutters.
std::vector<float> rainRoofLoop(uint32_t seed) {
    Synth s(seed);
    const float dur = 7.0f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole lp;
    for (int i = 0; i < n; ++i) d[i] = lp.lp(s.noise(), 350.0f) * 0.9f;
    int drops = (int)(dur * 140.0f);
    for (int k = 0; k < drops; ++k) {
        int start = (int)(s.rnd(0.0f, dur) * R);
        float f = s.rnd(280.0f, 900.0f), amp = s.rnd(0.1f, 0.5f), dec = s.rnd(0.006f, 0.02f);
        BandPass bp;
        for (int i = start, j = 0; i < n && j < (int)(dec * 6 * R); ++i, ++j) {
            float t = (float)j / R;
            float x = (j < 12 ? s.noise() : 0.0f);
            d[i] += bp.run(x, f, 6.0f) * amp * 4.0f * std::exp(-t / dec);
        }
    }
    normalize(d, 0.75f);
    makeLoop(d, 1.0f);
    return d;
}

// The electrical part of a strike next to you: arcing crackle and a mains-like buzz.
std::vector<float> lightningSizzle(uint32_t seed) {
    Synth s(seed);
    const float dur = 1.2f;
    int n = (int)(dur * R);
    std::vector<float> d(n, 0.0f);
    OnePole hp;
    float ph = 0;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / R;
        float env = std::exp(-t / 0.28f);
        float w = s.noise();
        float arc = (std::fabs(w) > 0.93f ? w : 0.0f) * env;
        float crackle = arc - hp.lp(arc, 2500.0f);
        ph += kTwoPi * 120.0f / R;
        float buzz = (std::sin(ph) > 0 ? 1.0f : -1.0f) * 0.18f * env * env;
        d[i] = crackle * 1.5f + buzz + w * 0.08f * env;
    }
    normalize(d, 0.85f);
    fadeEdges(d, 0.001f, 0.2f);
    return d;
}

}  // namespace

void Audio::synthesize() {
    bank_.assign(SND_COUNT, Sound());
    auto set = [&](Snd id, std::vector<float> d, bool loop = false) { bank_[id].data = std::move(d); bank_[id].loop = loop; };
    set(SND_EXPLOSION_SMALL, explosion(1.8f, 0.6f, 11, 0));
    set(SND_EXPLOSION_MEDIUM, explosion(3.0f, 1.0f, 12, 0));
    set(SND_EXPLOSION_LARGE, explosion(5.0f, 1.8f, 13, 0));
    set(SND_DISTANT_BOOM, explosion(4.0f, 1.5f, 14, 1.0f));
    set(SND_BREAK_CONCRETE, grains(0.6f, 7, 1400.0f, 0.06f, 21, 220.0f));
    set(SND_BREAK_CONCRETE2, grains(0.8f, 10, 1100.0f, 0.07f, 22, 180.0f));
    set(SND_BREAK_BRICK, grains(0.6f, 8, 1900.0f, 0.05f, 23, 380.0f));
    set(SND_GLASS1, modal(0.9f, {2900, 4100, 5600, 7300}, {0.25f, 0.18f, 0.12f, 0.08f}, 31, 0.8f, 5));
    set(SND_GLASS2, modal(1.1f, {2500, 3700, 6100, 8200}, {0.3f, 0.2f, 0.1f, 0.07f}, 32, 0.9f, 7));
    set(SND_GLASS3, modal(0.6f, {3300, 4900, 6800}, {0.2f, 0.12f, 0.08f}, 33, 0.7f, 3));
    set(SND_METAL1, modal(1.6f, {310, 856, 1690, 2760}, {0.9f, 0.6f, 0.35f, 0.2f}, 41, 0.6f, 1));
    set(SND_METAL2, modal(1.2f, {520, 1430, 2810, 4600}, {0.6f, 0.4f, 0.25f, 0.15f}, 42, 0.6f, 2));
    set(SND_WOOD1, grains(0.5f, 4, 900.0f, 0.04f, 51, 420.0f));
    set(SND_WOOD2, grains(0.7f, 6, 2600.0f, 0.03f, 52, 650.0f));
    set(SND_SOFT, grains(0.4f, 3, 500.0f, 0.05f, 53, 150.0f));
    {
        std::vector<float> c = explosion(6.0f, 3.0f, 61, 0.6f);
        std::vector<float> g = grains(6.0f, 60, 900.0f, 0.09f, 62, 160.0f);
        for (size_t i = 0; i < c.size(); ++i) c[i] = c[i] * 0.8f + g[i] * 0.5f;
        normalize(c, 0.9f);
        fadeEdges(c, 0.2f, 1.0f);
        set(SND_COLLAPSE, c);
    }
    set(SND_IMPACT_HEAVY, grains(0.9f, 5, 600.0f, 0.12f, 71, 90.0f));
    set(SND_IMPACT_LIGHT, grains(0.4f, 3, 1500.0f, 0.04f, 72, 300.0f));
    set(SND_DEBRIS1, grains(0.15f, 1, 2500.0f, 0.015f, 81, 700.0f));
    set(SND_DEBRIS2, grains(0.15f, 1, 1800.0f, 0.02f, 82, 450.0f));
    set(SND_DEBRIS3, grains(0.15f, 1, 3500.0f, 0.012f, 83, 1100.0f));
    set(SND_RIFLE, rifle(91));
    set(SND_ROCKET_LAUNCH, whoosh(0.9f, 300.0f, 1800.0f, 1.0f, 0.2f, 92, 1.5f));
    // Realistic Soviet BM-21 Grad tube launch ("TSH-WHOOSH!" rail hiss + metallic thump + booster roar)
    {
        const int sr = 22050;
        const float dur = 1.45f;
        std::vector<float> s((size_t)(sr * dur), 0.0f);
        uint32_t st = 0xB2164A1u;
        auto rn = [&]() { st = st * 1664525u + 1013904223u; return ((st >> 8) & 0xFFFF) / 32767.5f - 1.0f; };
        float lp1 = 0.0f, lp2 = 0.0f;
        for (size_t i = 0; i < s.size(); ++i) {
            float t = (float)i / sr;
            float n = rn();
            // High-pressure tube hiss (0..0.18s)
            float hissEnv = std::exp(-t * 14.0f) * std::min(1.0f, t * 180.0f);
            float thump = std::sin(t * 2.0f * 3.14159f * (95.0f - t * 45.0f)) * std::exp(-t * 18.0f) * 0.75f;
            // Deep rocket motor pressure roar (0.04..1.45s)
            lp1 += 0.14f * (n - lp1);
            lp2 += 0.04f * (lp1 - lp2);
            float roarEnv = std::min(1.0f, t * 14.0f) * std::exp(-std::max(0.0f, t - 0.18f) * 2.4f);
            float crackle = (std::fabs(n) > 0.82f ? n * 0.45f : 0.0f) * roarEnv;
            s[i] = n * hissEnv * 0.55f + thump + (lp1 * 0.7f + lp2 * 1.6f) * roarEnv + crackle;
        }
        normalize(s, 0.95f);
        fadeEdges(s, 0.005f, 0.18f);
        set(SND_GRAD_LAUNCH, s);
    }
    // Realistic Multi-Stage ICBM Heavy Orbital Booster Launch Thunder (5.5s sub-bass crackle + shockwave roar)
    {
        const int sr = 22050;
        const float dur = 5.5f;
        std::vector<float> s((size_t)(sr * dur), 0.0f);
        uint32_t st = 0x1CB4999u;
        auto rn = [&]() { st = st * 1664525u + 1013904223u; return ((st >> 8) & 0xFFFF) / 32767.5f - 1.0f; };
        float lp1 = 0.0f, lp2 = 0.0f, lp3 = 0.0f;
        for (size_t i = 0; i < s.size(); ++i) {
            float t = (float)i / sr;
            float n = rn();
            lp1 += 0.09f * (n - lp1);
            lp2 += 0.025f * (lp1 - lp2);
            lp3 += 0.008f * (lp2 - lp3);
            float env = std::min(1.0f, t * 1.4f) * (t < 3.6f ? 1.0f : std::exp(-(t - 3.6f) * 1.1f));
            // Intense Mach-shock rocket crackle (distinctive Saturn V / Minuteman III acoustic snap!)
            float snap = (std::fabs(n) > 0.88f) ? (n * 1.35f) : 0.0f;
            float sub = std::sin(t * 2.0f * 3.14159f * (38.0f + 12.0f * std::sin(t * 2.3f))) * 0.55f;
            float rumble = (lp3 * 3.4f + lp2 * 2.1f + lp1 * 0.65f + sub + snap * 0.45f) * env;
            s[i] = std::tanh(rumble * 1.25f);
        }
        normalize(s, 0.98f);
        fadeEdges(s, 0.04f, 0.8f);
        set(SND_ICBM_LAUNCH, s);
    }
    set(SND_ROCKET_LOOP, noiseLoop(2.0f, 700.0f, 13.0f, 0.3f, 93, 0), true);
    set(SND_C4_PLACE, tone(0.08f, 1800.0f, 1500.0f, 0.02f, 0.4f, 94));
    set(SND_C4_BEEP, tone(0.1f, 2400.0f, 2400.0f, 0.08f, 0.0f, 95));
    set(SND_BALL_HIT, grains(1.2f, 6, 700.0f, 0.15f, 96, 120.0f));
    set(SND_BALL_WHOOSH, whoosh(0.8f, 200.0f, 600.0f, 0.3f, 1.0f, 97, 0));
    set(SND_CAR_LAUNCH, whoosh(0.5f, 150.0f, 700.0f, 1.0f, 0.3f, 98, 2.0f));
    set(SND_HAMMER, grains(0.3f, 2, 1300.0f, 0.03f, 99, 260.0f));
    set(SND_RELOAD, modal(0.35f, {1800, 2600}, {0.03f, 0.02f}, 100, 1.0f, 3));
    set(SND_EMPTY, modal(0.1f, {2200}, {0.01f}, 101, 1.0f, 1));
    set(SND_FIRE_LOOP, noiseLoop(4.0f, 600.0f, 0.7f, 0.5f, 102, 0.0015f), true);
    set(SND_FIRE_START, whoosh(0.7f, 200.0f, 900.0f, 0.2f, 1.0f, 103, 0));
    set(SND_SPLASH, splashSnd(104));
    set(SND_STEP1, grains(0.12f, 1, 700.0f, 0.02f, 111, 140.0f));
    set(SND_STEP2, grains(0.12f, 1, 800.0f, 0.02f, 112, 170.0f));
    set(SND_STEP3, grains(0.12f, 1, 650.0f, 0.02f, 113, 120.0f));
    set(SND_LAND, grains(0.3f, 2, 500.0f, 0.05f, 114, 90.0f));
    set(SND_WIND_LOOP, noiseLoop(12.0f, 380.0f, 0.09f, 0.6f, 121, 0), true);
    set(SND_OCEAN_LOOP, oceanLoop(122), true);
    set(SND_CITY_LOOP, noiseLoop(10.0f, 220.0f, 0.05f, 0.3f, 123, 0.0002f), true);
    set(SND_UI_CLICK, tone(0.05f, 1200.0f, 900.0f, 0.015f, 0.2f, 131));
    set(SND_UI_HOVER, tone(0.03f, 1800.0f, 1800.0f, 0.008f, 0.0f, 132));
    set(SND_UI_BACK, tone(0.07f, 800.0f, 500.0f, 0.02f, 0.2f, 133));
    // UI redesign feedback: a soft focus tick, a two-note confirmation, a short rising panel-open sweep
    set(SND_UI_NAV, tone(0.035f, 1400.0f, 1250.0f, 0.010f, 0.05f, 134));
    {
        std::vector<float> a = tone(0.09f, 880.0f, 880.0f, 0.030f, 0.0f, 135);
        std::vector<float> b = tone(0.14f, 1320.0f, 1320.0f, 0.050f, 0.0f, 136);
        std::vector<float> c(std::max(a.size(), a.size() / 2 + b.size()) + 1, 0.0f);
        for (size_t i = 0; i < a.size(); ++i) c[i] += a[i] * 0.8f;
        for (size_t i = 0; i < b.size(); ++i) c[i + a.size() / 2] += b[i];
        normalize(c, 0.7f);
        fadeEdges(c, 0.001f, 0.01f);
        set(SND_UI_CONFIRM, c);
    }
    set(SND_UI_OPEN, tone(0.10f, 500.0f, 1000.0f, 0.035f, 0.12f, 137));
    set(SND_PROP_LOOP, propLoop(141), true);
    set(SND_JET_LOOP, jetLoop(142), true);
    set(SND_AB_LOOP, noiseLoop(5.0f, 260.0f, 7.0f, 0.25f, 143, 0.004f), true);
    set(SND_AIRFLOW_LOOP, noiseLoop(8.0f, 1200.0f, 0.3f, 0.3f, 144, 0), true);
    set(SND_MG_SHOT, mgShot(145));
    set(SND_CANNON_LOOP, cannonLoop(146), true);
    set(SND_BOMB_WHISTLE, bombWhistle(147));
    set(SND_THUNDER_CRACK, thunderCrack(151));
    set(SND_THUNDER_ROLL, thunderRoll(152));
    set(SND_RAIN_LOOP, rainLoop(153), true);
    set(SND_RAIN_ROOF_LOOP, rainRoofLoop(154), true);
    set(SND_LIGHTNING_SIZZLE, lightningSizzle(155));
    set(SND_WAVE_CRASH, waveCrash(161));
    set(SND_WATERFALL_LOOP, waterfallLoop(162), true);
    set(SND_STRUCT_CREAK, structCreak(163, 110.0f, 1.6f));
    set(SND_STRUCT_GROAN, structCreak(164, 48.0f, 3.4f));

    // Load external encrypted F-16 Betty & RWR audio pack (.mbsin3)
    Mbsin3Archive f16Pack;
    if (!f16Pack.load("data/audio/f16_avionics.mbsin3", kRate)) {
        f16Pack.load("../data/audio/f16_avionics.mbsin3", kRate);
    }
    auto bindPack = [&](Snd id, const char* name) {
        if (const auto* d = f16Pack.find(name)) set(id, *d);
    };
    bindPack(SND_BETTY_PULL_UP,    "pull_up");
    bindPack(SND_BETTY_OVER_G,     "over_g");
    bindPack(SND_BETTY_G_LIMIT,    "g_over_limit");
    bindPack(SND_BETTY_AOA_OVER,   "aoa_over");
    bindPack(SND_BETTY_MAX_AOA,    "max_aoa");
    bindPack(SND_BETTY_MAX_SPEED,  "max_speed");
    bindPack(SND_BETTY_MIN_SPEED,  "min_speed");
    bindPack(SND_BETTY_BINGO_FUEL, "bingo_fuel");
    bindPack(SND_BETTY_BINGO,      "bingo");
    bindPack(SND_BETTY_GEAR_DOWN,  "gear_down");
    bindPack(SND_BETTY_GEAR_UP,    "gear_up");
    bindPack(SND_BETTY_WARNING,    "warning");
    bindPack(SND_BETTY_STALL_HORN, "stall_horn");
    bindPack(SND_RWR_SEARCH,       "rwr_search");
    bindPack(SND_RWR_LOCK,         "rwr_lock");
    bindPack(SND_RWR_LAUNCH,       "rwr_launch");
    if (const auto* d = f16Pack.find("aim9_growl")) set(SND_AIM9_GROWL, *d, true);
    if (const auto* d = f16Pack.find("aim9_lock"))  set(SND_AIM9_LOCK,  *d, true);

    // Load external encrypted real World & Combat SFX pack (data/audio/world_sfx.mbsin3)
    Mbsin3Archive worldPack;
    if (!worldPack.load("data/audio/world_sfx.mbsin3", kRate)) {
        worldPack.load("../data/audio/world_sfx.mbsin3", kRate);
    }
    auto bindWorld = [&](Snd id, const char* name, bool loopFlag = false) {
        if (const auto* d = worldPack.find(name)) set(id, *d, loopFlag);
    };
    bindWorld(SND_CANNON_LOOP,     "vulcan_loop",       true);
    bindWorld(SND_JET_LOOP,        "jet_loop",          true);
    bindWorld(SND_AB_LOOP,         "ab_loop",           true);
    bindWorld(SND_SONIC_BOOM,      "sonic_boom",        false);
    bindWorld(SND_AIM9_LAUNCH,     "aim9_launch",       false);
    bindWorld(SND_FLARE_POP,       "flare_pop",         false);
    bindWorld(SND_GBU_RELEASE,     "gbu_release",       false);
    bindWorld(SND_EXPLOSION_LARGE, "explosion_heavy",   false);
    bindWorld(SND_EXPLOSION_MEDIUM,"missile_explosion", false);
    bindWorld(SND_THUNDER_CRACK,   "thunder_real",      false);

    // Load external encrypted segmented menu music packs (split parts 1..N, or single menu_music.mbsin3)
    std::vector<Mbsin3Archive> menuPacks;
    for (int p = 1; p <= 8; ++p) {
        char rel1[64], rel2[64];
        std::snprintf(rel1, sizeof(rel1), "data/audio/menu_music_part%d.mbsin3", p);
        std::snprintf(rel2, sizeof(rel2), "../data/audio/menu_music_part%d.mbsin3", p);
        Mbsin3Archive arc;
        if (arc.load(rel1, kRate) || arc.load(rel2, kRate)) {
            menuPacks.push_back(std::move(arc));
        } else {
            break;
        }
    }
    if (menuPacks.empty()) {
        Mbsin3Archive single;
        if (single.load("data/audio/menu_music.mbsin3", kRate) ||
            single.load("../data/audio/menu_music.mbsin3", kRate)) {
            menuPacks.push_back(std::move(single));
        }
    }
    for (int i = 0; i < 64; ++i) {
        char nm[32];
        std::snprintf(nm, sizeof(nm), "menu_seg_%02d", i);
        const std::vector<float>* seg = nullptr;
        for (const auto& mp : menuPacks) {
            seg = mp.find(nm);
            if (seg) break;
        }
        if (!seg) break;
        if (!seg->empty()) menuMusicSegs_.push_back(*seg);
    }
}

Audio::Audio() {
    double t0 = nowSeconds();
    synthesize();
    voices_.resize(48);
    size_t bytes = 0;
    for (auto& s : bank_) bytes += s.data.size() * sizeof(float);
    logf("audio: %d sounds synthesised (%.1f MB) in %.2fs", (int)SND_COUNT, bytes / 1048576.0, nowSeconds() - t0);
}

Audio::~Audio() { stop(); }

AudioSceneRules audioSceneRules(AudioScene s) {
    //                        effects ambience ui     music  suspendWorld
    switch (s) {
    case AudioScene::MainMenu: return {0.0f, 0.0f, true, true, true};
    case AudioScene::Loading:  return {0.0f, 0.0f, true, false, true};
    case AudioScene::Gameplay: return {1.0f, 1.0f, true, false, false};
    case AudioScene::Paused:   return {0.0f, 0.35f, true, false, false};
    case AudioScene::Silent:
    default:                   return {0.0f, 0.0f, true, false, true};
    }
}

const char* audioSceneName(AudioScene s) {
    switch (s) {
    case AudioScene::Silent: return "Silent";
    case AudioScene::MainMenu: return "MainMenu";
    case AudioScene::Loading: return "Loading";
    case AudioScene::Gameplay: return "Gameplay";
    case AudioScene::Paused: return "Paused";
    default: return "?";
    }
}

bool Audio::admits(SndCat cat) const {
    switch (cat) {
    case SndCat::UI: return rules_.ui && !uiMuted_;
    case SndCat::Effects: return rules_.effects > 0.0f;
    case SndCat::Ambience: return rules_.ambience > 0.0f;
    }
    return false;
}

void Audio::setScene(AudioScene s) {
    if (s == scene_.load()) return;
    std::lock_guard<std::mutex> lk(mtx_);
    scene_ = s;
    rules_ = audioSceneRules(s);
    if (!rules_.suspendWorld) return;
    // Entering a scene without a world: nothing from the world may be heard from here on.
    //  - a one-shot that is already sounding fades out quickly; one that has not started yet
    //    (speed-of-sound delay, scheduled thunder) is dropped at once so it cannot fire later in the menu
    //  - a world loop (wind, ocean, rain, fire, engines) is suspended: it is no longer mixed and keeps
    //    its place, so its owner's handle stays valid and it simply resumes in the next world scene
    for (Voice& v : voices_) {
        if (!v.active) continue;
        if (v.cat == SndCat::UI) {
            // the menu has no looping interface sound; one left from the game (the AIM-9 seeker tone) ends here
            if (v.loop) { v.loop = false; v.fadeStep = -1.0f / (0.12f * kRate); }
            continue;
        }
        if (v.loop) continue;                      // suspended by the mixer while its layer gate is 0
        if (v.delay > 0) { v.active = false; continue; }
        v.fadeStep = -1.0f / (0.12f * kRate);
    }
}

void Audio::setMusicLevel(float level01, bool muted) {
    std::lock_guard<std::mutex> lk(mtx_);
    musicLevel_ = std::clamp(level01, 0.0f, 1.0f);
    musicMuted_ = muted;
}

void Audio::setUiMuted(bool muted) {
    std::lock_guard<std::mutex> lk(mtx_);
    uiMuted_ = muted;
}

bool Audio::voiceActive(uint32_t id) {
    if (id == 0) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    for (const Voice& v : voices_)
        if (v.active && v.id == id) return true;
    return false;
}

int Audio::activeVoices(SndCat cat) {
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (const Voice& v : voices_)
        if (v.active && v.cat == cat) ++n;
    return n;
}

void Audio::debugInstallMusic(std::vector<float> mono44k) {
    std::lock_guard<std::mutex> lk(mtx_);
    menuMusicSegs_.clear();
    menuMusicSegs_.push_back(std::move(mono44k));
    menuSegIdx_ = 0;
    menuSamplePos_ = 0;
}

void Audio::setVolumes(float master, float fx, float amb, float ui) {
    std::lock_guard<std::mutex> lk(mtx_);
    master_ = master;
    cat_[0] = fx; cat_[1] = amb; cat_[2] = ui;
}

void Audio::setListener(const Vec3& pos, const Vec3& fwd, const Vec3& up) {
    std::lock_guard<std::mutex> lk(mtx_);
    lpos_ = pos;
    lfwd_ = normalize(fwd);
    lright_ = normalize(cross(lfwd_, up));
}

Audio::Voice* Audio::alloc(float priority) {
    Voice* best = nullptr;
    for (Voice& v : voices_)
        if (!v.active) return &v;
    // steal the quietest non-looping voice if this one is louder
    float bestScore = priority;
    for (Voice& v : voices_) {
        if (v.loop) continue;
        float score = v.vol * v.fade;
        if (v.spatial) score /= 1.0f + length(v.p - lpos_) / std::max(1.0f, v.minDist);
        if (score < bestScore) { bestScore = score; best = &v; }
    }
    return best;
}

uint32_t Audio::play(Snd s, const Vec3& pos, float vol, float pitch, SndCat cat, float minDist) {
    if (s < 0 || s >= SND_COUNT) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!admits(cat)) return 0;
    float dist = length(pos - lpos_);
    Voice* v = alloc(vol / (1.0f + dist / std::max(1.0f, minDist)));
    if (!v) return 0;
    *v = Voice();
    v->id = nextId_++;
    v->snd = &bank_[s];
    v->pitch = pitch;
    v->vol = vol;
    v->p = pos;
    v->minDist = minDist;
    v->spatial = true;
    v->cat = cat;
    v->delay = (int)(std::max(0.0f, dist - 30.0f) / 343.0f * kRate);   // far explosions arrive late
    v->active = true;
    return v->id;
}

uint32_t Audio::playDelayed(Snd s, const Vec3& pos, float vol, float pitch, SndCat cat, float minDist, float delaySeconds) {
    if (s < 0 || s >= SND_COUNT) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!admits(cat)) return 0;
    float dist = length(pos - lpos_);
    // a scheduled sound must not be stolen before it starts: priority as if it were close
    Voice* v = alloc(vol * 2.0f / (1.0f + dist / std::max(1.0f, minDist * 4.0f)));
    if (!v) return 0;
    *v = Voice();
    v->id = nextId_++;
    v->snd = &bank_[s];
    v->pitch = pitch;
    v->vol = vol;
    v->p = pos;
    v->minDist = minDist;
    v->spatial = true;
    v->cat = cat;
    v->delay = (int)std::lround(std::max(0.0f, delaySeconds) * kRate);
    v->active = true;
    return v->id;
}

float Audio::voiceDelay(uint32_t id) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (Voice& v : voices_)
        if (v.active && v.id == id) return (float)v.delay / kRate;
    return 0.0f;
}

uint32_t Audio::play2D(Snd s, float vol, float pitch, SndCat cat) {
    if (s < 0 || s >= SND_COUNT) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!admits(cat)) return 0;
    Voice* v = alloc(vol * 4.0f);
    if (!v) return 0;
    *v = Voice();
    v->id = nextId_++;
    v->snd = &bank_[s];
    v->pitch = pitch;
    v->vol = vol;
    v->cat = cat;
    v->active = true;
    return v->id;
}

uint32_t Audio::loop(Snd s, const Vec3& pos, float vol, bool spatial, SndCat cat, float minDist) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (s < 0 || s >= SND_COUNT || !admits(cat)) return 0;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (!x.active) { v = &x; break; }
    if (!v) return 0;
    *v = Voice();
    v->id = nextId_++;
    v->snd = &bank_[s];
    v->vol = vol;
    v->p = pos;
    v->spatial = spatial;
    v->loop = true;
    v->cat = cat;
    v->minDist = minDist;
    v->active = true;
    v->fade = 0;
    v->fadeStep = 1.0f / (0.5f * kRate);
    return v->id;
}

void Audio::setVoice(uint32_t id, const Vec3& pos, float vol, float pitch) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (Voice& v : voices_)
        if (v.active && v.id == id) { v.p = pos; v.vol = vol; v.pitch = pitch; return; }
}

void Audio::stopVoice(uint32_t id, float fadeSeconds) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (Voice& v : voices_)
        if (v.active && v.id == id) { v.fadeStep = -1.0f / std::max(1.0f, fadeSeconds * kRate); v.loop = false; return; }
}

void Audio::mix(float* out, int frames) {
    std::memset(out, 0, sizeof(float) * frames * 2);
    std::lock_guard<std::mutex> lk(mtx_);
    // per-layer scene gates glide (0.25 s) so a scene change never clicks
    {
        const float step = (float)frames / (0.25f * kRate);      // linear: fully open / closed after 0.25 s
        auto glide = [&](float& g, float target) {
            if (g < target) g = std::min(target, g + step);
            else if (g > target) g = std::max(target, g - step);
        };
        glide(gateFx_, rules_.effects);
        glide(gateAmb_, rules_.ambience);
    }
    int active = 0;
    for (Voice& v : voices_) {
        if (!v.active) continue;
        ++active;
        // second layer of the scene rules: even a voice that slipped through is silent in a scene
        // that forbids its layer, and the interface layer obeys its own mute
        float layerGate = v.cat == SndCat::Effects ? gateFx_ : v.cat == SndCat::Ambience ? gateAmb_ : ((rules_.ui && !uiMuted_) ? 1.0f : 0.0f);
        // a held voice (its layer's gate is closed) is not mixed and does not advance: loops wait for
        // the next world scene, one-shots wait out a pause. A voice that is fading out still runs.
        if (layerGate <= 0.0f && v.cat != SndCat::UI && v.fadeStep >= 0.0f) continue;
        float gain = v.vol * cat_[(int)v.cat] * master_ * layerGate;
        float tl = 0.707f, tr = 0.707f, cutoff = 20000.0f;
        if (v.spatial) {
            Vec3 d = v.p - lpos_;
            float dist = length(d);
            float att = v.minDist / std::max(v.minDist, dist);
            att = att * att * 0.5f + att * 0.5f;          // between 1/d and 1/d^2
            gain *= att;
            float pan = dist > 0.5f ? dot(d / dist, lright_) : 0.0f;
            float ang = (pan + 1.0f) * 0.25f * 3.14159265f;
            tl = std::cos(ang);
            tr = std::sin(ang);
            cutoff = std::max(500.0f, 20000.0f / (1.0f + dist / 120.0f));   // air absorbs highs
        }
        float a = 1.0f - std::exp(-6.2831853f * cutoff / kRate);
        const std::vector<float>& d = v.snd->data;
        const size_t n = d.size();
        for (int i = 0; i < frames; ++i) {
            if (v.delay > 0) { --v.delay; continue; }
            size_t i0 = (size_t)v.pos;
            if (i0 + 1 >= n) {
                if (v.loop) { v.pos -= (double)(n - 1); i0 = (size_t)v.pos; }
                else { v.active = false; break; }
            }
            float f = (float)(v.pos - (double)i0);
            float s = d[i0] + (d[std::min(i0 + 1, n - 1)] - d[i0]) * f;
            v.lp += (s - v.lp) * a;
            v.fade = std::clamp(v.fade + v.fadeStep, 0.0f, 1.0f);
            if (v.fadeStep < 0 && v.fade <= 0) { v.active = false; break; }
            // smooth gain changes (no zipper noise)
            v.gl += (gain * tl - v.gl) * 0.002f;
            v.gr += (gain * tr - v.gr) * 0.002f;
            out[i * 2] += v.lp * v.gl * v.fade;
            out[i * 2 + 1] += v.lp * v.gr * v.fade;
            v.pos += v.pitch;
        }
    }
    {
        // menu music: its own bus (master x music level), allowed only by the scene rules
        const float target = (rules_.music && !musicMuted_) ? musicLevel_ : 0.0f;
        if (menuMusicSegs_.empty() || (target <= 0.0f && menuMusicGain_ <= 0.0002f)) {
            if (target <= 0.0f) { menuMusicGain_ = 0.0f; musicPlaying_ = false; }
        } else {
            const float step = 1.0f / (1.2f * kRate);
            const float busGain = master_;
            if (!musicPlaying_) { menuSegIdx_ = 0; menuSamplePos_ = 0; musicPlaying_ = true; }   // restart the track after silence
            for (int i = 0; i < frames; ++i) {
                if (menuMusicGain_ < target) menuMusicGain_ = std::min(target, menuMusicGain_ + step);
                else if (menuMusicGain_ > target) menuMusicGain_ = std::max(target, menuMusicGain_ - step);
                if (menuMusicGain_ <= 0.0001f && target <= 0.0f) continue;
                const auto& seg = menuMusicSegs_[menuSegIdx_];
                float sm = seg[menuSamplePos_];
                if (++menuSamplePos_ >= seg.size()) {
                    menuSamplePos_ = 0;
                    menuSegIdx_ = (menuSegIdx_ + 1) % menuMusicSegs_.size();
                }
                float g = sm * menuMusicGain_ * busGain;
                out[i * 2] += g;
                out[i * 2 + 1] += g;
            }
        }
    }
    active_ = active;
    if (muted_) std::memset(out, 0, sizeof(float) * frames * 2);
    // soft clip
    for (int i = 0; i < frames * 2; ++i) {
        float x = out[i];
        out[i] = x / (1.0f + std::fabs(x) * 0.6f);
    }
}

// ----------------------------------------------------------------- backend --
#ifdef _WIN32
bool Audio::start() {
    if (running_) return true;
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = kRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = kRate * 4;
    HWAVEOUT h = nullptr;
    if (waveOutOpen(&h, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        logf("audio: waveOutOpen failed, running silent");
        return false;
    }
    device_ = h;
    quit_ = false;
    running_ = true;
    thread_ = std::thread([this] { backendLoop(); });
    return true;
}

void Audio::backendLoop() {
    HWAVEOUT h = (HWAVEOUT)device_;
    const int kBuffers = 4, kFrames = 1024;
    std::vector<int16_t> pcm[kBuffers];
    WAVEHDR hdr[kBuffers];
    std::vector<float> mixBuf(kFrames * 2);
    for (int i = 0; i < kBuffers; ++i) {
        pcm[i].assign(kFrames * 2, 0);
        std::memset(&hdr[i], 0, sizeof(WAVEHDR));
        hdr[i].lpData = (LPSTR)pcm[i].data();
        hdr[i].dwBufferLength = kFrames * 4;
        waveOutPrepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        hdr[i].dwFlags |= WHDR_DONE;
    }
    while (!quit_) {
        bool wrote = false;
        for (int i = 0; i < kBuffers; ++i) {
            if (!(hdr[i].dwFlags & WHDR_DONE)) continue;
            mix(mixBuf.data(), kFrames);
            for (int k = 0; k < kFrames * 2; ++k)
                pcm[i][k] = (int16_t)std::lround(std::clamp(mixBuf[k], -1.0f, 1.0f) * 32000.0f);
            hdr[i].dwFlags &= ~WHDR_DONE;
            waveOutWrite(h, &hdr[i], sizeof(WAVEHDR));
            wrote = true;
        }
        if (!wrote) std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    waveOutReset(h);
    for (int i = 0; i < kBuffers; ++i) waveOutUnprepareHeader(h, &hdr[i], sizeof(WAVEHDR));
    waveOutClose(h);
}

void Audio::stop() {
    if (!running_) return;
    quit_ = true;
    if (thread_.joinable()) thread_.join();
    running_ = false;
    device_ = nullptr;
}
#else
bool Audio::start() { return false; }   // no audio backend on this platform (tests / headless)
void Audio::backendLoop() {}
void Audio::stop() {}
#endif

}  // namespace ag
