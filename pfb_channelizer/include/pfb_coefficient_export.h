#pragma once

#include <string>
#include <vector>

// Text representations of the generated PFB prototype coefficients.
enum class PfbCoefficientFormat { Float64, Int16, UInt32 };

// Returns indexed, tap-order coefficient text. On failure, returns an empty
// string and sets error; integer formats reject values outside [-1, 1].
std::string formatPfbCoefficients(const std::vector<double> &coefficients,
                                  PfbCoefficientFormat format, std::string &error);

// The coefficient values an exported file in this format reconstructs: the same rounding and
// scaling as formatPfbCoefficients, decoded back to real values. Float64 is the identity.
// On failure, returns an empty vector and sets error.
std::vector<double> quantizePfbCoefficients(const std::vector<double> &coefficients,
                                            PfbCoefficientFormat format, std::string &error);
