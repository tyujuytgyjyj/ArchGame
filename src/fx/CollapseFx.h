#pragma once
// How a structural collapse is felt and seen: dust and camera rumble from the energy it releases.
// Pure functions (no state), shared by the game and the collapse test.
#include <algorithm>
#include <cmath>

namespace ag {
namespace collapsefx {

// Energy scale: 1e5 J is a 1 t piece falling ~10 m.
inline float energyScale(float energyJ) { return std::cbrt(std::max(0.0f, energyJ) / 1.0e5f); }

// Dust cloud size parameter for Particles::collapseDust (metres of cloud radius ~ 0.6x). The
// fractured surface - and so the dust - grows with the energy dissipated; spread through a cloud
// whose volume holds it, the cloud's size grows like E^(1/3).
inline float dustSize(float energyJ) { return std::clamp(6.0f * energyScale(energyJ), 4.0f, 140.0f); }

// Dust particles for that cloud (before the user's effects-quality scaling).
inline int dustParticles(float energyJ) { return std::clamp(10 + (int)(9.0f * energyScale(energyJ)), 10, 240); }

// Camera trauma from a collapse at a distance. Ground shaking grows with the energy released
// (amplitude ~ E^(1/4)), spreads as surface waves (~1/sqrt(r)) and is damped by the ground.
inline float rumble(float energyJ, float distM) {
    float a = 0.1f * std::pow(std::max(0.0f, energyJ) / 1.0e6f, 0.25f);   // at 10 m
    float d = std::max(10.0f, distM);
    return std::clamp(a * std::sqrt(10.0f / d) * std::exp(-d / 600.0f), 0.0f, 0.8f);
}

// How long the ground keeps rumbling: a heavier mass takes longer to come to rest.
inline float rumbleSeconds(float massKg) {
    return std::clamp(0.5f + 0.5f * std::log10(std::max(1.0f, massKg / 1000.0f)), 0.4f, 3.5f);
}

}  // namespace collapsefx
}  // namespace ag
