#include "component_clipboard.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>

namespace component_clipboard {
namespace {

using Json = nlohmann::json;

bool readInt(const Json &value, int &out) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return false;
        out = static_cast<int>(number);
        return true;
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max())
            return false;
        out = static_cast<int>(number);
        return true;
    }
    return false;
}

bool readFloat(const Json &value, float &out) {
    if (!value.is_number())
        return false;
    const double number = value.get<double>();
    if (!std::isfinite(number))
        return false;
    out = static_cast<float>(number);
    return std::isfinite(out);
}

bool readOptionalInt(const Json &object, const char *key, int &out) {
    const auto found = object.find(key);
    if (found == object.end())
        return true;
    return readInt(*found, out);
}

bool readStringMap(const Json &value, Json &out) {
    if (!value.is_object())
        return false;
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (!it.value().is_string())
            return false;
        out[it.key()] = it.value();
    }
    return true;
}

bool fail(std::string &error, const char *message) {
    error = message;
    return false;
}

} // namespace

std::string serialize(const Payload &payload) {
    Json root;
    root["format"] = kFormat;
    root["version"] = kVersion;
    Json components = Json::array();
    for (const Component &component : payload.components) {
        Json entry;
        entry["type"] = component.type_name;
        entry["params"] = component.params.is_object() ? component.params : Json::object();
        if (component.file_state.is_object() && !component.file_state.empty())
            entry["file_state"] = component.file_state;
        entry["pos"] = Json{{"x", component.position.x}, {"y", component.position.y}};
        if (!component.part_number.empty())
            entry["part_number"] = component.part_number;
        if (component.rotation_quarters != 0)
            entry["rot"] = component.rotation_quarters;
        if (component.footprint_rotation_quarters != 0)
            entry["footprint_rot"] = component.footprint_rotation_quarters;
        if (component.measured_assets.is_object() && !component.measured_assets.empty())
            entry["measured_assets"] = component.measured_assets;
        components.push_back(std::move(entry));
    }
    root["components"] = std::move(components);

    Json links = Json::array();
    for (const Link &link : payload.links) {
        links.push_back(Json{{"from", link.from},
                             {"from_port", link.from_port},
                             {"to", link.to},
                             {"to_port", link.to_port}});
    }
    root["links"] = std::move(links);

    Json groups = Json::array();
    for (const Group &group : payload.groups) {
        groups.push_back(
            Json{{"name", group.name}, {"members", group.members}, {"collapsed", group.collapsed}});
    }
    root["groups"] = std::move(groups);
    return root.dump();
}

