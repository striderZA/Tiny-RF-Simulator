#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

// UI-free frequency-planning calculator. It answers the questions an RF architect asks before
// drawing a chain: what is the image frequency, where does the half-IF response land, which
// m*LO +/- n*RF products reach the IF, which RF frequencies respond when the LO is fixed, and
// what survives a two-conversion plan. Pure arithmetic; no simulation engine is involved.
namespace frequency_plan {

struct FrequencyBand {
    double start_Hz = 0.0;
    double stop_Hz = 0.0;

    double center_Hz() const { return 0.5 * (start_Hz + stop_Hz); }
    double bandwidth_Hz() const { return stop_Hz - start_Hz; }
    bool valid() const { return start_Hz >= 0.0 && stop_Hz >= start_Hz; }
    bool contains(double f_Hz) const { return f_Hz >= start_Hz && f_Hz <= stop_Hz; }
};

// LowSide: the LO sits below the wanted RF (high-side injection is HighSide).
enum class ConversionSide { LowSide, HighSide };

enum class ResponseKind { Wanted, Image, HalfIf, Spur };

// The user-visible name of a response kind ("Wanted", "Image", "Half-IF", "Spur").
const char *responseKindName(ResponseKind kind);

struct ConversionPlan {
    std::string name;
    // The wanted receive band. It selects the side the wanted conversion uses; it need not
    // stop short of the LO when the band also covers image frequencies.
    FrequencyBand rf_band;
    double lo_Hz = 0.0;
    ConversionSide side = ConversionSide::LowSide;
    // The IF passband. The IF centre is the wanted conversion output.
    FrequencyBand if_band;
};

struct SpurResponse {
    int lo_multiple = 1; // m
    int rf_multiple = 1; // n
    double lo_Hz = 0.0;
    double rf_Hz = 0.0;
    double if_Hz = 0.0;
    double if_offset_Hz = 0.0;
    // The continuous RF band that produces this response, and the IF band it maps to. A named
    // response outside the RF band is a point (start == stop).
    double rf_start_Hz = 0.0;
    double rf_stop_Hz = 0.0;
    double if_start_Hz = 0.0;
    double if_stop_Hz = 0.0;
    // True for the difference product |m*LO - n*RF|, false for the sum m*LO + n*RF.
    bool difference = true;
    // The product reaches the IF passband.
    bool in_band = false;
    // The RF band is inside the plan's RF band, so a front-end filter passes it.
    bool rf_in_band = false;
    ResponseKind kind = ResponseKind::Spur;

    int order() const { return lo_multiple + rf_multiple; }
};

struct ConversionAnalysis {
    bool valid = false;
    std::string error;
    FrequencyBand wanted_rf_band;
    FrequencyBand image_rf_band;
    double wanted_rf_Hz = 0.0;
    double image_rf_Hz = 0.0;
    double if_center_Hz = 0.0;
    bool wanted_in_band = false;
    // Every in-band response, including the named image and half-IF responses even when they
    // lie outside the RF band (rf_in_band false). Sorted by RF frequency, then order, then
    // multiples.
    std::vector<SpurResponse> responses;
    // The mixing products at the wanted RF, in-band or not. Sorted by order, then IF.
    std::vector<SpurResponse> products;
    // A non-wanted response whose RF frequency is inside the RF band.
    bool has_spurious = false;
    std::string summary;
};

struct ChainResponse {
    double rf_Hz = 0.0;       // original stage-1 RF frequency (band centre)
    double rf_start_Hz = 0.0; // stage-1 RF band that reaches the final IF
    double rf_stop_Hz = 0.0;
    double final_if_Hz = 0.0; // IF of the last stage
    int total_order = 0;
    bool spurious = false;
    ResponseKind kind = ResponseKind::Wanted;
    std::vector<SpurResponse> stages;
};

struct ChainAnalysis {
    bool valid = false;
    std::string error;
    std::vector<ChainResponse> responses;
    bool has_spurious = false;
    std::string summary;
};

// Builds a conversion plan whose IF band is centred on if_center_Hz with width
// if_bandwidth_Hz.
ConversionPlan makeConversionPlan(const FrequencyBand &rf_band, double lo_Hz, ConversionSide side,
                                  double if_center_Hz, double if_bandwidth_Hz);

ConversionAnalysis analyzeConversion(const ConversionPlan &plan, int max_order);

// One ranked plan from searchCandidates().
struct SearchCandidate {
    ConversionPlan plan;
    // Non-wanted responses whose RF frequency is inside the RF band and whose IF lands in the
    // IF passband.
    int in_band_spurs = 0;
    // Lowest order among those spurs, or 0 when the plan is spur-free.
    int lowest_spur_order = 0;
    // Clear gap in Hz between the image RF band and the RF band; 0 when they overlap.
    double image_distance_Hz = 0.0;

    bool spur_free() const { return in_band_spurs == 0; }
};

// Bounded candidate sweep: LO from start to stop in step, IF centre from start to stop in
// step, one IF bandwidth, side, and order limit.
struct SearchOptions {
    FrequencyBand rf_band;
    double lo_start_Hz = 0.0;
    double lo_stop_Hz = 0.0;
    double lo_step_Hz = 0.0;
    double if_center_start_Hz = 0.0;
    double if_center_stop_Hz = 0.0;
    double if_center_step_Hz = 0.0;
    double if_bandwidth_Hz = 0.0;
    ConversionSide side = ConversionSide::LowSide;
    int max_order = 5;
    // At most this many grid points are visited. Must be positive.
    std::size_t max_evaluations = 2000;
};

struct SearchResult {
    bool valid = false;
    std::string error;
    // True when should_cancel() stopped the sweep; `candidates` holds the partial ranking.
    bool cancelled = false;
    // True when max_evaluations stopped the sweep before the grid ended.
    bool truncated = false;
    // Valid plan points actually analyzed (invalid grid points are skipped, not counted).
    std::size_t evaluated = 0;
    // Best first: fewest in-band spurs, then highest lowest-order spur, then largest image
    // distance, then smaller LO, smaller IF centre, LowSide first.
    std::vector<SearchCandidate> candidates;
};

// Sweeps the LO and IF centre. Grid points that fail analyzeConversion() validation (for
// example an LO on the wrong side of the RF band) are skipped rather than failing the search.
// Invalid sweep definitions return valid == false with `error`. When supplied, should_cancel
// is called before each grid point and stops the sweep promptly with a partial result.
SearchResult searchCandidates(const SearchOptions &options,
                              const std::function<bool()> &should_cancel = {});

// Mixing products of one RF tone against the LO, classified against `if_band`. `rf_band` sets
// each product's `rf_in_band` flag. `side` decides whether the difference product at this RF is
// the wanted conversion or its image.
std::vector<SpurResponse> productsAt(double rf_Hz, double lo_Hz, const FrequencyBand &if_band,
                                     const FrequencyBand &rf_band, ConversionSide side,
                                     int max_order);

// Stage 1's in-band responses feed stage 2 over their whole IF band, and so on. Each stage uses
// `max_order`.
ChainAnalysis analyzeChain(const std::vector<ConversionPlan> &stages, int max_order);

// Stable CSV export of the table the panel shows.
std::string conversionCsv(const ConversionAnalysis &analysis);
std::string chainCsv(const ChainAnalysis &analysis);

} // namespace frequency_plan
