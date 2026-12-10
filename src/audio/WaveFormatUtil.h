#pragma once

#include "audio/AudioFormat.h"

#include <windows.h> // WORD/DWORD base types required by mmreg.h
#include <mmreg.h>

#include <string>

namespace micmonitor {

// Maps a WASAPI mix format (WAVEFORMATEX / WAVEFORMATEXTENSIBLE) to AudioFormat.
// Returns false for encodings this build cannot convert; `error` then contains a
// human readable reason (control thread only).
bool TryAudioFormatFromWaveFormat(const WAVEFORMATEX* waveFormat, AudioFormat& out,
                                  std::wstring* error = nullptr);

} // namespace micmonitor
