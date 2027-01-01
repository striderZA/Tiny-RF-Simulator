#include "frequency_plan.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace frequency_plan {
namespace {

constexpr int kMinOrder = 1;
constexpr int kMaxOrder = 15;

bool nearlyEqual(double a, double b) {
    const double scale = std::max({1.0, std::abs(a), std::abs(b)});
    return std::abs(a - b) <= 1e-9 * scale;
}

bool validate(const ConversionPlan &plan, int max_order, std::string &error) {
    if (max_order < kMinOrder || max_order > kMaxOrder) {
        error = "Order limit must be between " + std::to_string(kMinOrder) + " and " +
                std::to_string(kMaxOrder);
        return false;
    }
    if (plan.lo_Hz <= 0.0) {
        error = "LO frequency must be positive";
        return false;
    }
    if (!plan.rf_band.valid() || plan.rf_band.stop_Hz <= 0.0) {
        error = "RF band must be an ordered, positive range";
        return false;
    }
    if (!plan.if_band.valid() || plan.if_band.stop_Hz <= 0.0) {
        error = "IF band must be an ordered, positive range";
        return false;
    }
    if (plan.side == ConversionSide::LowSide && plan.rf_band.stop_Hz <= plan.lo_Hz) {
        error = "Low-side conversion needs the RF band above the LO";
        return false;
    }
    if (plan.side == ConversionSide::HighSide && plan.rf_band.start_Hz >= plan.lo_Hz) {
        error = "High-side conversion needs the RF band below the LO";
        return false;
    }
    if (plan.side == ConversionSide::HighSide && plan.lo_Hz <= plan.if_band.stop_Hz) {
        error = "High-side conversion needs the LO above the IF band";
        return false;
    }
    return true;
}

bool validateSearch(const SearchOptions &options, std::string &error) {
    if (options.max_order < kMinOrder || options.max_order > kMaxOrder) {
        error = "Order limit must be between " + std::to_string(kMinOrder) + " and " +
                std::to_string(kMaxOrder);
        return false;
    }
    if (!options.rf_band.valid() || options.rf_band.stop_Hz <= 0.0) {
        error = "RF band must be an ordered, positive range";
        return false;
    }
    if (!(options.if_bandwidth_Hz > 0.0) || !std::isfinite(options.if_bandwidth_Hz)) {
        error = "IF bandwidth must be positive";
        return false;
    }
    if (!std::isfinite(options.lo_start_Hz) || !std::isfinite(options.lo_stop_Hz) ||
        !std::isfinite(options.lo_step_Hz) || options.lo_start_Hz <= 0.0 ||
        options.lo_stop_Hz < options.lo_start_Hz || options.lo_step_Hz <= 0.0) {
        error = "LO sweep needs positive start/stop and a positive step";
        return false;
    }
    if (!std::isfinite(options.if_center_start_Hz) || !std::isfinite(options.if_center_stop_Hz) ||
        !std::isfinite(options.if_center_step_Hz) || options.if_center_start_Hz <= 0.0 ||
        options.if_center_stop_Hz < options.if_center_start_Hz ||
        options.if_center_step_Hz <= 0.0) {
        error = "IF centre sweep needs positive start/stop and a positive step";
        return false;
    }
    if (options.max_evaluations == 0) {
        error = "Search budget must be positive";
        return false;
    }
    return true;
}

double imageBandClearance(const FrequencyBand &image, const FrequencyBand &rf) {
    if (image.stop_Hz < rf.start_Hz)
        return rf.start_Hz - image.stop_Hz;
    if (image.start_Hz > rf.stop_Hz)
        return image.start_Hz - rf.stop_Hz;
    return 0.0;
}

bool betterCandidate(const SearchCandidate &a, const SearchCandidate &b) {
    if (a.in_band_spurs != b.in_band_spurs)
        return a.in_band_spurs < b.in_band_spurs;
    const int a_lowest =
        a.in_band_spurs == 0 ? std::numeric_limits<int>::max() : a.lowest_spur_order;
    const int b_lowest =
        b.in_band_spurs == 0 ? std::numeric_limits<int>::max() : b.lowest_spur_order;
    if (a_lowest != b_lowest)
        return a_lowest > b_lowest;
    if (a.image_distance_Hz != b.image_distance_Hz)
        return a.image_distance_Hz > b.image_distance_Hz;
    if (a.plan.lo_Hz != b.plan.lo_Hz)
        return a.plan.lo_Hz < b.plan.lo_Hz;
    const double a_if = a.plan.if_band.center_Hz();
    const double b_if = b.plan.if_band.center_Hz();
    if (a_if != b_if)
        return a_if < b_if;
    return static_cast<int>(a.plan.side) < static_cast<int>(b.plan.side);
}

bool onWantedSide(ConversionSide side, double rf_Hz, double lo_Hz) {
    return side == ConversionSide::LowSide ? rf_Hz >= lo_Hz : rf_Hz <= lo_Hz;
}

ResponseKind classify(int m, int n, bool difference, double rf_Hz, double lo_Hz,
                      ConversionSide side) {
    if (m == 1 && n == 1 && difference)
        return onWantedSide(side, rf_Hz, lo_Hz) ? ResponseKind::Wanted : ResponseKind::Image;
    if (m == 1 && n == 2 && difference)
        return ResponseKind::HalfIf;
    return ResponseKind::Spur;
}

// A product at a single RF tone is the half-IF response only when it actually lands at the
// wanted IF. Every other 1x2 difference product is an ordinary spur.
ResponseKind classifyProduct(int m, int n, bool difference, double rf_Hz, double lo_Hz,
                             double if_Hz, double if_center_Hz, ConversionSide side) {
    if (m == 1 && n == 1 && difference)
        return onWantedSide(side, rf_Hz, lo_Hz) ? ResponseKind::Wanted : ResponseKind::Image;
    if (m == 1 && n == 2 && difference && nearlyEqual(if_Hz, if_center_Hz))
        return ResponseKind::HalfIf;
    return ResponseKind::Spur;
}

SpurResponse makeResponse(int m, int n, double lo_Hz, double rf_Hz, double if_Hz,
                          const FrequencyBand &if_band, bool rf_in_band, double if_center_Hz,
                          ResponseKind kind, bool difference = true) {
    SpurResponse response;
    response.lo_multiple = m;
    response.rf_multiple = n;
    response.lo_Hz = lo_Hz;
    response.rf_Hz = rf_Hz;
    response.if_Hz = if_Hz;
    response.if_offset_Hz = if_Hz - if_center_Hz;
    response.rf_start_Hz = rf_Hz;
    response.rf_stop_Hz = rf_Hz;
    response.if_start_Hz = if_Hz;
    response.if_stop_Hz = if_Hz;
    response.difference = difference;
    response.in_band = if_band.contains(if_Hz);
    response.rf_in_band = rf_in_band;
    response.kind = kind;
    return response;
}

void addUnique(std::vector<SpurResponse> &responses, SpurResponse response, double if_center_Hz) {
    for (auto &existing : responses) {
        if (existing.lo_multiple != response.lo_multiple ||
            existing.rf_multiple != response.rf_multiple || existing.kind != response.kind ||
            existing.difference != response.difference)
            continue;
        const double scale =
            std::max({1.0, std::abs(existing.rf_start_Hz), std::abs(existing.rf_stop_Hz),
                      std::abs(response.rf_start_Hz), std::abs(response.rf_stop_Hz)});
        const double tolerance = 1e-9 * scale;
        const bool contained = response.rf_start_Hz >= existing.rf_start_Hz - tolerance &&
                               response.rf_stop_Hz <= existing.rf_stop_Hz + tolerance;
        if (contained) {
            // Keep the entry that knows the RF frequency lies inside the plan's band.
            existing.rf_in_band = existing.rf_in_band || response.rf_in_band;
            return;
        }
        const bool overlaps = response.rf_start_Hz <= existing.rf_stop_Hz + tolerance &&
                              response.rf_stop_Hz >= existing.rf_start_Hz - tolerance;
        if (!overlaps)
            continue;
        existing.rf_start_Hz = std::min(existing.rf_start_Hz, response.rf_start_Hz);
        existing.rf_stop_Hz = std::max(existing.rf_stop_Hz, response.rf_stop_Hz);
        existing.if_start_Hz = std::min(existing.if_start_Hz, response.if_start_Hz);
        existing.if_stop_Hz = std::max(existing.if_stop_Hz, response.if_stop_Hz);
        existing.rf_Hz = 0.5 * (existing.rf_start_Hz + existing.rf_stop_Hz);
        existing.if_Hz = 0.5 * (existing.if_start_Hz + existing.if_stop_Hz);
        existing.if_offset_Hz = existing.if_Hz - if_center_Hz;
        existing.rf_in_band = existing.rf_in_band || response.rf_in_band;
        return;
    }
    responses.push_back(std::move(response));
}

void sortResponses(std::vector<SpurResponse> &responses) {
    std::sort(responses.begin(), responses.end(), [](const SpurResponse &a, const SpurResponse &b) {
        if (a.rf_Hz != b.rf_Hz)
            return a.rf_Hz < b.rf_Hz;
        if (a.order() != b.order())
            return a.order() < b.order();
        if (a.lo_multiple != b.lo_multiple)
            return a.lo_multiple < b.lo_multiple;
        return a.rf_multiple < b.rf_multiple;
    });
}

std::string formatMHz(double hz) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << hz / 1e6;
    return out.str();
}

