#pragma once

#include "signal_node.h"
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

class FileBackedState {
  public:
    virtual ~FileBackedState() = default;
    // Clipboard JSON representation of the state. Null when the state has no portable form;
    // engines override it together with restoreFileBackedStateJson().
    virtual nlohmann::json toJson() const { return nlohmann::json(); }
};

class SParameterData;

class IComponentEngine {
  public:
    virtual ~IComponentEngine() = default;
    virtual int id() const = 0;
    virtual int graphNodeId() const = 0;
    virtual int outputPinId() const = 0;
    virtual std::string hoverSummary() const = 0;
    virtual SignalNode &node() = 0;
    virtual const SignalNode &node() const = 0;
    virtual void update(double dt) = 0;

    virtual int inputPinId() const { return -1; }

    // Multi-pin accessors (default: forward to inputPinId() for port 0)
    virtual int inputPinId(int port) const { return port == 0 ? inputPinId() : -1; }
    virtual int outputPinId(int port) const { return port == 0 ? outputPinId() : -1; }

    // Pin count (default: 1/1 for legacy single-pin engines)
    virtual int numInputPins() const { return 1; }
    virtual int numOutputPins() const { return 1; }

    // Optional antenna role discriminator consumed by graphLinkAllowed(); other
    // component engines report -1. Antenna role values are stable: TX=0, RX=1.
    virtual int antennaRole() const { return -1; }
    // Canonical type key (e.g. "amplifier"). Single source of truth for the
    // component-type dispatch tables (save/load, duplicate, inspector, menu).
    virtual std::string_view type_name() const = 0;

    // The linked S-parameter source, or an empty path and nullptr when this component carries
    // none. Engines that load one override both; a viewer can then list and compare components
    // without knowing their concrete types.
    virtual const std::string &sparamFilepath() const {
        static const std::string empty;
        return empty;
    }
    virtual const SParameterData *sparamDataPtr() const { return nullptr; }
    // Mode setting only: a component may enable its picker before any data loads.
    virtual bool sparamMode() const { return false; }
    // An explicitly unavailable configuration is different from a valid zero transfer.
    virtual std::string unavailableTransferReason() const { return {}; }

    // Serialization — default no-op
    virtual nlohmann::json serialize() const { return nlohmann::json::object(); }
    // serialize() as the parameter and Test Flow layers type slots from. A slot that takes
    // fractional values is widened to a JSON float here even while it holds an integral
    // value, so its type comes from the engine, not from the value it happens to hold.
    // Persisted state is unchanged: only serialize() writes, and it keeps the integer form.
    virtual nlohmann::json conditionSnapshot() const { return serialize(); }
    virtual void deserialize(const nlohmann::json &) {}

    // In-memory copy of file-backed data that deserialize() reloads from disk. serialize() keeps
    // only paths, so restoring through deserialize() alone would load whatever the file holds now.
    // Engines that reload files override both; the default has none.
    virtual std::shared_ptr<const FileBackedState> captureFileBackedState() const {
        return nullptr;
    }
    // Installs a state captured by captureFileBackedState() without reading any file.
    virtual void restoreFileBackedState(const FileBackedState &) {}
    // Clipboard JSON form of captureFileBackedState(): null when the engine has no file-backed
    // state or its state has no portable form.
    virtual nlohmann::json captureFileBackedStateJson() const {
        const auto state = captureFileBackedState();
        return state ? state->toJson() : nlohmann::json();
    }
    // Installs a JSON state produced by captureFileBackedStateJson() without reading any file.
    // Returns false when the engine has no such state or the JSON is invalid.
    virtual bool restoreFileBackedStateJson(const nlohmann::json &) { return false; }

    // Resolved configuration that has no path-based deserialize step.
    virtual std::shared_ptr<const FileBackedState> pinnedFileState() const { return nullptr; }
    virtual void setPinnedFileState(std::shared_ptr<const FileBackedState>) {}

    void copyConfigurationFrom(const IComponentEngine &source) {
        deserialize(source.serialize());
        setPinnedFileState(source.pinnedFileState());
    }
};
