// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Keep the measurement itself, including argument evaluation, out of Release.
#ifndef XONE_ENABLE_AUDIO_TELEMETRY
#define XONE_ENABLE_AUDIO_TELEMETRY 0
#endif

#if XONE_ENABLE_AUDIO_TELEMETRY
#define XONE_AUDIO_TELEMETRY(...) __VA_ARGS__
#else
#define XONE_AUDIO_TELEMETRY(...)
#endif
