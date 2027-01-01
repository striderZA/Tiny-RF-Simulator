#pragma once

#include <complex>
#include <string>
#include <vector>

// UI-free LC-ladder filter synthesis. Butterworth, Chebyshev type I, Bessel, and elliptic
// (Cauer) lowpass prototypes are synthesized at 1 ohm / 1 rad/s and transformed to the
// requested response (lowpass, highpass, or bandpass) and impedance, then evaluated as a
// terminated two-port so the plotted response, the reported metrics, and the exported S2P all
// come from the same element list.
//
// Lowpass prototypes are shunt-first except even-order Chebyshev: an equal-termination
// lowpass ladder passes DC with S11 = 0, which an even-order equiripple Chebyshev passband
// cannot do, so even Chebyshev uses the standard series-first ladder with unequal
// terminations and an ideal transformer at the load. Even-order elliptic uses the modified
// equal-termination response (lowest reflection zero moved to DC, highest transmission zero
// moved to infinity), so every family builds all orders 1..10 between equal port
// terminations (even Chebyshev through its load transformer).
namespace filter_synthesis {

enum class FilterFamily { Butterworth, Chebyshev, Bessel, Elliptic };
enum class FilterResponse { Lowpass, Highpass, Bandpass };

const char *familyName(FilterFamily family);
const char *responseName(FilterResponse response);

// Highest order any family supports (the Bessel prototype table ends here).
inline constexpr int kMaxOrder = 10;

struct DesignRequest {
    FilterFamily family = FilterFamily::Butterworth;
    FilterResponse response = FilterResponse::Lowpass;
    int order = 5; // requested; all families support 1..10
    // Lowpass and highpass: the -3 dB frequency for Butterworth/Bessel, or the passband
    // ripple-band edge for Chebyshev/Elliptic.
    double cutoff_Hz = 100e6;
    // Bandpass passband edges (low < high); ignored for lowpass and highpass.
    double low_cutoff_Hz = 100e6;
    double high_cutoff_Hz = 200e6;
    // Chebyshev and elliptic passband ripple; 0.01 .. 3 dB.
    double passband_ripple_dB = 0.5;
    // Elliptic only: minimum stopband attenuation at the equiripple stopband edge.
    // Must be greater than the passband ripple and at most 80 dB. Some extreme combinations
    // (very small ripple with very low attenuation) have no positive-valued LC ladder; those
    // requests return an invalid Design with an explanation.
    double stopband_attenuation_dB = 40.0;
    double impedance_ohm = 50.0; // both ports
};

enum class ElementKind {
    SeriesInductor,     // value = henries
    ShuntCapacitor,     // value = farads
    SeriesCapacitor,    // value = farads
    ShuntInductor,      // value = henries
    SeriesResonator,    // series L + C: value = henries, secondary_value = farads
    ShuntResonator,     // parallel L || C: value = henries, secondary_value = farads
    SeriesParallelTrap, // parallel L || C in a series branch: value = H, secondary_value = F
    Transformer,        // ideal transformer: value = turns ratio sqrt(R_load / R_source)
};

struct LadderElement {
    ElementKind kind = ElementKind::ShuntCapacitor;
    double normalized_value = 0.0; // prototype value (1 ohm / 1 rad/s); turns ratio for Transformer
    double value = 0.0;            // henries, farads, or turns ratio as documented above
    double secondary_value = 0.0;  // farads for LC composite kinds; 0 otherwise
};

struct Design {
    bool valid = false;
    std::string error;
    FilterFamily family = FilterFamily::Butterworth;
    FilterResponse response = FilterResponse::Lowpass;
    int requested_order = 0;
    int order = 0;               // realized order
    double cutoff_Hz = 0.0;      // Lowpass/Highpass cutoff; Bandpass geometric center
    double low_cutoff_Hz = 0.0;  // Bandpass lower passband edge; 0 otherwise
    double high_cutoff_Hz = 0.0; // Bandpass upper passband edge; 0 otherwise
    double impedance_ohm = 50.0;
    double passband_ripple_dB = 0.0;
    double stopband_attenuation_dB = 0.0;
    // Physical ladder, source to load. An invalid design carries no elements.
    std::vector<LadderElement> elements;
    // User-facing note (for example the even-order Chebyshev transformer); empty when none.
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
    // Attenuation at DC. For lowpass this is measured (0 dB except even-order Chebyshev,
    // whose DC sits at the passband-ripple bottom); a highpass or bandpass ladder blocks DC,
    // so this is +infinity for those responses.
    double dc_loss_db = 0.0;
    // Attenuation at the cutoff frequency (lowpass/highpass) or at the low band edge
    // (bandpass; the high edge reads the same prototype attenuation).
    double insertion_loss_db = 0.0;
    // Requested equiripple amplitude for Chebyshev and elliptic; 0 for Butterworth/Bessel.
    double passband_ripple_db = 0.0;
    // Measured peak-to-peak of |S21| over the passband.
    double passband_variation_db = 0.0;
    double min_return_loss_db = 0.0; // worst return loss over the passband
    double group_delay_s = 0.0;      // at `group_delay_frequency_Hz`
    double group_delay_frequency_Hz = 0.0;
    bool has_stopband = false;
    double stopband_rejection_db = 0.0; // attenuation at the supplied stopband frequency
};

// `stopband_Hz` <= 0 omits the stopband metrics.
Metrics metrics(const Design &design, double stopband_Hz = 0.0);

// True when `frequency_Hz` is outside the passband: above cutoff for lowpass, below cutoff for
// highpass, or outside [low_cutoff, high_cutoff] for bandpass.
bool isStopbandFrequency(const Design &design, double frequency_Hz);

// Smallest realized order whose computed attenuation at `stopband_Hz` is at least
// `rejection_db`. Returns 0 when no supported order reaches it, or when `stopband_Hz` is not
// a stopband frequency for the requested response.
int orderForRejection(const DesignRequest &request, double stopband_Hz, double rejection_db);

// Touchstone v1.0 two-port text: `# Hz S RI R <impedance>`, S11 S21 S12 S22 per row, with a
// DC row. Real/imaginary values keep a zero S11 finite where a dB column would write -inf.
// Lowpass/highpass: 401 linear points from DC to 4*cutoff then 200 log-spaced points out to
// `max_Hz` (20 GHz by default). Bandpass: a dense linear band around the passband with
// log-spaced stopbands out to `max_Hz`. When the dense end exceeds `max_Hz`, the grid is
// linear to `max_Hz`.
std::string touchstoneS2P(const Design &design, double max_Hz = 20e9);

} // namespace filter_synthesis
