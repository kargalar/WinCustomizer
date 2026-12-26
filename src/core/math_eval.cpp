#include "core/math_eval.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE  = 2.71828182845904523536;
constexpr int kMaxDepth = 64;

std::wstring Trim(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring FormatNumber(double val) {
    if (val == 0.0) val = 0.0; // Normalize -0.0

    // Exact integers up to 15 digits
    if (std::fabs(val) < 1e15 && std::floor(val) == val) {
        long long iv = static_cast<long long>(val);
        return std::to_wstring(iv);
    }

    char buf[64] = {};
    std::snprintf(buf, sizeof(buf), "%.12g", val);

    std::wstring out;
    for (const char* p = buf; *p; ++p) {
        out.push_back(static_cast<wchar_t>(*p));
    }
    return out;
}

struct TermVal {
    double value = 0.0;
    bool isPercent = false;
};

class Parser {
public:
    explicit Parser(const std::wstring& s) : m_s(s) {}

    bool Parse(double& outValue, bool& outHasOperation) {
        m_pos = 0;
        m_depth = 0;
        m_multiArgDepth = 0;
        m_hasOp = false;
        m_error = false;

        double val = ParseAddSub();
        SkipSpaces();
        if (m_error || m_pos != m_s.size() || !std::isfinite(val)) {
            return false;
        }
        outValue = val;
        outHasOperation = m_hasOp;
        return true;
    }

private:
    const std::wstring& m_s;
    size_t m_pos = 0;
    int m_depth = 0;
    int m_multiArgDepth = 0;
    bool m_hasOp = false;
    bool m_error = false;

    void SkipSpaces() {
        while (m_pos < m_s.size() && std::iswspace(m_s[m_pos])) ++m_pos;
    }

    wchar_t Peek() const {
        return (m_pos < m_s.size()) ? m_s[m_pos] : L'\0';
    }

    wchar_t PeekAt(size_t offset) const {
        return (m_pos + offset < m_s.size()) ? m_s[m_pos + offset] : L'\0';
    }

    static bool IsIdentStart(wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'\u03C0' || c == L'\u03A0';
    }

    static bool IsIdentChar(wchar_t c) {
        return IsIdentStart(c) || (c >= L'0' && c <= L'9') || c == L'_';
    }

    bool StartsPrimaryAt(size_t idx) const {
        while (idx < m_s.size() && std::iswspace(m_s[idx])) ++idx;
        if (idx >= m_s.size()) return false;
        wchar_t c = m_s[idx];
        return (c >= L'0' && c <= L'9') || c == L'.' || c == L'(' || IsIdentStart(c);
    }

    bool IsMultiplyX() const {
        wchar_t c = Peek();
        if (c != L'x' && c != L'X') return false;
        wchar_t next = PeekAt(1);
        // Must not be part of a word like "xor"
        if ((next >= L'a' && next <= L'z') || (next >= L'A' && next <= L'Z') || next == L'_') {
            return false;
        }
        return true;
    }

    double ParseAddSub() {
        if (++m_depth > kMaxDepth) { m_error = true; return 0.0; }
        TermVal lhs = ParseMulDiv();
        double acc = lhs.value;

        while (!m_error) {
            SkipSpaces();
            wchar_t c = Peek();
            if (c == L'+' || c == L'-' || c == L'\u2212') {
                ++m_pos;
                m_hasOp = true;
                TermVal rhs = ParseMulDiv();
                if (m_error) break;
                double delta = rhs.isPercent ? (acc * rhs.value) : rhs.value;
                if (c == L'+') acc += delta;
                else acc -= delta;
            } else {
                break;
            }
        }
        --m_depth;
        return acc;
    }

    TermVal ParseMulDiv() {
        if (++m_depth > kMaxDepth) { m_error = true; return {}; }
        TermVal acc = ParseUnary();

        while (!m_error) {
            SkipSpaces();
            wchar_t c = Peek();
            if (c == L'*' || c == L'\u00D7' || IsMultiplyX()) {
                // Avoid consuming "**" as multiply here (handled in ParsePower)
                if (c == L'*' && PeekAt(1) == L'*') break;
                ++m_pos;
                m_hasOp = true;
                TermVal rhs = ParseUnary();
                acc.value *= rhs.value;
                acc.isPercent = false;
            } else if (c == L'/' || c == L'\u00F7') {
                ++m_pos;
                m_hasOp = true;
                TermVal rhs = ParseUnary();
                if (rhs.value == 0.0) { m_error = true; break; }
                acc.value /= rhs.value;
                acc.isPercent = false;
            } else if (c == L'%') {
                // Binary modulo only if followed by a primary expression or unary sign
                size_t look = m_pos + 1;
                while (look < m_s.size() && std::iswspace(m_s[look])) ++look;
                bool isMod = (look < m_s.size()) &&
                             (StartsPrimaryAt(look) || m_s[look] == L'+' || m_s[look] == L'-' || m_s[look] == L'\u2212');
                if (!isMod) break;
                ++m_pos;
                m_hasOp = true;
                TermVal rhs = ParseUnary();
                if (rhs.value == 0.0) { m_error = true; break; }
                acc.value = std::fmod(acc.value, rhs.value);
                acc.isPercent = false;
            } else if (c == L'(' || IsIdentStart(c)) {
                // Implicit multiplication: e.g. 2(3+4), 2pi, 3sqrt(9)
                m_hasOp = true;
                TermVal rhs = ParseUnary();
                acc.value *= rhs.value;
                acc.isPercent = false;
            } else {
                break;
            }
        }
        --m_depth;
        return acc;
    }

    TermVal ParseUnary() {
        if (++m_depth > kMaxDepth) { m_error = true; return {}; }
        SkipSpaces();
        wchar_t c = Peek();
        if (c == L'+') {
            ++m_pos;
            TermVal v = ParseUnary();
            --m_depth;
            return v;
        }
        if (c == L'-' || c == L'\u2212') {
            ++m_pos;
            TermVal v = ParseUnary();
            v.value = -v.value;
            --m_depth;
            return v;
        }
        TermVal v = ParsePower();
        --m_depth;
        return v;
    }

    TermVal ParsePower() {
        if (++m_depth > kMaxDepth) { m_error = true; return {}; }
        TermVal base = ParsePostfix();
        if (!m_error) {
            SkipSpaces();
            if (Peek() == L'^') {
                ++m_pos;
                m_hasOp = true;
                TermVal exp = ParseUnary();
                base.value = std::pow(base.value, exp.value);
                base.isPercent = false;
            } else if (Peek() == L'*' && PeekAt(1) == L'*') {
                m_pos += 2;
                m_hasOp = true;
                TermVal exp = ParseUnary();
                base.value = std::pow(base.value, exp.value);
                base.isPercent = false;
            }
        }
        --m_depth;
        return base;
    }

    TermVal ParsePostfix() {
        TermVal v = ParsePrimary();
        while (!m_error) {
            SkipSpaces();
            wchar_t c = Peek();
            if (c == L'!') {
                ++m_pos;
                m_hasOp = true;
                if (v.value < 0.0 || v.value > 170.0 || std::floor(v.value) != v.value) {
                    m_error = true;
                    return {};
                }
                double fact = 1.0;
                int n = static_cast<int>(v.value);
                for (int i = 2; i <= n; ++i) fact *= static_cast<double>(i);
                v.value = fact;
                v.isPercent = false;
            } else if (c == L'%') {
                // Treat as percent postfix only if NOT followed by a primary expression (otherwise modulo in MulDiv)
                size_t look = m_pos + 1;
                while (look < m_s.size() && std::iswspace(m_s[look])) ++look;
                bool followedByPrimary = (look < m_s.size()) &&
                                         (StartsPrimaryAt(look) && !IsMultiplyXAt(look));
                if (followedByPrimary) {
                    break;
                }
                ++m_pos;
                m_hasOp = true;
                v.value /= 100.0;
                v.isPercent = true;
            } else {
                break;
            }
        }
        return v;
    }

    bool IsMultiplyXAt(size_t idx) const {
        if (idx >= m_s.size()) return false;
        wchar_t c = m_s[idx];
        if (c != L'x' && c != L'X') return false;
        wchar_t next = (idx + 1 < m_s.size()) ? m_s[idx + 1] : L'\0';
        return !((next >= L'a' && next <= L'z') || (next >= L'A' && next <= L'Z') || next == L'_');
    }

    TermVal ParsePrimary() {
        SkipSpaces();
        wchar_t c = Peek();

        if (c == L'(') {
            ++m_pos;
            double inner = ParseAddSub();
            SkipSpaces();
            if (Peek() != L')') {
                m_error = true;
                return {};
            }
            ++m_pos;
            return {inner, false};
        }

        if ((c >= L'0' && c <= L'9') || c == L'.') {
            return {ParseNumber(), false};
        }

        if (IsIdentStart(c)) {
            return {ParseIdentifier(), false};
        }

        m_error = true;
        return {};
    }

    double ParseNumber() {
        size_t start = m_pos;
        bool hasDigits = false;
        bool hasDot = false;

        std::string numStr;
        while (m_pos < m_s.size()) {
            wchar_t c = m_s[m_pos];
            if (c >= L'0' && c <= L'9') {
                hasDigits = true;
                numStr.push_back(static_cast<char>(c));
                ++m_pos;
            } else if (c == L'.' && !hasDot) {
                hasDot = true;
                numStr.push_back('.');
                ++m_pos;
            } else if (c == L',' && !hasDot && m_multiArgDepth == 0 &&
                       m_pos + 1 < m_s.size() && m_s[m_pos + 1] >= L'0' && m_s[m_pos + 1] <= L'9') {
                // Support Turkish/European decimal comma (e.g. 2,5 + 1,5) outside multi-arg functions
                hasDot = true;
                numStr.push_back('.');
                ++m_pos;
            } else {
                break;
            }
        }

        if (!hasDigits) {
            m_pos = start;
            m_error = true;
            return 0.0;
        }

        // Optional scientific notation: e.g. 1e5, 2.5e-3
        if (m_pos < m_s.size() && (m_s[m_pos] == L'e' || m_s[m_pos] == L'E')) {
            size_t expPos = m_pos + 1;
            if (expPos < m_s.size() && (m_s[expPos] == L'+' || m_s[expPos] == L'-')) ++expPos;
            if (expPos < m_s.size() && m_s[expPos] >= L'0' && m_s[expPos] <= L'9') {
                numStr.push_back('e');
                ++m_pos;
                if (m_s[m_pos] == L'+' || m_s[m_pos] == L'-') {
                    numStr.push_back(static_cast<char>(m_s[m_pos]));
                    ++m_pos;
                }
                while (m_pos < m_s.size() && m_s[m_pos] >= L'0' && m_s[m_pos] <= L'9') {
                    numStr.push_back(static_cast<char>(m_s[m_pos]));
                    ++m_pos;
                }
                m_hasOp = true;
            }
        }

        try {
            size_t consumed = 0;
            double v = std::stod(numStr, &consumed);
            if (consumed != numStr.size()) {
                m_error = true;
                return 0.0;
            }
            return v;
        } catch (...) {
            m_error = true;
            return 0.0;
        }
    }

    double ParseIdentifier() {
        size_t start = m_pos;
        if (m_s[m_pos] == L'\u03C0' || m_s[m_pos] == L'\u03A0') {
            ++m_pos;
            return kPi;
        }

        while (m_pos < m_s.size() && IsIdentChar(m_s[m_pos])) ++m_pos;
        std::wstring ident = m_s.substr(start, m_pos - start);
        std::transform(ident.begin(), ident.end(), ident.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });

        if (ident == L"pi") return kPi;
        if (ident == L"e")  return kE;

        SkipSpaces();
        if (Peek() != L'(') {
            m_error = true;
            return 0.0;
        }
        ++m_pos; // consume '('
        m_hasOp = true;

        bool isTwoArg = (ident == L"pow" || ident == L"min" || ident == L"max" || ident == L"mod");
        if (isTwoArg) ++m_multiArgDepth;

        double a = ParseAddSub();
        double b = 0.0;
        if (!m_error && isTwoArg) {
            SkipSpaces();
            if (Peek() != L',' && Peek() != L';') {
                m_error = true;
            } else {
                ++m_pos;
                b = ParseAddSub();
            }
        }

        if (isTwoArg) --m_multiArgDepth;

        SkipSpaces();
        if (m_error || Peek() != L')') {
            m_error = true;
            return 0.0;
        }
        ++m_pos; // consume ')'

        if (ident == L"sqrt")  return (a >= 0.0) ? std::sqrt(a) : (m_error = true, 0.0);
        if (ident == L"cbrt")  return std::cbrt(a);
        if (ident == L"abs")   return std::fabs(a);
        if (ident == L"sin")   return std::sin(a);
        if (ident == L"cos")   return std::cos(a);
        if (ident == L"tan")   return std::tan(a);
        if (ident == L"asin")  return (a >= -1.0 && a <= 1.0) ? std::asin(a) : (m_error = true, 0.0);
        if (ident == L"acos")  return (a >= -1.0 && a <= 1.0) ? std::acos(a) : (m_error = true, 0.0);
        if (ident == L"atan")  return std::atan(a);
        if (ident == L"ln")    return (a > 0.0) ? std::log(a) : (m_error = true, 0.0);
        if (ident == L"log" || ident == L"log10") return (a > 0.0) ? std::log10(a) : (m_error = true, 0.0);
        if (ident == L"log2")  return (a > 0.0) ? std::log2(a) : (m_error = true, 0.0);
        if (ident == L"exp")   return std::exp(a);
        if (ident == L"floor") return std::floor(a);
        if (ident == L"ceil")  return std::ceil(a);
        if (ident == L"round") return std::round(a);
        if (ident == L"pow")   return std::pow(a, b);
        if (ident == L"min")   return std::min(a, b);
        if (ident == L"max")   return std::max(a, b);
        if (ident == L"mod")   return (b != 0.0) ? std::fmod(a, b) : (m_error = true, 0.0);

        m_error = true;
        return 0.0;
    }
};

} // namespace

namespace MathEval {

std::optional<MathEvalResult> Evaluate(const std::wstring& input) {
    std::wstring expr = Trim(input);
    if (expr.empty()) return std::nullopt;

    bool explicitEq = false;
    if (!expr.empty() && expr.front() == L'=') {
        explicitEq = true;
        expr = Trim(expr.substr(1));
    }
    if (!expr.empty() && expr.back() == L'=') {
        explicitEq = true;
        expr = Trim(expr.substr(0, expr.size() - 1));
    }
    if (expr.empty()) return std::nullopt;

    Parser parser(expr);
    double val = 0.0;
    bool hasOp = false;
    if (!parser.Parse(val, hasOp)) {
        return std::nullopt;
    }
    if (!hasOp && !explicitEq) {
        return std::nullopt;
    }

    MathEvalResult res;
    res.value = (val == 0.0) ? 0.0 : val;
    res.expression = expr;
    res.formatted = FormatNumber(res.value);
    return res;
}

} // namespace MathEval