std::string fixedNumber(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << value;
    return out.str();
}

std::string firstSpurSummary(const std::vector<SpurResponse> &responses, int spurious_count) {
    const SpurResponse *first = nullptr;
    for (const auto &response : responses) {
        if (response.kind == ResponseKind::Wanted || !response.rf_in_band || !response.in_band)
            continue;
        if (first == nullptr || response.order() < first->order() ||
            (response.order() == first->order() && response.rf_Hz < first->rf_Hz))
            first = &response;
    }
    if (first == nullptr)
        return "No in-band spurious responses";
    std::ostringstream out;
    out << spurious_count << (spurious_count == 1 ? " spurious response" : " spurious responses")
        << " in band; first: order " << first->order() << " at " << formatMHz(first->rf_Hz)
        << " MHz (" << responseKindName(first->kind) << ")";
    return out.str();
}

} // namespace

const char *responseKindName(ResponseKind kind) {
    switch (kind) {
    case ResponseKind::Wanted:
        return "Wanted";
    case ResponseKind::Image:
        return "Image";
    case ResponseKind::HalfIf:
        return "Half-IF";
    case ResponseKind::Spur:
        return "Spur";
    }
    return "Spur";
}

std::vector<SpurResponse> productsAt(double rf_Hz, double lo_Hz, const FrequencyBand &if_band,
                                     const FrequencyBand &rf_band, ConversionSide side,
                                     int max_order) {
    std::vector<SpurResponse> products;
    if (max_order < kMinOrder || rf_Hz <= 0.0 || lo_Hz <= 0.0 || !if_band.valid())
        return products;

    const double if_center = if_band.center_Hz();
    const bool rf_in_band = rf_band.contains(rf_Hz);
    for (int m = 1; m <= max_order; ++m) {
        for (int n = 1; n <= max_order - m; ++n) {
            const double difference = std::abs(m * lo_Hz - n * rf_Hz);
            products.push_back(makeResponse(
                m, n, lo_Hz, rf_Hz, difference, if_band, rf_in_band, if_center,
                classifyProduct(m, n, true, rf_Hz, lo_Hz, difference, if_center, side), true));
            const double sum = m * lo_Hz + n * rf_Hz;
            products.push_back(makeResponse(m, n, lo_Hz, rf_Hz, sum, if_band, rf_in_band, if_center,
                                            ResponseKind::Spur, false));
        }
    }
    std::sort(products.begin(), products.end(), [](const SpurResponse &a, const SpurResponse &b) {
        if (a.order() != b.order())
            return a.order() < b.order();
        if (std::abs(a.if_offset_Hz) != std::abs(b.if_offset_Hz))
            return std::abs(a.if_offset_Hz) < std::abs(b.if_offset_Hz);
        if (a.if_Hz != b.if_Hz)
            return a.if_Hz < b.if_Hz;
        if (a.lo_multiple != b.lo_multiple)
            return a.lo_multiple < b.lo_multiple;
        return a.rf_multiple < b.rf_multiple;
    });
    return products;
}

