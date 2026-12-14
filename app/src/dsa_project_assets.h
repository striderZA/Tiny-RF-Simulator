#pragma once

#include "digital_step_attenuator_engine.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>

namespace dsa_project {
using Assets = std::map<std::string, std::shared_ptr<const DsaTouchstoneAsset>>;
inline constexpr std::string_view kHex = "0123456789abcdef";

inline std::string encode(const std::string &bytes) {
    std::string encoded(bytes.size() * 2, '\0');
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        encoded[2 * i] = kHex[byte >> 4];
        encoded[2 * i + 1] = kHex[byte & 15];
    }
    return encoded;
}

inline std::string decode(const std::string &text) {
    if (text.size() % 2 != 0 || text.size() > 512ULL * 1024 * 1024)
        throw std::runtime_error("Invalid measured DSA asset length");
    std::string bytes(text.size() / 2, '\0');
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto hi = kHex.find(text[2 * i]);
        const auto lo = kHex.find(text[2 * i + 1]);
        if (hi == kHex.npos || lo == kHex.npos)
            throw std::runtime_error("Invalid measured DSA asset encoding");
        bytes[i] = static_cast<char>((hi << 4) | lo);
    }
    return bytes;
}

template <typename Visit> void visitStates(const nlohmann::json &graph, Visit visit) {
    const auto components = graph.find("components");
    if (components == graph.end() || !components->is_array())
        return;
    for (const auto &component : *components) {
        if (!component.is_object() || !component.contains("params"))
            continue;
        const auto &params = component["params"];
        if (params.contains("sparam_states") &&
            component.value("type", "") == "DigitalStepAttenuator")
            throw std::runtime_error("Path-only DSA mappings must be imported as measured assets");
        if (!params.contains("measured_states"))
            continue;
        if (component.value("type", "") != "DigitalStepAttenuator")
            throw std::runtime_error("Measured states require a digital step attenuator");
        visit(params);
    }
}

inline std::shared_ptr<const DigitalStepAttenuatorEngine::StateTable>
resolve(const nlohmann::json &params, const Assets &assets) {
    using Table = DigitalStepAttenuatorEngine::StateTable;
    const auto &rows = params.at("measured_states");
    const auto &bits = params.at("bit_depth");
    if (!rows.is_array() || rows.empty() || !bits.is_number_integer() || bits.get<double>() < 1 ||
        bits.get<double>() > DigitalStepAttenuatorEngine::MAX_BIT_DEPTH)
        throw std::runtime_error("Invalid measured DSA state table or bit depth");
    const int max_code = (1 << bits.get<int>()) - 1;
    const auto selectable = [max_code](const nlohmann::json &code) {
        return code.is_number_integer() && code.get<double>() >= 0 &&
               code.get<double>() <= max_code;
    };
    if (!selectable(params.at("code")))
        throw std::runtime_error("Invalid selected measured DSA code");
    auto table = std::make_shared<Table>();
    for (const auto &row : rows) {
        const auto &code = row.at("code");
        if (!selectable(code))
            throw std::runtime_error("Invalid measured DSA code " + code.dump());
        const auto &id = row.at("asset").get_ref<const std::string &>();
        const auto asset = assets.find(id);
        if (asset == assets.end())
            throw std::runtime_error("Missing measured DSA asset " + id + " for code " +
                                     code.dump());
        if (!table->entries
                 .emplace(code.get<int>(), Table::Entry{asset->second, row.value("source", "")})
                 .second)
            throw std::runtime_error("Duplicate measured DSA code " + code.dump());
    }
    return table;
}

inline Assets load(const nlohmann::json &encoded, const Assets *cache) {
    if (!encoded.is_object())
        throw std::runtime_error("Measured DSA asset table must be an object");
    Assets result;
    for (const auto &[id, value] : encoded.items()) {
        auto bytes = decode(value.get_ref<const std::string &>());
        if (cache) {
            const auto cached = cache->find(id);
            if (cached != cache->end() && cached->second->bytes == bytes) {
                result.emplace(id, cached->second);
                continue;
            }
        }
        auto asset = DsaTouchstoneAsset::parse(std::move(bytes), "project-asset.s2p");
        if (!asset || asset->data.fileSha256() != id)
            throw std::runtime_error("Invalid measured DSA asset " + id);
        result.emplace(id, std::move(asset));
    }
    return result;
}
} // namespace dsa_project