bool parse(const std::string &text, Payload &payload, std::string &error) {
    payload = {};
    error.clear();
    const Json root = Json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return fail(error, "The clipboard does not contain copied components.");
    const auto format = root.find("format");
    if (format == root.end() || !format->is_string() || format->get<std::string>() != kFormat)
        return fail(error, "The clipboard does not contain copied components.");
    int version = 0;
    const auto version_it = root.find("version");
    if (version_it == root.end() || !readInt(*version_it, version) || version != kVersion)
        return fail(error, "The clipboard does not contain copied components.");

    const auto components_it = root.find("components");
    if (components_it == root.end() || !components_it->is_array() || components_it->empty())
        return fail(error, "The clipboard does not contain copied components.");

    payload.components.reserve(components_it->size());
    for (const Json &entry : *components_it) {
        if (!entry.is_object())
            return fail(error, "The clipboard component data is invalid.");
        Component component;
        const auto type = entry.find("type");
        if (type == entry.end() || !type->is_string() ||
            type->get_ref<const std::string &>().empty())
            return fail(error, "The clipboard component data is invalid.");
        component.type_name = type->get<std::string>();

        const auto params = entry.find("params");
        if (params != entry.end()) {
            if (!params->is_object())
                return fail(error, "The clipboard component data is invalid.");
            component.params = *params;
        }
        const auto file_state = entry.find("file_state");
        if (file_state != entry.end()) {
            if (!file_state->is_object())
                return fail(error, "The clipboard component data is invalid.");
            component.file_state = *file_state;
        }
        const auto assets = entry.find("measured_assets");
        if (assets != entry.end() && !readStringMap(*assets, component.measured_assets))
            return fail(error, "The clipboard component data is invalid.");

        const auto part = entry.find("part_number");
        if (part != entry.end()) {
            if (!part->is_string())
                return fail(error, "The clipboard component data is invalid.");
            component.part_number = part->get<std::string>();
        }
        if (!readOptionalInt(entry, "rot", component.rotation_quarters) ||
            !readOptionalInt(entry, "footprint_rot", component.footprint_rotation_quarters))
            return fail(error, "The clipboard component data is invalid.");

        const auto pos = entry.find("pos");
        if (pos != entry.end()) {
            if (!pos->is_object())
                return fail(error, "The clipboard component data is invalid.");
            const auto x = pos->find("x");
            const auto y = pos->find("y");
            if (x != pos->end() && !readFloat(*x, component.position.x))
                return fail(error, "The clipboard component data is invalid.");
            if (y != pos->end() && !readFloat(*y, component.position.y))
                return fail(error, "The clipboard component data is invalid.");
        }
        payload.components.push_back(std::move(component));
    }

    const int component_count = static_cast<int>(payload.components.size());
    const auto links_it = root.find("links");
    if (links_it != root.end()) {
        if (!links_it->is_array())
            return fail(error, "The clipboard component data is invalid.");
        payload.links.reserve(links_it->size());
        for (const Json &entry : *links_it) {
            if (!entry.is_object())
                return fail(error, "The clipboard component data is invalid.");
            Link link;
            const auto from = entry.find("from");
            const auto from_port = entry.find("from_port");
            const auto to = entry.find("to");
            const auto to_port = entry.find("to_port");
            if (from == entry.end() || from_port == entry.end() || to == entry.end() ||
                to_port == entry.end() || !readInt(*from, link.from) ||
                !readInt(*from_port, link.from_port) || !readInt(*to, link.to) ||
                !readInt(*to_port, link.to_port))
                return fail(error, "The clipboard component data is invalid.");
            if (link.from < 0 || link.from >= component_count || link.to < 0 ||
                link.to >= component_count || link.from_port < 0 || link.to_port < 0)
                return fail(error, "The clipboard component data is invalid.");
            payload.links.push_back(link);
        }
    }

    const auto groups_it = root.find("groups");
    std::set<int> grouped_members;
    if (groups_it != root.end()) {
        if (!groups_it->is_array())
            return fail(error, "The clipboard component data is invalid.");
        payload.groups.reserve(groups_it->size());
        for (const Json &entry : *groups_it) {
            if (!entry.is_object())
                return fail(error, "The clipboard component data is invalid.");
            Group group;
            const auto name = entry.find("name");
            if (name == entry.end() || !name->is_string())
                return fail(error, "The clipboard component data is invalid.");
            group.name = name->get<std::string>();
            const auto members = entry.find("members");
            if (members == entry.end() || !members->is_array() || members->size() < 2)
                return fail(error, "The clipboard component data is invalid.");
            for (const Json &member_value : *members) {
                int member = -1;
                if (!readInt(member_value, member) || member < 0 || member >= component_count)
                    return fail(error, "The clipboard component data is invalid.");
                if (!grouped_members.insert(member).second)
                    return fail(error, "The clipboard component data is invalid.");
                group.members.push_back(member);
            }
            const auto collapsed = entry.find("collapsed");
            if (collapsed != entry.end()) {
                if (!collapsed->is_boolean())
                    return fail(error, "The clipboard component data is invalid.");
                group.collapsed = collapsed->get<bool>();
            }
            payload.groups.push_back(std::move(group));
        }
    }
    return true;
}

} // namespace component_clipboard