ConversionPlan makeConversionPlan(const FrequencyBand &rf_band, double lo_Hz, ConversionSide side,
                                  double if_center_Hz, double if_bandwidth_Hz) {
    ConversionPlan plan;
    plan.rf_band = rf_band;
    plan.lo_Hz = lo_Hz;
    plan.side = side;
    const double half_band = 0.5 * if_bandwidth_Hz;
    plan.if_band = {if_center_Hz - half_band, if_center_Hz + half_band};
    return plan;
}

SearchResult searchCandidates(const SearchOptions &options,
                              const std::function<bool()> &should_cancel) {
    SearchResult result;
    if (!validateSearch(options, result.error))
        return result;
    result.valid = true;

    const double lo_eps =
        1e-9 * std::max({1.0, std::abs(options.lo_start_Hz), std::abs(options.lo_stop_Hz)});
    const double if_eps = 1e-9 * std::max({1.0, std::abs(options.if_center_start_Hz),
                                           std::abs(options.if_center_stop_Hz)});
    std::size_t visited = 0;
    bool stop = false;
    for (std::size_t lo_index = 0; !stop; ++lo_index) {
        const double lo = options.lo_start_Hz + static_cast<double>(lo_index) * options.lo_step_Hz;
        if (lo > options.lo_stop_Hz + lo_eps)
            break;
        for (std::size_t if_index = 0;; ++if_index) {
            const double if_center = options.if_center_start_Hz +
                                     static_cast<double>(if_index) * options.if_center_step_Hz;
            if (if_center > options.if_center_stop_Hz + if_eps)
                break;
            if (visited >= options.max_evaluations) {
                result.truncated = true;
                stop = true;
                break;
            }
            if (should_cancel && should_cancel()) {
                result.cancelled = true;
                stop = true;
                break;
            }
            ++visited;
            ConversionPlan plan = makeConversionPlan(options.rf_band, lo, options.side, if_center,
                                                     options.if_bandwidth_Hz);
            const ConversionAnalysis analysis = analyzeConversion(plan, options.max_order);
            if (!analysis.valid)
                continue;
            ++result.evaluated;
            plan.name = "Candidate";
            SearchCandidate candidate;
            candidate.plan = std::move(plan);
            int lowest_order = 0;
            for (const auto &response : analysis.responses) {
                if (response.kind == ResponseKind::Wanted || !response.rf_in_band ||
                    !response.in_band)
                    continue;
                ++candidate.in_band_spurs;
                if (lowest_order == 0 || response.order() < lowest_order)
                    lowest_order = response.order();
            }
            candidate.lowest_spur_order = lowest_order;
            candidate.image_distance_Hz =
                imageBandClearance(analysis.image_rf_band, options.rf_band);
            result.candidates.push_back(std::move(candidate));
        }
    }
    std::sort(result.candidates.begin(), result.candidates.end(), betterCandidate);
    return result;
}

