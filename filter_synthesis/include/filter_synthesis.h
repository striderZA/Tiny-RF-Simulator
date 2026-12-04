#pragma once

#include <complex>
#include <string>
#include <vector>

// UI-free lowpass LC-ladder filter synthesis. Butterworth, Chebyshev type I, and Bessel
// prototypes are denormalized from their standard 1 ohm / 1 rad/s tables to a chosen cutoff
// and impedance, then evaluated as a terminated two-port so the plotted response, the
// reported metrics, and the exported S2P all come from the same ladder.
//
// The ladder is shunt-first: element 0 is a shunt capacitor, element 1 a series inductor,
// and so on. Chebyshev designs are odd-order only: an equal-termination lowpass ladder
// passes DC with S11 = 0, which an even-order equiripple Chebyshev passband cannot do, so
// an even request is rounded to the nearest supported odd order and `note` says so.
namespace filter_synthesis {

enum class FilterFamily { Butterworth, Chebyshev, Bessel };

const char *familyName(FilterFamily family);

// Highest order any family supports (the Bessel prototype table ends here).
inline constexpr int kMaxOrder = 10;

struct DesignRequest {
    FilterFamily family = FilterFamily::Butterworth;
    int order = 5; // requested; Bessel and Butterworth use it as is
    // Butterworth and Bessel: the -3 dB frequency. Chebyshev: the passband ripple-band edge.
    double cutoff_Hz = 100e6;
    double passband_ripple_dB = 0.5; // Chebyshev only; 0.01 .. 3 dB
    double impedance_ohm = 50.0;     // both ports
};

enum class ElementKind { SeriesInductor, ShuntCapacitor };

struct LadderElement {
    ElementKind kind = ElementKind::ShuntCapacitor;
    double normalized_value = 0.0; // g-value of the 1 ohm / 1 rad/s prototype
    double value = 0.0;            // henries or farads after denormalization
};

struct Design {
    bool valid = false;
    std::string error;
    FilterFamily family = FilterFamily::Butterworth;
    int requested_order = 0;
    int order = 0; // realized order
    double cutoff_Hz = 0.0;
    double impedance_ohm = 50.0;
    double passband_ripple_dB = 0.0;
    // Denormalized ladder, source to load. An invalid design carries no elements.
    std::vector<LadderElement> elements;
    // User-facing note (for example the Chebyshev odd-order rounding); empty when none.
    std::string note;
};

Design synthesize(const DesignRequest &request);

// S-parameters of the lossless ladder between equal `impedance_ohm` ports.
struct SParameters {
    std::complex<double> s11{1.0, 0.0};
    std::complex<double> s21{0.0, 0.0};
    std::complex<double> s12{0.0, 0.0};
    std::complex<double> s22{1.0, 0.0};
};

SParameters sParametersAt(const Design &design, double frequency_Hz);

struct ResponsePoint {
    double frequency_Hz = 0.0;
    double s21_db = 0.0;
    double s11_db = 0.0;
    double group_delay_s = 0.0; // NaN when the point has no usable neighbour
};

// Sweeps DC to `stop_Hz` inclusive with `points` samples (minimum 2). A design that is not
// valid, or a non-positive stop, returns an empty vector.
std::vector<ResponsePoint> response(const Design &design, double stop_Hz, int points = 401);

struct Metrics {
    double dc_loss_db = 0.0;        // attenuation at DC
    double insertion_loss_db = 0.0; // attenuation at the cutoff frequency
    // Equiripple amplitude of the passband: the requested Chebyshev ripple, and 0 for the
    // monotonic Butterworth and Bessel passbands.
    double passband_ripple_db = 0.0;
    // Measured peak-to-peak of |S21| over [0, cutoff]: the Chebyshev ripple, or the droop of
    // a monotonic passband from DC to its edge.
    double passband_variation_db = 0.0;
    double min_return_loss_db = 0.0; // worst return loss over [0, cutoff]
    double group_delay_s = 0.0;      // at DC
    bool has_stopband = false;
    double stopband_rejection_db = 0.0; // attenuation at the supplied stopband frequency
};

// `stopband_Hz` <= 0 omits the stopband metrics.
Metrics metrics(const Design &design, double stopband_Hz = 0.0);

// Smallest realized order whose computed attenuation at `stopband_Hz` is at least
// `rejection_db`. Returns 0 when no supported order reaches it.
int orderForRejection(const DesignRequest &request, double stopband_Hz, double rejection_db);

// Touchstone v1.0 two-port text: `# Hz S RI R <impedance>`, S11 S21 S12 S22 per row, with a
// DC row. Real/imaginary values keep a zero S11 finite where a dB column would write -inf.
// The grid is 401 linear points from DC to 4*cutoff, then 200 log-spaced points out to
// `max_Hz` (20 GHz by default, the simulator's band), so a placed filter reads its true
// stopband instead of the Touchstone reader's nearest-edge clamp. When 4*cutoff exceeds
// `max_Hz`, the whole grid is linear to `max_Hz`.
std::string touchstoneS2P(const Design &design, double max_Hz = 20e9);

} // namespace filter_synthesis
