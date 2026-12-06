// CMA-ES (cma_es.h), following Hansen's tutorial's purecmaes step by step; the names are the tutorial's.
#include "ai/recreate/cma_es.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace ai {

// the tutorial's default strategy parameters (Table 1)
CmaEs::CmaEs(const std::vector<double>& mean, double sigma, int population, uint32_t seed)
    : n_((int)mean.size()), mean_(mean), sigma_(sigma), random_(seed) {
    const double n = n_;
    lambda_ = population > 0 ? population : 4 + (int)std::floor(3 * std::log(n));
    mu_ = lambda_ / 2;
    for (int i = 0; i < mu_; i++) weights_.push_back(std::log(lambda_ / 2.0 + 0.5) - std::log(i + 1.0));
    const double sum = std::accumulate(weights_.begin(), weights_.end(), 0.0);
    double squares = 0;
    for (double& w : weights_) w /= sum, squares += w * w;
    muEffective_ = 1 / squares;
    cC_ = (4 + muEffective_ / n) / (n + 4 + 2 * muEffective_ / n);
    cSigma_ = (muEffective_ + 2) / (n + muEffective_ + 5);
    c1_ = 2 / ((n + 1.3) * (n + 1.3) + muEffective_);
    cMu_ = std::min(1 - c1_, 2 * (muEffective_ - 2 + 1 / muEffective_) / ((n + 2) * (n + 2) + muEffective_));
    dSigma_ = 1 + 2 * std::max(0.0, std::sqrt((muEffective_ - 1) / (n + 1)) - 1) + cSigma_;
    chiN_ = std::sqrt(n) * (1 - 1 / (4 * n) + 1 / (21 * n * n));
    pathSigma_.assign((size_t)n_, 0), pathC_.assign((size_t)n_, 0), eigenvalueRoots_.assign((size_t)n_, 1);
    covariance_.assign((size_t)n_, std::vector<double>((size_t)n_, 0));
    for (int i = 0; i < n_; i++) covariance_[(size_t)i][(size_t)i] = 1;
    eigenvectors_ = invSqrtCovariance_ = covariance_;
}

// x_k = m + σ·B·(D ⊙ z_k), z_k standard normal
const std::vector<std::vector<double>>& CmaEs::ask() {
    std::normal_distribution<double> normal(0, 1);
    points_.assign((size_t)lambda_, std::vector<double>((size_t)n_));
    for (auto& x : points_) {
        std::vector<double> scaled((size_t)n_);
        for (int i = 0; i < n_; i++) scaled[(size_t)i] = eigenvalueRoots_[(size_t)i] * normal(random_);
        for (int i = 0; i < n_; i++) {
            double step = 0;
            for (int j = 0; j < n_; j++) step += eigenvectors_[(size_t)i][(size_t)j] * scaled[(size_t)j];
            x[(size_t)i] = mean_[(size_t)i] + sigma_ * step;
        }
    }
    return points_;
}

