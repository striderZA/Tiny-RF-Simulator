#pragma once

#include <complex>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class TouchstoneOrigin { Undeclared, SyntheticPlaceholder, Measured, Sourced, Calculated };

// Part-level metadata recognized in full-line header comments before network data: the
// instrument or source line, declared device/model number, description, and capture date.
struct TouchstoneHeaderMetadata {
    std::string instrument;
    std::string device;
    std::string description;
    std::string capture_date;
};

// Summary of one Touchstone file: the data grid, port count, reference impedance, provenance,
// and header metadata. Library scans and UI surfaces read this instead of parsing files.
struct TouchstoneFileInfo {
    bool loaded = false;
    int num_ports = 0;
    double reference_impedance_ohm = 50.0;
    double frequency_min_Hz = 0.0;
    double frequency_max_Hz = 0.0;
    std::size_t point_count = 0;
    TouchstoneOrigin origin = TouchstoneOrigin::Undeclared;
    TouchstoneHeaderMetadata header;
};

// Canonical provenance tags ("undeclared", "synthetic placeholder", "measured", "sourced",
// "calculated") for JSON metadata and declarations, and the display labels the UI shows.
const char *touchstoneOriginName(TouchstoneOrigin origin);
std::optional<TouchstoneOrigin> parseTouchstoneOriginName(std::string_view name);
const char *touchstoneOriginLabel(TouchstoneOrigin origin);

// Human-readable frequency band coverage, e.g. "10 MHz", "40 GHz", "10 MHz to 40 GHz".
std::string touchstoneFrequencyText(double hz);
std::string touchstoneBandText(double min_Hz, double max_Hz);
// One-line file coverage: "2650 points, 10 MHz to 26.5 GHz, 2 ports, 50 ohm reference".
std::string touchstoneCoverageText(const TouchstoneFileInfo &info);
// Header metadata fields joined with " | "; empty when the header declared none.
std::string touchstoneHeaderText(const TouchstoneHeaderMetadata &header);

struct TouchstoneData {
    int num_ports = 0;
    double reference_impedance = 50.0;

    enum class Format { DB, MA, RI };
    enum class Parameter { S, Y, Z, H, G };
    enum class FrequencyUnit { Hz, kHz, MHz, GHz };

    Format format = Format::MA;
    Parameter parameter = Parameter::S;
    FrequencyUnit freq_unit = FrequencyUnit::GHz;
    TouchstoneOrigin origin = TouchstoneOrigin::Undeclared;
    TouchstoneHeaderMetadata metadata;

    // Frequencies in Hz
    std::vector<double> frequencies;

    // Network parameters per frequency point.
    // For an n-port network, each frequency has n*n complex parameters
    // in row-major order: S11, S12, ..., S1n, S21, S22, ..., S2n, ..., Sn1, ..., Snn
    std::vector<std::vector<std::complex<double>>> parameters;

    double freqToHz(double freq) const;
};

class TouchstoneParser {
  public:
    static std::optional<TouchstoneData> parse(const std::string &filepath);
    // On success, digest is the SHA-256 of the exact bytes parsed.
    static std::optional<TouchstoneData> parseWithDigest(const std::string &filepath,
                                                         std::string &digest);
    static std::optional<TouchstoneData> parseBytes(const std::string &bytes,
                                                    const std::string &filename);
    static std::optional<std::string> readBytes(const std::string &filepath);

  private:
    static std::optional<TouchstoneData> parseFile(const std::string &filepath,
                                                   std::string *digest);
    static std::optional<TouchstoneData> parseStream(std::istream &input,
                                                     const std::string &filepath);
    static std::string stripComment(const std::string &line);
    static bool parseOptionLine(const std::string &line, TouchstoneData &data);
    static std::complex<double> parsePair(double a, double b, TouchstoneData::Format fmt);
};
