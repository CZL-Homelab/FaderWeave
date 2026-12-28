// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/recorder.hpp"
#include <string>

namespace fw {
// Creates one new WAV file at an absolute path chosen in the save dialog. It
// never replaces a file, follows a link in its place or writes to a network drive.
std::unique_ptr<RecordSink> waveFile(std::string path);
} // namespace fw