// recombination, the two evolution paths, the covariance's rank-one and rank-μ updates, the step size
void CmaEs::tell(const std::vector<double>& costs) {
    std::vector<int> order((size_t)lambda_);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return costs[(size_t)a] < costs[(size_t)b]; });
    evaluations_ += lambda_;
    const std::vector<double> old = mean_;
    for (int i = 0; i < n_; i++) {
        mean_[(size_t)i] = 0;
        for (int k = 0; k < mu_; k++) mean_[(size_t)i] += weights_[(size_t)k] * points_[(size_t)order[(size_t)k]][(size_t)i];
    }
    std::vector<double> shift((size_t)n_);
    for (int i = 0; i < n_; i++) shift[(size_t)i] = (mean_[(size_t)i] - old[(size_t)i]) / sigma_;
    double pathLength = 0;
    for (int i = 0; i < n_; i++) {
        double whitened = 0;
        for (int j = 0; j < n_; j++) whitened += invSqrtCovariance_[(size_t)i][(size_t)j] * shift[(size_t)j];
        pathSigma_[(size_t)i] = (1 - cSigma_) * pathSigma_[(size_t)i] + std::sqrt(cSigma_ * (2 - cSigma_) * muEffective_) * whitened;
        pathLength += pathSigma_[(size_t)i] * pathSigma_[(size_t)i];
    }
    pathLength = std::sqrt(pathLength);
    const bool hSigma = pathLength / std::sqrt(1 - std::pow(1 - cSigma_, 2.0 * evaluations_ / lambda_)) / chiN_ < 1.4 + 2.0 / (n_ + 1);
    for (int i = 0; i < n_; i++)
        pathC_[(size_t)i] = (1 - cC_) * pathC_[(size_t)i] + (hSigma ? std::sqrt(cC_ * (2 - cC_) * muEffective_) : 0) * shift[(size_t)i];
    for (int i = 0; i < n_; i++)
        for (int j = 0; j <= i; j++) {
            double rankMu = 0;
            for (int k = 0; k < mu_; k++) {
                const std::vector<double>& x = points_[(size_t)order[(size_t)k]];
                rankMu += weights_[(size_t)k] * (x[(size_t)i] - old[(size_t)i]) * (x[(size_t)j] - old[(size_t)j]) / (sigma_ * sigma_);
            }
            double& c = covariance_[(size_t)i][(size_t)j];
            c = (1 - c1_ - cMu_) * c +
                c1_ * (pathC_[(size_t)i] * pathC_[(size_t)j] + (hSigma ? 0 : cC_ * (2 - cC_) * c)) + cMu_ * rankMu;
            covariance_[(size_t)j][(size_t)i] = c;
        }
    sigma_ *= std::exp((cSigma_ / dSigma_) * (pathLength / chiN_ - 1));
    if (evaluations_ - eigenEvaluation_ > lambda_ / (c1_ + cMu_) / n_ / 10) decompose();
}

// B and D from C, and C^(-1/2) = B·D⁻¹·Bᵀ
void CmaEs::decompose() {
    eigenEvaluation_ = evaluations_;
    std::vector<double> values;
    symmetricEigen(covariance_, values, eigenvectors_);
    for (int i = 0; i < n_; i++) eigenvalueRoots_[(size_t)i] = std::sqrt(std::max(values[(size_t)i], 1e-20));
    for (int i = 0; i < n_; i++)
        for (int j = 0; j < n_; j++) {
            double sum = 0;
            for (int k = 0; k < n_; k++)
                sum += eigenvectors_[(size_t)i][(size_t)k] * eigenvectors_[(size_t)j][(size_t)k] / eigenvalueRoots_[(size_t)k];
            invSqrtCovariance_[(size_t)i][(size_t)j] = sum;
        }
}

// rotations zeroing each off-diagonal value in turn, until they are all negligible (Numerical Recipes' "jacobi")
void symmetricEigen(std::vector<std::vector<double>> a, std::vector<double>& values, std::vector<std::vector<double>>& vectors) {
    const size_t n = a.size();
    vectors.assign(n, std::vector<double>(n, 0));
    for (size_t i = 0; i < n; i++) vectors[i][i] = 1;
    for (int sweep = 0; sweep < 100; sweep++) {
        double off = 0;
        for (size_t p = 0; p < n; p++)
            for (size_t q = p + 1; q < n; q++) off += a[p][q] * a[p][q];
        if (off < 1e-24) break;
        for (size_t p = 0; p < n; p++)
            for (size_t q = p + 1; q < n; q++) {
                if (std::fabs(a[p][q]) < 1e-300) continue;
                const double theta = (a[q][q] - a[p][p]) / (2 * a[p][q]);
                const double t = (theta >= 0 ? 1 : -1) / (std::fabs(theta) + std::sqrt(theta * theta + 1));
                const double c = 1 / std::sqrt(t * t + 1), s = t * c;
                for (size_t k = 0; k < n; k++) {  // A ← A·J, then Jᵀ·A
                    const double kp = a[k][p], kq = a[k][q];
                    a[k][p] = c * kp - s * kq, a[k][q] = s * kp + c * kq;
                }
                for (size_t k = 0; k < n; k++) {
                    const double pk = a[p][k], qk = a[q][k];
                    a[p][k] = c * pk - s * qk, a[q][k] = s * pk + c * qk;
                }
                for (size_t k = 0; k < n; k++) {
                    const double kp = vectors[k][p], kq = vectors[k][q];
                    vectors[k][p] = c * kp - s * kq, vectors[k][q] = s * kp + c * kq;
                }
            }
    }
    values.resize(n);
    for (size_t i = 0; i < n; i++) values[i] = a[i][i];
}

}  // namespace ai
