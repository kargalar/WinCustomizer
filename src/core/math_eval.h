#pragma once
#include <optional>
#include <string>

struct MathEvalResult {
    double value = 0.0;
    std::wstring expression;
    std::wstring formatted;
};

namespace MathEval {

// Evaluates a mathematical expression if the input represents a valid calculation.
// Returns std::nullopt for plain numbers (without '='), invalid syntax, or non-finite results.
std::optional<MathEvalResult> Evaluate(const std::wstring& input);

} // namespace MathEval
