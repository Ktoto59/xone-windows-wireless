// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

namespace xone {
#ifdef XONE_DISABLE_DIAGNOSTICS
inline constexpr bool runtime_logging=false;
#else
inline constexpr bool runtime_logging=true;
#endif
}

// Discard the entire statement, including argument evaluation and formatting.
// Keep operational state changes and explicit command results outside this guard.
#define XONE_LOG(...) do { if constexpr (::xone::runtime_logging) { __VA_ARGS__; } } while (false)
#define XONE_DIAGNOSTIC(...) XONE_LOG(::xone::diagnostic(__VA_ARGS__))
