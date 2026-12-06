// CMA-ES, the covariance matrix adaptation evolution strategy: a gradient-free search (Exbit's synth can't be
// differentiated) that samples a population around a mean, moves the mean towards the best of them and reshapes its
// sampling (a covariance matrix and a step size) along the directions that paid off. As Hansen's "The CMA Evolution
// Strategy: A Tutorial" (arXiv 1604.00772) and its purecmaes reference code: weighted recombination, cumulative
// step-size adaptation, rank-one and rank-μ updates, the eigendecomposition refreshed every few generations (here by
// Jacobi rotations). Ask for a population, score it (lower is better), tell the scores back.
#pragma once
#include <cstdint>
#include <random>
#include <vector>

namespace ai {

class CmaEs {
public:
    // start at `mean` with step size `sigma`; population 0: the usual 4 + ⌊3 ln n⌋
    CmaEs(const std::vector<double>& mean, double sigma, int population, uint32_t seed);
    // the next population's points
    const std::vector<std::vector<double>>& ask();
    // their costs, in the order asked
    void tell(const std::vector<double>& costs);
    const std::vector<double>& mean() const { return mean_; }
    double sigma() const { return sigma_; }
    int population() const { return lambda_; }

private:
    int n_, lambda_, mu_;
    std::vector<double> weights_, mean_, pathSigma_, pathC_, eigenvalueRoots_;
    std::vector<std::vector<double>> covariance_, eigenvectors_, invSqrtCovariance_, points_;
    double sigma_, muEffective_, cSigma_, dSigma_, cC_, c1_, cMu_, chiN_;
    int evaluations_ = 0, eigenEvaluation_ = 0;
    std::mt19937 random_;
    void decompose();
};

// a symmetric matrix's eigenvalues and eigenvectors (each a column of `vectors`), by cyclic Jacobi rotations
void symmetricEigen(std::vector<std::vector<double>> matrix, std::vector<double>& values, std::vector<std::vector<double>>& vectors);

}  // namespace ai
