// Network weight files and checkpoints (network_file.h).
#include "ai/nn/network_file.h"

#include <cstring>

#include "core/util.h"

namespace nn {

namespace {
// the tensors a file holds, in order: each parameter's value (and its moments in a checkpoint)
std::vector<Tensor*> storedTensors(Network& network, bool withMoments) {
    std::vector<Tensor*> tensors;
    for (Parameter* p : network.parameters()) {
        tensors.push_back(&p->value);
        if (withMoments) tensors.push_back(&p->firstMoment), tensors.push_back(&p->secondMoment);
    }
    return tensors;
}
}  // namespace

bool saveNetwork(const std::string& path, const std::string& model, Network& network, const Adam* optimizer,
                 const Json& notes, std::string& error) {
    Json header = Json::object();
    header.set("format", NETWORK_FORMAT), header.set("version", NETWORK_FILE_VERSION), header.set("model", model);
    Json parameters = Json::array();
    for (Parameter* p : network.parameters()) {
        Json shape = Json::array();
        for (int d : p->value.shape) shape.push(d);
        parameters.push(Json::object({{"name", p->name}, {"shape", shape}}));
    }
    header.set("parameters", parameters);
    if (optimizer) header.set("optimizer", Json::object({{"steps", optimizer->steps}, {"rate", optimizer->rate}}));
    header.set("notes", notes);
    std::string data = header.dump() + "\n";
    for (Tensor* t : storedTensors(network, optimizer != nullptr)) {
        std::vector<float> values = t->values();
        data.append((const char*)values.data(), values.size() * sizeof(float));  // (x86 and ARM: little-endian)
    }
    if (!util::writeFile(path, data)) {
        error = "could not write " + path;
        return false;
    }
    return true;
}

bool loadNetwork(const std::string& path, const std::string& model, Network& network, Adam* optimizer, Json* notes,
                 std::string& error) {
    std::string data;
    if (!util::readFile(path, data)) return error = "could not read " + path, false;
    const size_t lineEnd = data.find('\n');
    Json header = Json::parse(data.substr(0, lineEnd == std::string::npos ? 0 : lineEnd), &error);
    if (header.str("format") != NETWORK_FORMAT || header.integer("version", 0) != NETWORK_FILE_VERSION)
        return error = path + " is not an Exbit network file of version " + std::to_string(NETWORK_FILE_VERSION), false;
    if (header.str("model") != model) return error = path + " holds a " + header.str("model") + ", not a " + model, false;
    std::vector<Parameter*> parameters = network.parameters();
    const Json& listed = header["parameters"];
    if (listed.size() != parameters.size()) return error = path + ": another make of network", false;
    for (size_t i = 0; i < parameters.size(); i++) {
        Json shape = Json::array();
        for (int d : parameters[i]->value.shape) shape.push(d);
        if (listed[i].str("name") != parameters[i]->name || !(listed[i]["shape"] == shape))
            return error = path + ": parameter " + listed[i].str("name") + " differs from " + parameters[i]->name, false;
    }
    const bool withMoments = header.has("optimizer") && optimizer;
    std::vector<Tensor*> tensors = storedTensors(network, header.has("optimizer"));
    size_t needed = 0;
    for (Tensor* t : tensors) needed += t->size() * sizeof(float);
    if (data.size() - lineEnd - 1 != needed) return error = path + " is cut short or too long", false;
    const char* at = data.data() + lineEnd + 1;
    for (size_t i = 0; i < tensors.size(); i++) {
        std::vector<float> values(tensors[i]->size());
        std::memcpy(values.data(), at, values.size() * sizeof(float));
        at += values.size() * sizeof(float);
        // (a checkpoint's moments are skipped when no optimiser wants them)
        if (withMoments || !header.has("optimizer") || i % 3 == 0) tensors[i]->setValues(values);
    }
    if (withMoments) optimizer->steps = header["optimizer"].integer("steps", 0);
    if (notes) *notes = header["notes"];
    return true;
}

}  // namespace nn
