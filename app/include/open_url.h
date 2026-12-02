#pragma once

#include <string>

// Opens `url` in the user's default browser and returns without waiting for the browser.
// Returns false when the platform refuses the request or no opener is installed. Callers pass
// only URLs they have validated (see simulator::update_check::isReleasePageUrl).
bool openUrlInBrowser(const std::string &url);
