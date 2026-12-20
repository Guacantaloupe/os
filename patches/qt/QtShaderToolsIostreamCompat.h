#ifndef QTSHADERTOOLS_IOSTREAM_COMPAT_H
#define QTSHADERTOOLS_IOSTREAM_COMPAT_H

#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>

// The target libc++ is built without localization support, which removes
// std::ostream/std::stringstream text formatting. This minimal builder keeps
// the glslang string assembly code compiling without pulling in iostreams.
class QtShaderToolsIostreamCompat
{
public:
    QtShaderToolsIostreamCompat() = default;

    std::string str() const
    {
        return m_value;
    }

    void clear()
    {
        m_value.clear();
    }

    QtShaderToolsIostreamCompat &operator<<(const char *value)
    {
        if (value != nullptr) {
            m_value += value;
        }
        return *this;
    }

    QtShaderToolsIostreamCompat &operator<<(const std::string &value)
    {
        m_value += value;
        return *this;
    }

    QtShaderToolsIostreamCompat &operator<<(char value)
    {
        m_value.push_back(value);
        return *this;
    }

    template <typename T,
              std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<std::decay_t<T>, char>, int> = 0>
    QtShaderToolsIostreamCompat &operator<<(T value)
    {
        char buffer[64];
        int written;
        if constexpr (std::is_signed_v<T>) {
            written = std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(value));
        } else {
            written = std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(value));
        }
        if (written > 0) {
            m_value.append(buffer, static_cast<std::size_t>(written));
        }
        return *this;
    }

    template <typename T, std::enable_if_t<std::is_enum_v<T>, int> = 0>
    QtShaderToolsIostreamCompat &operator<<(T value)
    {
        return *this << static_cast<std::underlying_type_t<T>>(value);
    }

    template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0>
    QtShaderToolsIostreamCompat &operator<<(T value)
    {
        char buffer[64];
        const int written = std::snprintf(buffer, sizeof(buffer), "%g", static_cast<double>(value));
        if (written > 0) {
            m_value.append(buffer, static_cast<std::size_t>(written));
        }
        return *this;
    }

    template <typename T,
              typename std::enable_if<
                  !std::is_arithmetic_v<T> && !std::is_enum_v<T> &&
                  std::is_convertible_v<decltype(std::declval<const T &>().c_str()), const char *>, int>::type = 0>
    QtShaderToolsIostreamCompat &operator<<(const T &value)
    {
        m_value += value.c_str();
        return *this;
    }

private:
    std::string m_value;
};

#endif
