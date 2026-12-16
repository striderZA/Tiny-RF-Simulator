#pragma once

#include <string>
#include <vector>

class IComponentEngine;
enum class TouchstoneOrigin;

const char *touchstoneOriginLabel(TouchstoneOrigin origin);

struct ComponentDataSource {
    std::string status;
    std::string file;
    std::string detail;
    std::string path;
};

struct ComponentProvenance {
    std::string model;
    std::vector<ComponentDataSource> sources;
};

// Uses the live mode and loaded tables, never the part label or a fresh disk read.
ComponentProvenance componentProvenance(const IComponentEngine &engine);
