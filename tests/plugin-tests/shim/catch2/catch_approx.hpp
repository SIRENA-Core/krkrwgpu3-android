// Minimal Catch::Approx shim for ported kirikiroid2-web plugin tests.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace Catch {
class Approx {
public:
    explicit Approx(double value)
        : m_value(value),
          m_epsilon(static_cast<double>(std::numeric_limits<float>::epsilon()) * 100.0),
          m_margin(0.0),
          m_marginSet(false) {}

    Approx& margin(double margin)
    {
        m_margin = margin;
        m_marginSet = true;
        return *this;
    }
    Approx& epsilon(double epsilon)
    {
        m_epsilon = epsilon;
        return *this;
    }

    bool equalityComparisonImpl(double other) const
    {
        const double diff = std::fabs(other - m_value);
        if (m_marginSet)
            return diff <= m_margin;
        return diff <= m_epsilon * (std::max)(std::fabs(other), std::fabs(m_value));
    }

    friend bool operator==(double lhs, const Approx& rhs)
    {
        return rhs.equalityComparisonImpl(lhs);
    }
    friend bool operator==(const Approx& lhs, double rhs)
    {
        return lhs.equalityComparisonImpl(rhs);
    }
    friend bool operator!=(double lhs, const Approx& rhs) { return !(lhs == rhs); }
    friend bool operator!=(const Approx& lhs, double rhs) { return !(lhs == rhs); }
    friend bool operator==(float lhs, const Approx& rhs)
    {
        return rhs.equalityComparisonImpl(static_cast<double>(lhs));
    }
    friend bool operator==(const Approx& lhs, float rhs)
    {
        return lhs.equalityComparisonImpl(static_cast<double>(rhs));
    }
    friend bool operator!=(float lhs, const Approx& rhs) { return !(lhs == rhs); }
    friend bool operator!=(const Approx& lhs, float rhs) { return !(lhs == rhs); }

    template <typename T,
              typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
    friend bool operator==(T lhs, const Approx& rhs)
    {
        return rhs.equalityComparisonImpl(static_cast<double>(lhs));
    }
    template <typename T,
              typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
    friend bool operator==(const Approx& lhs, T rhs)
    {
        return lhs.equalityComparisonImpl(static_cast<double>(rhs));
    }
    template <typename T,
              typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
    friend bool operator!=(T lhs, const Approx& rhs)
    {
        return !(lhs == rhs);
    }
    template <typename T,
              typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
    friend bool operator!=(const Approx& lhs, T rhs)
    {
        return !(lhs == rhs);
    }

    friend bool operator==(const Approx& lhs, const Approx& rhs)
    {
        return lhs.equalityComparisonImpl(rhs.m_value);
    }

private:
    double m_value;
    double m_epsilon;
    double m_margin;
    bool m_marginSet;
};
} // namespace Catch
