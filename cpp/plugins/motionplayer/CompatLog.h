#pragma once

// Logging compatibility for the krkr2-web motionplayer port.
// The reference builds use spdlog ("plugin" logger) and bundled fmt.  The
// current project does not link spdlog, so the LOGGER macro is routed to a
// minimal wrapper that appends lines through TVPAddLog.

#include <cstddef>
#include <sstream>
#include <string>
#include <utility>

#include "tjs.h"
#include "TVPDebug.h"

namespace motion::compat {

    namespace detail {
        inline std::string stringifyArg(const char *v) { return v ? std::string(v) : std::string(); }
        inline std::string stringifyArg(char *v) { return v ? std::string(v) : std::string(); }
        inline std::string stringifyArg(const std::string &v) { return v; }
        inline std::string stringifyArg(const ttstr &v) { return v.AsStdString(); }
        inline std::string stringifyArg(bool v) { return v ? std::string("1") : std::string("0"); }
        template <typename T>
        inline std::string stringifyArg(const T &v) {
            std::ostringstream os;
            os << v;
            return os.str();
        }

        inline void replacePlaceholder(std::string &out, size_t &cursor, const std::string &value) {
            const size_t pos = out.find("{}", cursor);
            if (pos == std::string::npos)
                return;
            out.replace(pos, 2, value);
            cursor = pos + value.size();
        }

        inline void formatInto(std::string &, size_t &) {}

        template <typename T, typename... Rest>
        void formatInto(std::string &out, size_t &cursor, const T &value, const Rest &...rest) {
            replacePlaceholder(out, cursor, stringifyArg(value));
            formatInto(out, cursor, rest...);
        }

        template <typename... Args>
        std::string format(const char *fmt, const Args &...args) {
            std::string out = fmt ? std::string(fmt) : std::string();
            size_t cursor = 0;
            formatInto(out, cursor, args...);
            return out;
        }
    } // namespace detail

    class CompatLogger {
    public:
        template <typename... Args>
        void info(const char *fmt, const Args &...args) const {
            log(fmt, args...);
        }
        template <typename... Args>
        void warn(const char *fmt, const Args &...args) const {
            log(fmt, args...);
        }
        template <typename... Args>
        void error(const char *fmt, const Args &...args) const {
            log(fmt, args...);
        }
        template <typename... Args>
        void debug(const char *fmt, const Args &...args) const {
            log(fmt, args...);
        }
        template <typename... Args>
        void trace(const char *fmt, const Args &...args) const {
            log(fmt, args...);
        }

    private:
        template <typename... Args>
        void log(const char *fmt, const Args &...args) const {
            const std::string line =
                std::string("motionplayer: ") + detail::format(fmt, args...);
            TVPAddLog(ttstr(line.c_str()));
        }
    };

    inline CompatLogger &getLogger() {
        static CompatLogger logger;
        return logger;
    }

} // namespace motion::compat

#ifndef LOGGER
#define LOGGER (&motion::compat::getLogger())
#endif

// Native browser/native builds have no Wasmtime logo trace instrumentation.
static constexpr bool TVPLogoTraceEnabled() {
    return false;
}