ConversionAnalysis analyzeConversion(const ConversionPlan &plan, int max_order) {
    ConversionAnalysis analysis;
    if (!validate(plan, max_order, analysis.error))
        return analysis;
    analysis.valid = true;
    analysis.if_center_Hz = plan.if_band.center_Hz();

    const double lo = plan.lo_Hz;
    const double if_center = plan.if_band.center_Hz();
    const double if_lo = plan.if_band.start_Hz;
    const double if_hi = plan.if_band.stop_Hz;

    if (plan.side == ConversionSide::LowSide) {
        analysis.wanted_rf_Hz = lo + if_center;
        analysis.image_rf_Hz = lo - if_center;
        analysis.wanted_rf_band = {lo + if_lo, lo + if_hi};
        analysis.image_rf_band = {lo - if_hi, lo - if_lo};
    } else {
        analysis.wanted_rf_Hz = lo - if_center;
        analysis.image_rf_Hz = lo + if_center;
        analysis.wanted_rf_band = {lo - if_hi, lo - if_lo};
        analysis.image_rf_band = {lo + if_lo, lo + if_hi};
    }
    analysis.wanted_in_band = plan.rf_band.contains(analysis.wanted_rf_Hz);

    const auto productIf = [&](int m, int n, double rf_Hz, bool difference) {
        return difference ? std::abs(m * lo - n * rf_Hz) : (m * lo + n * rf_Hz);
    };
    const auto add = [&](int m, int n, double rf_start_Hz, double rf_stop_Hz, bool difference,
                         ResponseKind kind) {
        const double start = std::min(rf_start_Hz, rf_stop_Hz);
        const double stop = std::max(rf_start_Hz, rf_stop_Hz);
        const double if_a = productIf(m, n, start, difference);
        const double if_b = productIf(m, n, stop, difference);
        SpurResponse response =
            makeResponse(m, n, lo, 0.5 * (start + stop), 0.5 * (if_a + if_b), plan.if_band,
                         plan.rf_band.contains(0.5 * (start + stop)), if_center, kind, difference);
        response.rf_start_Hz = start;
        response.rf_stop_Hz = stop;
        response.if_start_Hz = std::min(if_a, if_b);
        response.if_stop_Hz = std::max(if_a, if_b);
        response.if_Hz = 0.5 * (response.if_start_Hz + response.if_stop_Hz);
        response.if_offset_Hz = response.if_Hz - if_center;
        response.in_band = plan.if_band.contains(response.if_Hz) ||
                           plan.if_band.contains(response.if_start_Hz) ||
                           plan.if_band.contains(response.if_stop_Hz);
        addUnique(analysis.responses, response, if_center);
    };

    // Every product whose RF root lies inside the RF band, clipped to it.
    for (int m = 1; m <= max_order; ++m) {
        for (int n = 1; n <= max_order - m; ++n) {
            const auto addInterval = [&](double start_Hz, double stop_Hz, bool difference) {
                double clipped_start = std::max(start_Hz, plan.rf_band.start_Hz);
                double clipped_stop = std::min(stop_Hz, plan.rf_band.stop_Hz);
                const double tolerance =
                    1e-9 * std::max({1.0, std::abs(clipped_start), std::abs(clipped_stop)});
                if (clipped_stop + tolerance < clipped_start)
                    return;
                if (clipped_stop < clipped_start)
                    clipped_stop = clipped_start;
                const double rf_Hz = 0.5 * (clipped_start + clipped_stop);
                add(m, n, clipped_start, clipped_stop, difference,
                    classify(m, n, difference, rf_Hz, lo, plan.side));
            };
            // |m*LO - n*RF| = IF: the two positive RF intervals.
            addInterval((m * lo - if_hi) / n, (m * lo - if_lo) / n, true);
            addInterval((m * lo + if_lo) / n, (m * lo + if_hi) / n, true);
            // m*LO + n*RF = IF: the (usually negative) sum interval.
            addInterval((if_lo - m * lo) / n, (if_hi - m * lo) / n, false);
        }
    }

    // The named plan responses are reported even when they lie outside the RF band, but never
    // above the order limit: the image/wanted are order 2, the half-IF is order 3.
    if (max_order >= 2) {
        if (analysis.image_rf_Hz > 0.0)
            add(1, 1, analysis.image_rf_Hz, analysis.image_rf_Hz, true, ResponseKind::Image);
        if (analysis.wanted_rf_Hz > 0.0)
            add(1, 1, analysis.wanted_rf_Hz, analysis.wanted_rf_Hz, true, ResponseKind::Wanted);
    }
    if (max_order >= 3) {
        const double half_if_upper = (lo + if_center) / 2.0;
        const double half_if_lower = (lo - if_center) / 2.0;
        if (half_if_upper > 0.0)
            add(1, 2, half_if_upper, half_if_upper, true, ResponseKind::HalfIf);
        if (half_if_lower > 0.0 && !nearlyEqual(half_if_lower, half_if_upper))
            add(1, 2, half_if_lower, half_if_lower, true, ResponseKind::HalfIf);
    }

    sortResponses(analysis.responses);
    analysis.products =
        productsAt(analysis.wanted_rf_Hz, lo, plan.if_band, plan.rf_band, plan.side, max_order);

    int spurious_count = 0;
    for (const auto &response : analysis.responses)
        if (response.kind != ResponseKind::Wanted && response.rf_in_band && response.in_band)
            ++spurious_count;
    analysis.has_spurious = spurious_count > 0;
    analysis.summary = firstSpurSummary(analysis.responses, spurious_count);
    return analysis;
}

