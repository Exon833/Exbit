// The patch encoder: a small convolutional network that hears a note (its log-mel features, ai/data/
// training_examples.h) and guesses the synth settings that made it (a vector of note_patch_space.h), the first guess
// the recreation's search (note_recreation.h) starts from.
//
//   log-mel 64×64 → 4 × [conv 3×3 stride 2, GELU] (16, 32, 64, 64 filters) → flatten 1024 → dense 128 → GELU
//   → dense NOTE_DIMENSIONS → sigmoid (each 0…1)
//
// Trained on Exbit's own renders only (`exbit --train patch-encoder`, trainingCommand()), with Adam on the
// mean-squared error against the true vectors, on the GPU when there is one. The weights the program ships:
// data/ai/patch-encoder.exbitnn; one trained by the user (the default --out: <data>/ai/) is used first.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ai/nn/layers.h"

namespace ai {

constexpr const char* PATCH_ENCODER_MODEL = "patch-encoder";
constexpr const char* PATCH_ENCODER_FILE = "patch-encoder.exbitnn";

// the network, its weights drawn from the seed
void buildPatchEncoder(nn::Network& network, gpu::Device* device, unsigned seed);
// the weights used: the user's own trained ones if they load, else the shipped ones ("" when there are none)
std::string patchEncoderPath();
// the user's own: <data>/ai/patch-encoder.exbitnn
std::string userPatchEncoderPath();

// the encoder's guess for a sound's features (logMelFeatures); false (and why) when it has no weights: the search
// then starts from the middle of every range
bool guessNoteVector(const std::vector<float>& features, gpu::Device* device, std::vector<float>& guess, std::string& why);

struct EncoderTraining {
    int steps = 20000;            // in all (a resumed run carries on to this)
    int batch = 64;
    float rate = 1e-3f;           // Adam's, falling along a cosine to a tenth of it at the last step
    double minutes = 0;           // stop (checkpointed) after this long; 0: no limit
    bool resume = false;          // carry on from the checkpoint (<out>.checkpoint)
    std::string out;              // the weights' file ("": the user's own, userPatchEncoderPath())
    gpu::Device* device = nullptr;
    // after every logged step: (step, training loss, validation loss or -1); false: stop
    std::function<bool(int, double, double)> progress;
};
// train; false (and why) when it could not; the last validation loss in `validationLoss`
bool trainPatchEncoder(const EncoderTraining& options, double& validationLoss, std::string& error);
// exbit --train patch-encoder [--steps N] [--batch N] [--rate R] [--minutes M] [--resume] [--out file] [--cpu]
int trainingCommand(const std::vector<std::string>& arguments);

}  // namespace ai
