// The Chaos shape's motion: the Lorenz system (sigma 10, rho 28, beta 8/3) integrated with classic RK4.
// Step size: RK4 at dt 0.01 is the usual stable choice for Lorenz (e.g. MathWorks answers 360751); ours is under
// half that, so any rate stays far inside RK4's stability region.
#include <algorithm>
#include <cmath>

#include "audio/synth/lfo.h"

namespace subsynth {

namespace {
constexpr double SIGMA = 10, RHO = 28, BETA = 8.0 / 3.0;
constexpr double LONGEST_STEP = 0.004;  // attractor time per RK4 step

// the Lorenz system's velocity at a point
void lorenzVelocity(double x, double y, double z, double& velocityX, double& velocityY, double& velocityZ) {
    velocityX = SIGMA * (y - x), velocityY = x * (RHO - z) - y, velocityZ = x * y - BETA * z;
}
}  // namespace

// moves the point on by attractorTime in RK4 steps of at most LONGEST_STEP
void stepLorenzAttractor(double& x, double& y, double& z, double attractorTime) {
    if (!(attractorTime > 0)) return;  // NaN, negative or none: stays put
    const int steps = (int)std::ceil(attractorTime / LONGEST_STEP);
    const double step = attractorTime / steps;
    for (int i = 0; i < steps; i++) {
        double k1x, k1y, k1z, k2x, k2y, k2z, k3x, k3y, k3z, k4x, k4y, k4z;
        lorenzVelocity(x, y, z, k1x, k1y, k1z);
        lorenzVelocity(x + step / 2 * k1x, y + step / 2 * k1y, z + step / 2 * k1z, k2x, k2y, k2z);
        lorenzVelocity(x + step / 2 * k2x, y + step / 2 * k2y, z + step / 2 * k2z, k3x, k3y, k3z);
        lorenzVelocity(x + step * k3x, y + step * k3y, z + step * k3z, k4x, k4y, k4z);
        x += step / 6 * (k1x + 2 * k2x + 2 * k3x + k4x);
        y += step / 6 * (k1y + 2 * k2y + 2 * k3y + k4y);
        z += step / 6 * (k1z + 2 * k2z + 2 * k3z + k4z);
    }
}

}  // namespace subsynth