ChainAnalysis analyzeChain(const std::vector<ConversionPlan> &stages, int max_order) {
    ChainAnalysis chain;
    if (stages.empty()) {
        chain.error = "Add at least one conversion";
        return chain;
    }
    for (std::size_t i = 0; i < stages.size(); ++i) {
        std::string error;
        if (!validate(stages[i], max_order, error)) {
            chain.error = "Conversion " + std::to_string(i + 1) + ": " + error;
            return chain;
        }
    }
    chain.valid = true;

    struct Path {
        int total_order = 0;
        std::vector<SpurResponse> stages;
    };

    std::vector<Path> paths;
    const auto first = analyzeConversion(stages.front(), max_order);
    for (const auto &response : first.responses) {
        // A response outside the first RF band is rejected by the front-end filter and does
        // not reach the later stages.
        if (!response.in_band || !response.rf_in_band)
            continue;
        paths.push_back({response.order(), {response}});
    }

    // Each later stage is evaluated over its whole RF band, then each candidate response is
    // intersected with the incoming IF band. Evaluating only at the previous IF centre would
    // miss every path that lands away from that one point.
    for (std::size_t i = 1; i < stages.size(); ++i) {
        const auto stage_analysis = analyzeConversion(stages[i], max_order);
        const double stage_if_center = stages[i].if_band.center_Hz();
        std::vector<Path> next;
        for (const auto &path : paths) {
            const SpurResponse &previous = path.stages.back();
            const double input_start = previous.if_start_Hz;
            const double input_stop = previous.if_stop_Hz;
            if (input_stop <= 0.0)
                continue;
            for (const auto &candidate : stage_analysis.responses) {
                if (!candidate.in_band || !candidate.rf_in_band)
                    continue;
                double overlap_start = std::max(candidate.rf_start_Hz, input_start);
                double overlap_stop = std::min(candidate.rf_stop_Hz, input_stop);
                const double tolerance =
                    1e-9 * std::max({1.0, std::abs(overlap_start), std::abs(overlap_stop)});
                if (overlap_stop + tolerance < overlap_start)
                    continue;
                if (overlap_stop < overlap_start)
                    overlap_stop = overlap_start;
                const auto productIf = [&](double rf_Hz) {
                    return candidate.difference ? std::abs(candidate.lo_multiple * stages[i].lo_Hz -
                                                           candidate.rf_multiple * rf_Hz)
                                                : candidate.lo_multiple * stages[i].lo_Hz +
                                                      candidate.rf_multiple * rf_Hz;
                };
                const double if_a = productIf(overlap_start);
                const double if_b = productIf(overlap_stop);
                SpurResponse staged = candidate;
                staged.rf_start_Hz = overlap_start;
                staged.rf_stop_Hz = overlap_stop;
                staged.rf_Hz = 0.5 * (overlap_start + overlap_stop);
                staged.if_start_Hz = std::min(if_a, if_b);
                staged.if_stop_Hz = std::max(if_a, if_b);
                staged.if_Hz = 0.5 * (staged.if_start_Hz + staged.if_stop_Hz);
                staged.if_offset_Hz = staged.if_Hz - stage_if_center;
                staged.in_band = stages[i].if_band.contains(staged.if_Hz) ||
                                 stages[i].if_band.contains(staged.if_start_Hz) ||
                                 stages[i].if_band.contains(staged.if_stop_Hz);
                if (!staged.in_band)
                    continue;
                Path extended = path;
                // Narrow every earlier stage to the RF band that actually drives the
                // surviving input band of this stage, so the stored origin RF band matches
                // the stored final IF.
                double target_start = overlap_start;
                double target_stop = overlap_stop;
                bool narrowed_valid = true;
                for (std::size_t k = extended.stages.size(); k-- > 0;) {
                    SpurResponse &stage = extended.stages[k];
                    const double lo = stages[k].lo_Hz;
                    const double m = stage.lo_multiple;
                    const double n = stage.rf_multiple;
                    const auto ifAt = [&](double rf_Hz) {
                        return stage.difference ? std::abs(m * lo - n * rf_Hz) : m * lo + n * rf_Hz;
                    };
                    double rf_start = stage.rf_start_Hz;
                    double rf_stop = stage.rf_stop_Hz;
                    if (stage.difference) {
                        const bool increasing = ifAt(rf_stop) >= ifAt(rf_start);
                        const auto invert = [&](double if_Hz) {
                            return increasing ? (m * lo + if_Hz) / n : (m * lo - if_Hz) / n;
                        };
                        rf_start = invert(target_start);
                        rf_stop = invert(target_stop);
                    } else {
                        rf_start = (target_start - m * lo) / n;
                        rf_stop = (target_stop - m * lo) / n;
                    }
                    if (rf_start > rf_stop)
                        std::swap(rf_start, rf_stop);
                    rf_start = std::max(rf_start, stage.rf_start_Hz);
                    rf_stop = std::min(rf_stop, stage.rf_stop_Hz);
                    if (rf_stop < rf_start)
                        rf_stop = rf_start;
                    stage.rf_start_Hz = rf_start;
                    stage.rf_stop_Hz = rf_stop;
                    stage.rf_Hz = 0.5 * (rf_start + rf_stop);
                    stage.if_start_Hz = target_start;
                    stage.if_stop_Hz = target_stop;
                    stage.if_Hz = 0.5 * (target_start + target_stop);
                    stage.if_offset_Hz = stage.if_Hz - stages[k].if_band.center_Hz();
                    stage.in_band = stages[k].if_band.contains(stage.if_start_Hz) ||
                                    stages[k].if_band.contains(stage.if_stop_Hz);
                    if (!stage.in_band) {
                        narrowed_valid = false;
                        break;
                    }
                    target_start = rf_start;
                    target_stop = rf_stop;
                }
                if (!narrowed_valid)
                    continue;
                extended.stages.push_back(staged);
                extended.total_order += staged.order();
                next.push_back(std::move(extended));
            }
        }
        paths = std::move(next);
    }

    for (auto &path : paths) {
        ChainResponse response;
        response.rf_start_Hz = path.stages.front().rf_start_Hz;
        response.rf_stop_Hz = path.stages.front().rf_stop_Hz;
        response.rf_Hz = 0.5 * (response.rf_start_Hz + response.rf_stop_Hz);
        response.final_if_Hz = path.stages.back().if_Hz;
        response.total_order = path.total_order;
        response.spurious = false;
        for (const auto &stage : path.stages)
            if (stage.kind != ResponseKind::Wanted)
                response.spurious = true;
        response.kind = response.spurious ? ResponseKind::Spur : ResponseKind::Wanted;
        response.stages = std::move(path.stages);

        bool duplicate = false;
        for (const auto &existing : chain.responses) {
            if (!nearlyEqual(existing.rf_Hz, response.rf_Hz) ||
                !nearlyEqual(existing.final_if_Hz, response.final_if_Hz) ||
                existing.total_order != response.total_order ||
                existing.spurious != response.spurious ||
                existing.stages.size() != response.stages.size())
                continue;
            bool same = true;
            for (std::size_t k = 0; k < response.stages.size(); ++k) {
                if (response.stages[k].lo_multiple != existing.stages[k].lo_multiple ||
                    response.stages[k].rf_multiple != existing.stages[k].rf_multiple ||
                    !nearlyEqual(response.stages[k].rf_Hz, existing.stages[k].rf_Hz)) {
                    same = false;
                    break;
                }
            }
            if (same) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            chain.responses.push_back(std::move(response));
    }

    std::sort(chain.responses.begin(), chain.responses.end(),
              [](const ChainResponse &a, const ChainResponse &b) {
                  if (a.rf_Hz != b.rf_Hz)
                      return a.rf_Hz < b.rf_Hz;
                  if (a.total_order != b.total_order)
                      return a.total_order < b.total_order;
                  return a.final_if_Hz < b.final_if_Hz;
              });

    int spurious_count = 0;
    for (const auto &response : chain.responses)
        if (response.spurious)
            ++spurious_count;
    chain.has_spurious = spurious_count > 0;
    if (spurious_count == 0) {
        chain.summary = "No in-band spurious responses";
    } else {
        const ChainResponse *first = nullptr;
        for (const auto &response : chain.responses)
            if (response.spurious &&
                (first == nullptr || response.total_order < first->total_order))
                first = &response;
        std::ostringstream out;
        out << spurious_count
            << (spurious_count == 1 ? " spurious response" : " spurious responses")
            << " in band; first: order " << first->total_order << " at " << formatMHz(first->rf_Hz)
            << " MHz";
        chain.summary = out.str();
    }
    return chain;
}

std::string conversionCsv(const ConversionAnalysis &analysis) {
    std::ostringstream out;
    out << "table,kind,order,lo_multiple,rf_multiple,lo_Hz,rf_Hz,if_Hz,if_offset_Hz,in_band,"
           "rf_in_band\n";
    for (const auto &response : analysis.responses) {
        out << "response," << responseKindName(response.kind) << ',' << response.order() << ','
            << response.lo_multiple << ',' << response.rf_multiple << ','
            << fixedNumber(response.lo_Hz) << ',' << fixedNumber(response.rf_Hz) << ','
            << fixedNumber(response.if_Hz) << ',' << fixedNumber(response.if_offset_Hz) << ','
            << (response.in_band ? 1 : 0) << ',' << (response.rf_in_band ? 1 : 0) << '\n';
    }
    for (const auto &product : analysis.products) {
        out << "product," << responseKindName(product.kind) << ',' << product.order() << ','
            << product.lo_multiple << ',' << product.rf_multiple << ','
            << fixedNumber(product.lo_Hz) << ',' << fixedNumber(product.rf_Hz) << ','
            << fixedNumber(product.if_Hz) << ',' << fixedNumber(product.if_offset_Hz) << ','
            << (product.in_band ? 1 : 0) << ',' << (product.rf_in_band ? 1 : 0) << '\n';
    }
    return out.str();
}

std::string chainCsv(const ChainAnalysis &analysis) {
    std::ostringstream out;
    out << "table,kind,total_order,spurious,rf_Hz,final_if_Hz,stages\n";
    for (const auto &response : analysis.responses) {
        std::ostringstream stages;
        for (std::size_t i = 0; i < response.stages.size(); ++i) {
            if (i > 0)
                stages << ';';
            stages << response.stages[i].lo_multiple << 'x' << response.stages[i].rf_multiple;
        }
        out << "chain," << responseKindName(response.kind) << ',' << response.total_order << ','
            << (response.spurious ? 1 : 0) << ',' << fixedNumber(response.rf_Hz) << ','
            << fixedNumber(response.final_if_Hz) << ',' << stages.str() << '\n';
    }
    return out.str();
}

} // namespace frequency_plan
