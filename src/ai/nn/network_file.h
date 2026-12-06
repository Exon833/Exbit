// A network's weights in a file (data/ai/*.exbitnn, and checkpoints while training). The format: one line of JSON,
//   {"format": "exbit-network", "version": 1, "model": "<name>", "parameters": [{"name", "shape"}…],
//    "optimizer": {"steps", "rate"} (checkpoints only), "notes": {…anything…}}
// then a newline, then every parameter's values as 32-bit little-endian floats, in the order listed (a checkpoint:
// each parameter's value, then its two Adam moments). Loading checks the model, the names and the shapes, and
// changes nothing when any of them differs.
#pragma once
#include <string>

#include "ai/nn/layers.h"
#include "core/json.h"

namespace nn {

constexpr const char* NETWORK_FORMAT = "exbit-network";
constexpr int NETWORK_FILE_VERSION = 1;

// save the parameters (with the optimiser's state when `optimizer` is given: a checkpoint); error says why not
bool saveNetwork(const std::string& path, const std::string& model, Network& network, const Adam* optimizer,
                 const Json& notes, std::string& error);
// load into a network of the same make (and the optimiser's state, when the file has it and `optimizer` is given);
// `notes` gets the file's notes
bool loadNetwork(const std::string& path, const std::string& model, Network& network, Adam* optimizer, Json* notes,
                 std::string& error);

}  // namespace nn
